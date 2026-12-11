/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "check.h"
#include "tam-pane/security.h"
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/desktop.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/wire/output_control.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/wire/seat.h"
#include "security-context-v1-client-protocol.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <tam_wire_protocol.h>
#include <unistd.h>
#include <wayland-client.h>

#define REQUIRE(condition) do { \
	bool passed = !!(condition); \
	CHECK(passed); \
	if (!passed) \
		exit(EXIT_FAILURE); \
} while (0)

/* Fixture and client are driven in one thread. Check readability before
 * dispatch so a missing response fails within a bounded number of turns. */
static tam_loop_t *loop;
static struct tp_wire_display *server;
static uint32_t locker_name, capture_name, compositor_name;
static const struct wl_interface locker_iface = {
	.name = "ext_session_lock_manager_v1", .version = 1,
};
static const struct wl_interface capture_iface = {
	.name = "ext_image_copy_capture_manager_v1", .version = 1,
};
static const struct tam_wire_interface unknown_iface = {
	.name = "test_unknown", .version = 1,
};

static void pump_server(void) {
	int result = tam_loop_iterate(loop, 0);
	REQUIRE(result == 0);
}

static int pump_client(struct wl_display *display) {
	int result = wl_display_flush(display);
	if (result < 0 && errno != EAGAIN)
		return -1;
	pump_server();
	struct pollfd pfd = { .fd = wl_display_get_fd(display), .events = POLLIN };
	result = poll(&pfd, 1, 0);
	REQUIRE(result >= 0);
	return result ? wl_display_dispatch(display) : wl_display_dispatch_pending(display);
}

static void on_sync(void *data, struct wl_callback *callback, uint32_t serial) {
	uint32_t *done = data;
	*done = serial;
	wl_callback_destroy(callback);
}

static const struct wl_callback_listener sync_listener = { .done = on_sync };

static void queue_sync(struct wl_display *display, uint32_t *done) {
	struct wl_callback *cb = wl_display_sync(display);
	REQUIRE(cb);
	int result = wl_callback_add_listener(cb, &sync_listener, done);
	REQUIRE(result == 0);
}

static uint32_t roundtrip(struct wl_display *display) {
	uint32_t done = 0;
	queue_sync(display, &done);
	for (unsigned i = 0; i < 100 && !done; i++) {
		int result = pump_client(display);
		REQUIRE(result >= 0);
	}
	REQUIRE(done);
	return done;
}

static struct wl_display *adopt(unsigned roles) {
	int pair[2];
	int result = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair);
	REQUIRE(result == 0);
	int size = 4096;
	result = setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
	REQUIRE(result == 0);
	bool ok = tp_wire_display_adopt(server, pair[0], roles);
	REQUIRE(ok);
	struct wl_display *display = wl_display_connect_to_fd(pair[1]);
	REQUIRE(display);
	return display;
}

struct globals {
	uint32_t fixes, fixes_version, security, locker, capture, compositor, unknown;
	uint32_t last_removed, data, primary, wlr_control, ext_control;
	unsigned added, removed, desktop, idle_privileged, idle_public, output_control;
};

static void on_global(void *data, struct wl_registry *registry, uint32_t name,
					  const char *iface, uint32_t version) {
	struct globals *globals = data;
	globals->added++;
	if (!strcmp(iface, "wl_fixes")) {
		globals->fixes = name;
		globals->fixes_version = version;
	} else if (!strcmp(iface, "wp_security_context_manager_v1"))
		globals->security = name;
	else if (!strcmp(iface, locker_iface.name))
		globals->locker = name;
	else if (!strcmp(iface, capture_iface.name))
		globals->capture = name;
	else if (!strcmp(iface, "wl_compositor") && version == 1)
		globals->compositor = name;
	else if (!strcmp(iface, "wl_data_device_manager"))
		globals->data = name;
	else if (!strcmp(iface, "zwp_primary_selection_device_manager_v1"))
		globals->primary = name;
	else if (!strcmp(iface, "zwlr_data_control_manager_v1"))
		globals->wlr_control = name;
	else if (!strcmp(iface, "ext_data_control_manager_v1"))
		globals->ext_control = name;
	else if (!strcmp(iface, "zwlr_foreign_toplevel_manager_v1") ||
		!strcmp(iface, "ext_foreign_toplevel_list_v1") || !strcmp(iface, "ext_workspace_manager_v1"))
		globals->desktop++;
	else if (!strcmp(iface, "ext_idle_notifier_v1") ||
		!strcmp(iface, "zwp_keyboard_shortcuts_inhibit_manager_v1"))
		globals->idle_privileged++;
	else if (!strcmp(iface, "zwp_idle_inhibit_manager_v1"))
		globals->idle_public++;
	else if (!strcmp(iface, "zwlr_output_manager_v1") ||
		!strcmp(iface, "zwlr_output_power_manager_v1") ||
		!strcmp(iface, "zwlr_gamma_control_manager_v1"))
		globals->output_control++;
	else if (!strcmp(iface, unknown_iface.name))
		globals->unknown = name;
}

static void on_remove(void *data, struct wl_registry *registry, uint32_t name) {
	struct globals *globals = data;
	globals->removed++;
	globals->last_removed = name;
}

static const struct wl_registry_listener registry_listener = {
	.global = on_global, .global_remove = on_remove,
};

static struct wl_registry *watch_registry(struct wl_display *display,
										  struct globals *globals) {
	struct wl_registry *registry = wl_display_get_registry(display);
	REQUIRE(registry);
	int result = wl_registry_add_listener(registry, &registry_listener, globals);
	REQUIRE(result == 0);
	roundtrip(display);
	return registry;
}

static void expect_error(struct wl_display *display, uint32_t code,
						 const struct wl_interface *iface) {
	for (unsigned i = 0; i < 100 && !wl_display_get_error(display); i++)
		if (pump_client(display) < 0)
			break;
	int expected = iface == &wl_display_interface ? EINVAL : EPROTO;
	CHECK(wl_display_get_error(display) == expected);
	const struct wl_interface *actual;
	uint32_t object;
	CHECK(wl_display_get_protocol_error(display, &actual, &object) == code);
	CHECK(actual == iface);
	CHECK(object != 0);
}

static void test_roles_and_errors(void) {
	for (unsigned roles = 0; roles < 4; roles++) {
		struct wl_display *display = adopt(roles);
		struct globals globals = {0};
		struct wl_registry *registry = watch_registry(display, &globals);
		CHECK(globals.fixes && globals.fixes_version == 2);
		CHECK(globals.security && globals.compositor == compositor_name);
		CHECK(globals.unknown);
		CHECK(globals.locker == ((roles & TP_WIRE_ROLE_LOCKER) ? locker_name : 0));
		CHECK(globals.capture == ((roles & TP_WIRE_ROLE_CAPTURE) ? capture_name : 0));
		if (globals.locker) {
			struct wl_proxy *proxy = wl_registry_bind(registry, locker_name, &locker_iface, 1);
			REQUIRE(proxy);
			roundtrip(display);
			wl_proxy_destroy(proxy);
		}
		if (globals.capture) {
			struct wl_proxy *proxy = wl_registry_bind(registry, capture_name, &capture_iface, 1);
			REQUIRE(proxy);
			roundtrip(display);
			wl_proxy_destroy(proxy);
		}
		wl_registry_destroy(registry);
		wl_display_disconnect(display);
		pump_server();
	}

	for (unsigned i = 0; i < 3; i++) {
		struct wl_display *display = adopt(0);
		struct globals globals = {0};
		struct wl_registry *registry = watch_registry(display, &globals);
		uint32_t name = i == 0 ? locker_name : globals.fixes;
		const struct wl_interface *interfaces[] = {
			&locker_iface, &wl_compositor_interface, &wl_fixes_interface,
		};
		const struct wl_interface *iface = interfaces[i];
		struct wl_proxy *proxy = wl_registry_bind(registry, name, iface, i == 2 ? 3 : 1);
		REQUIRE(proxy);
		expect_error(display, WL_DISPLAY_ERROR_INVALID_OBJECT, &wl_display_interface);
		wl_proxy_destroy(proxy);
		wl_registry_destroy(registry);
		wl_display_disconnect(display);
	}

	uid_t uid = getuid();
	CHECK(tp_security_allow_privileged(false, uid, uid));
	CHECK(!tp_security_allow_privileged(false, uid ^ 1u, uid));
	CHECK(!tp_security_allow_privileged(true, uid, uid));
}

static void release_global(void *data) {
	unsigned *count = data;
	++*count;
}

static void test_registry(void) {
	struct wl_display *display = adopt(0);
	struct globals first = {0}, second = {0};
	struct wl_registry *r1 = watch_registry(display, &first);
	struct wl_registry *r2 = watch_registry(display, &second);
	struct wl_fixes *fixes = wl_registry_bind(r1, first.fixes, &wl_fixes_interface, 2);
	REQUIRE(fixes);
	roundtrip(display);
	unsigned released = 0;
	uint32_t name = tp_wire_global_add(server, &tam_wire_compositor_interface,
									  1, NULL, &released, release_global);
	REQUIRE(name);
	roundtrip(display);
	CHECK(first.compositor == name && second.compositor == name);

	struct wl_compositor *late = wl_registry_bind(r1, name, &wl_compositor_interface, 1);
	REQUIRE(late);
	tp_wire_global_remove(server, name);
	roundtrip(display);
	CHECK(first.removed == 1 && first.last_removed == name);
	CHECK(second.removed == 1 && second.last_removed == name);
	CHECK(released == 0);
	wl_fixes_ack_global_remove(fixes, r1, name);
	roundtrip(display);
	CHECK(released == 0);
	wl_fixes_ack_global_remove(fixes, r2, name);
	roundtrip(display);
	CHECK(released == 1);
	wl_compositor_destroy(late);

	uint32_t id = wl_proxy_get_id((struct wl_proxy *)r2);
	unsigned second_adds = second.added;
	wl_fixes_destroy_registry(fixes, r2);
	wl_registry_destroy(r2);
	roundtrip(display);
	struct wl_registry *r3 = wl_display_get_registry(display);
	REQUIRE(r3);
	struct wl_registry *r4 = wl_display_get_registry(display);
	REQUIRE(r4);
	CHECK(wl_proxy_get_id((struct wl_proxy *)r3) == id ||
		  wl_proxy_get_id((struct wl_proxy *)r4) == id);
	wl_fixes_destroy_registry(fixes, r3);
	wl_fixes_destroy_registry(fixes, r4);
	wl_registry_destroy(r3);
	wl_registry_destroy(r4);
	name = tp_wire_global_add(server, &tam_wire_compositor_interface, 1,
							 NULL, NULL, NULL);
	REQUIRE(name);
	roundtrip(display);
	CHECK(first.compositor == name && second.added == second_adds);
	tp_wire_global_remove(server, name);
	roundtrip(display);
	wl_fixes_ack_global_remove(fixes, r1, name);
	wl_fixes_ack_global_remove(fixes, r1, name);
	expect_error(display, WL_FIXES_ERROR_INVALID_ACK_REMOVE, &wl_fixes_interface);
	wl_proxy_destroy((struct wl_proxy *)fixes);
	wl_registry_destroy(r1);
	wl_display_disconnect(display);
	pump_server();
}

static void test_retire_on_disconnect(void) {
	struct wl_display *display = adopt(0);
	struct globals globals = {0};
	struct wl_registry *registry = watch_registry(display, &globals);
	unsigned released = 0;
	uint32_t name = tp_wire_global_add(server, &tam_wire_compositor_interface,
									  1, NULL, &released, release_global);
	REQUIRE(name);
	roundtrip(display);
	tp_wire_global_remove(server, name);
	roundtrip(display);
	CHECK(globals.removed == 1 && released == 0);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);
	pump_server();
	CHECK(released == 1);
}

static void test_decoder_failure(void) {
	int pair[2];
	int result = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair);
	REQUIRE(result == 0);
	bool ok = tp_wire_display_adopt(server, pair[0], 0);
	REQUIRE(ok);
	uint32_t invalid[] = {1, (8u << 16) | 0xffffu};
	ssize_t written = write(pair[1], invalid, sizeof(invalid));
	REQUIRE(written == sizeof(invalid));
	pump_server();
	char byte;
	CHECK(recv(pair[1], &byte, 1, MSG_DONTWAIT) == 0);
	close(pair[1]);

	struct wl_display *display = adopt(0);
	roundtrip(display);
	wl_display_disconnect(display);
	pump_server();
}

static size_t fd_count(void) {
	DIR *directory = opendir("/proc/self/fd");
	REQUIRE(directory);
	size_t count = 0;
	while (readdir(directory))
		count++;
	closedir(directory);
	return count;
}

static struct sockaddr_un sandbox_addr = { .sun_family = AF_UNIX };

static int sandbox_listener(void) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	REQUIRE(fd >= 0);
	int result = bind(fd, (struct sockaddr *)&sandbox_addr, sizeof(sandbox_addr));
	REQUIRE(result == 0);
	result = listen(fd, 8);
	REQUIRE(result == 0);
	return fd;
}

static int connect_sandbox(void) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	REQUIRE(fd >= 0);
	if (connect(fd, (struct sockaddr *)&sandbox_addr, sizeof(sandbox_addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static unsigned sandbox_binds;
static void compositor_bind(struct tp_wire_client *client, uint32_t id,
							uint32_t version, void *data) {
	const struct tp_wire_security_context *info = tp_wire_client_security_context(client);
	if (info) {
		CHECK(info->sandbox_engine && !strcmp(info->sandbox_engine, "org.example"));
		CHECK(info->app_id && !strcmp(info->app_id, "app"));
		CHECK(info->instance_id && !strcmp(info->instance_id, "instance"));
		sandbox_binds++;
	}
}

static struct wp_security_context_manager_v1 *
bind_manager(struct wl_registry *registry, const struct globals *globals) {
	REQUIRE(globals->security);
	struct wp_security_context_manager_v1 *manager = wl_registry_bind(registry,
		globals->security, &wp_security_context_manager_v1_interface, 1);
	REQUIRE(manager);
	return manager;
}

static void test_security(const char *socket_name) {
	struct wl_display *broker = wl_display_connect(socket_name);
	REQUIRE(broker);
	struct globals direct = {0};
	struct wl_registry *registry = watch_registry(broker, &direct);
	CHECK(!direct.locker && !direct.capture);
	CHECK(direct.idle_public == 1 && direct.idle_privileged == 2);
	CHECK(direct.data && direct.primary && direct.wlr_control && direct.ext_control);
	CHECK(direct.desktop == 3 && direct.output_control == 3);
	struct wp_security_context_manager_v1 *manager = bind_manager(registry, &direct);
	int listener = sandbox_listener();
	int lifetime[2];
	int result = pipe2(lifetime, O_CLOEXEC);
	REQUIRE(result == 0);
	struct wp_security_context_v1 *ctx =
		wp_security_context_manager_v1_create_listener(manager, listener, lifetime[0]);
	REQUIRE(ctx);
	close(listener);
	close(lifetime[0]);
	wp_security_context_v1_set_sandbox_engine(ctx, "org.example");
	wp_security_context_v1_set_app_id(ctx, "app");
	wp_security_context_v1_set_instance_id(ctx, "instance");
	wp_security_context_manager_v1_destroy(manager);
	wp_security_context_v1_commit(ctx);
	wp_security_context_v1_destroy(ctx);
	roundtrip(broker);
	wl_registry_destroy(registry);
	wl_display_disconnect(broker);
	pump_server();

	int fd = connect_sandbox();
	REQUIRE(fd >= 0);
	struct wl_display *child = wl_display_connect_to_fd(fd);
	REQUIRE(child);
	struct globals restricted = {0};
	registry = watch_registry(child, &restricted);
	CHECK(restricted.fixes && restricted.compositor == compositor_name);
	CHECK(!restricted.security && !restricted.locker && !restricted.capture);
	CHECK(restricted.idle_public == 1 && restricted.idle_privileged == 0);
	CHECK(!restricted.unknown);
	CHECK(restricted.data == direct.data && restricted.primary == direct.primary);
	CHECK(!restricted.wlr_control && !restricted.ext_control);
	CHECK(!restricted.desktop && !restricted.output_control);
	struct wl_compositor *compositor =
		wl_registry_bind(registry, compositor_name, &wl_compositor_interface, 1);
	REQUIRE(compositor);
	roundtrip(child);
	CHECK(sandbox_binds == 1);

	/* Queue a connection before signaling hangup. It must not become a
	 * client even if the listen watch is dispatched before the close watch. */
	fd = connect_sandbox();
	REQUIRE(fd >= 0);
	struct wl_display *queued = wl_display_connect_to_fd(fd);
	REQUIRE(queued);
	close(lifetime[1]);
	pump_server();
	int rejected = connect_sandbox();
	CHECK(rejected < 0);
	if (rejected >= 0)
		close(rejected);
	CHECK(pump_client(queued) < 0);
	wl_display_disconnect(queued);
	roundtrip(child);

	struct wp_security_context_manager_v1 *guess = wl_registry_bind(registry,
		direct.security, &wp_security_context_manager_v1_interface, 1);
	REQUIRE(guess);
	expect_error(child, WL_DISPLAY_ERROR_INVALID_OBJECT, &wl_display_interface);
	wl_proxy_destroy((struct wl_proxy *)guess);
	wl_compositor_destroy(compositor);
	wl_registry_destroy(registry);
	wl_display_disconnect(child);
	unlink(sandbox_addr.sun_path);
}

static void test_context_errors(void) {
	for (unsigned i = 0; i < 4; i++) {
		struct wl_display *display = adopt(0);
		struct globals globals = {0};
		struct wl_registry *registry = watch_registry(display, &globals);
		struct wp_security_context_manager_v1 *manager = bind_manager(registry, &globals);
		int listener = i == 0 ? open("/dev/null", O_RDONLY | O_CLOEXEC) :
			sandbox_listener();
		REQUIRE(listener >= 0);
		int lifetime[2];
		int result = pipe2(lifetime, O_CLOEXEC);
		REQUIRE(result == 0);
		struct wp_security_context_v1 *ctx =
			wp_security_context_manager_v1_create_listener(manager, listener, lifetime[0]);
		REQUIRE(ctx);
		close(listener);
		close(lifetime[0]);
		if (i == 0) {
			expect_error(display, WP_SECURITY_CONTEXT_MANAGER_V1_ERROR_INVALID_LISTEN_FD,
						 &wp_security_context_manager_v1_interface);
			wl_proxy_destroy((struct wl_proxy *)ctx);
		} else if (i == 1) {
			wp_security_context_v1_set_app_id(ctx, "a");
			wp_security_context_v1_set_app_id(ctx, "b");
			expect_error(display, WP_SECURITY_CONTEXT_V1_ERROR_ALREADY_SET,
						 &wp_security_context_v1_interface);
			wl_proxy_destroy((struct wl_proxy *)ctx);
		} else if (i == 2) {
			wp_security_context_v1_commit(ctx);
			wp_security_context_v1_commit(ctx);
			expect_error(display, WP_SECURITY_CONTEXT_V1_ERROR_ALREADY_USED,
						 &wp_security_context_v1_interface);
			wl_proxy_destroy((struct wl_proxy *)ctx);
		} else {
			wp_security_context_v1_destroy(ctx);
			roundtrip(display);
			int fd = connect_sandbox();
			CHECK(fd < 0);
			if (fd >= 0)
				close(fd);
		}
		close(lifetime[1]);
		wl_proxy_destroy((struct wl_proxy *)manager);
		wl_registry_destroy(registry);
		wl_display_disconnect(display);
		pump_server();
		unlink(sandbox_addr.sun_path);
	}
}

static void test_backpressure(void) {
	struct wl_display *display = adopt(0);
	uint32_t done[320] = {0};
	for (size_t i = 0; i < sizeof(done) / sizeof(*done); i++)
		queue_sync(display, &done[i]);
	int result = wl_display_flush(display);
	REQUIRE(result > 0);
	pump_server();
	uint32_t last = roundtrip(display);
	for (size_t i = 0; i < sizeof(done) / sizeof(*done); i++)
		CHECK(done[i] == last - (sizeof(done) / sizeof(*done)) + i);
	wl_display_disconnect(display);
	pump_server();
}

int main(void) {
	char runtime[] = "/tmp/tam-pane-wire-XXXXXX";
	char *directory = mkdtemp(runtime);
	REQUIRE(directory);
	int result = setenv("XDG_RUNTIME_DIR", runtime, 1);
	REQUIRE(result == 0);
	unsetenv("WAYLAND_SOCKET");
	snprintf(sandbox_addr.sun_path, sizeof(sandbox_addr.sun_path), "%s/sandbox", runtime);

	size_t initial_fds = fd_count();
	loop = tam_loop_new();
	REQUIRE(loop);
	server = tp_wire_display_create(loop);
	REQUIRE(server);
	REQUIRE(tp_wire_seat_enable(server, &(struct tp_wire_seat_options){.name = "seat0"}));
	REQUIRE(tp_wire_data_enable(server, NULL));
	REQUIRE(tp_wire_surface_enable(server, NULL));
	REQUIRE(tp_wire_shell_enable(server, NULL));
	REQUIRE(tp_wire_desktop_enable(server, NULL));
	REQUIRE(tp_wire_lock_idle_enable(server, NULL));
	REQUIRE(tp_wire_output_control_init(server, &(struct tp_wire_output_control_options){0}));
	struct wl_display *locker_peer = adopt(TP_WIRE_ROLE_LOCKER);
	struct globals locker_globals = {0};
	struct wl_registry *locker_registry = watch_registry(locker_peer, &locker_globals);
	locker_name = locker_globals.locker;
	wl_registry_destroy(locker_registry);
	wl_display_disconnect(locker_peer);
	pump_server();
	const char *name = tp_wire_display_listen(server, "test-wire");
	REQUIRE(name);
	struct tp_wire_display *other = tp_wire_display_create(loop);
	REQUIRE(other);
	CHECK(!tp_wire_display_listen(other, name));
	tp_wire_display_destroy(other);

	static const struct tam_wire_interface capture = {
		.name = "ext_image_copy_capture_manager_v1", .version = 1,
	};
	capture_name = tp_wire_global_add(server, &capture, 1, NULL, NULL, NULL);
	compositor_name = tp_wire_global_add(server, &tam_wire_compositor_interface,
										 1, compositor_bind, NULL, NULL);
	REQUIRE(locker_name && capture_name && compositor_name);
	uint32_t unknown = tp_wire_global_add(server, &unknown_iface, 1, NULL, NULL, NULL);
	REQUIRE(unknown);

	test_roles_and_errors();
	test_security(name);
	test_context_errors();
	test_registry();
	test_retire_on_disconnect();
	test_decoder_failure();
	test_backpressure();

	tp_wire_display_destroy(server);
	tam_loop_free(loop);
	CHECK(fd_count() == initial_fds);
	char path[108];
	snprintf(path, sizeof(path), "%s/test-wire", runtime);
	CHECK(access(path, F_OK) < 0 && errno == ENOENT);
	snprintf(path, sizeof(path), "%s/test-wire.lock", runtime);
	CHECK(unlink(path) == 0);
	CHECK(rmdir(runtime) == 0);
	CHECK_DONE("test_wire_server");
}
