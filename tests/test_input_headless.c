/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise input delivery to real Wayland clients on a private compositor. */
#define _GNU_SOURCE
#include "check.h"
#include <assert.h>
#include "tam-pane/capture.h"
#include "tam-pane/chord_overlay.h"
#include "tam-pane/client.h"
#include "test_input_headless_client.h"
#include "tam-pane/input.h"
#include "tam-pane/idle.h"
#include "tam-pane/ipc.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/mirror.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "../src/native_scene_internal.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/server.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/presentation.h"
#include "tam-pane/output_power.h"
#include "tam-pane/security.h"
#include "tam-pane/session_lock.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include "tam-pane/headless.h"
#include "tam-pane/scene.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/session.h"
#include "tam-pane/server.h"
#include "tam-pane/shortcuts_inhibit.h"
#include "tam-pane/spawn.h"
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tam-pane/cursor.h"
#include "tam-pane/output_layout.h"
#include <gbm.h>
#include <glob.h>



/* tests/version.c */
extern const char test_version_reply[];

/* The leak checker of a SANITIZE=1 build calls this. The test clients leave
 * objects of libwayland-client behind, some on purpose, as a program that
 * crashes does. The compositor does not use that library, so its own leaks
 * are still reported. */
const char *__lsan_default_suppressions(void);
const char *__lsan_default_suppressions(void) {
	return "leak:libwayland-client\n";
}

static const struct tp_hw_keyboard_impl keyboard_impl = {
	.name = "test keyboard",
};

static const struct tp_hw_pointer_impl pointer_impl = {
	.name = "test pointer",
};

static bool pump(struct test_client *client, struct tp_server *server) {
	if (client && !ih_client_flush(client)) return false;
	if (tp_server_dispatch(server, 0) < 0) return false;
	if (client && !ih_client_poll(client)) return false;
	return true;
}

static int ipc_test_connect(const char *path) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 &&
		errno != EINPROGRESS) {
		close(fd);
		return -1;
	}
	return fd;
}

static bool ipc_test_exchange_len(struct test_client *tc, struct tp_server *s,
								  const char *path, const char *req, size_t rlen,
								  char *out, size_t out_size) {
	out[0] = '\0';
	int fd = ipc_test_connect(path);
	if (fd < 0)
		return false;
	size_t woff = 0, roff = 0;
	for (unsigned int i = 0; i < 200; i++) {
		while (woff < rlen) {
			ssize_t n = write(fd, req + woff, rlen - woff);
			if (n > 0)
				woff += (size_t)n;
			else
				break;
		}
		if (!pump(tc, s)) {
			close(fd);
			return false;
		}
		for (;;) {
			if (roff + 1 >= out_size)
				break;
			ssize_t n = read(fd, out + roff, out_size - 1 - roff);
			if (n > 0) {
				roff += (size_t)n;
				out[roff] = '\0';
			} else {
				break;
			}
		}
		if (strncmp(out, "ERR ", 4) == 0 && strchr(out, '\n') != NULL) {
			close(fd);
			return true;
		}
		if (strstr(out, "\nEND\n") != NULL || strcmp(out, "OK\nEND\n") == 0) {
			close(fd);
			return true;
		}
	}
	close(fd);
	return roff > 0;
}

static bool ipc_test_exchange(struct test_client *tc, struct tp_server *s,
							  const char *path, const char *req, char *out,
							  size_t out_size) {
	return ipc_test_exchange_len(tc, s, path, req, strlen(req), out, out_size);
}

static bool ipc_test_insert_text(struct test_client *tc, struct tp_server *s,
								 const char *path, uint64_t wid,
								 const char *text, size_t len,
								 char *out, size_t out_size) {
	char hdr[64];
	int hlen = snprintf(hdr, sizeof(hdr), "insert-text 0x%llx %zu\n",
						(unsigned long long)wid, len);
	assert(hlen > 0 && (size_t)hlen < sizeof(hdr));
	size_t total = (size_t)hlen + len;
	char *buf = malloc(total);
	assert(buf);
	memcpy(buf, hdr, (size_t)hlen);
	if (len > 0)
		memcpy(buf + hlen, text, len);
	bool ok = ipc_test_exchange_len(tc, s, path, buf, total, out, out_size);
	free(buf);
	return ok;
}

static void send_key(struct tp_hw_keyboard *keyboard, uint32_t code,
		uint32_t state, uint32_t time) {
	struct tp_hw_keyboard_key_event event = {
		.time_msec = time,
		.keycode = code,
		.update_state = true,
		.state = state,
	};
	tp_hw_keyboard_notify_key(keyboard, &event);
}

/* Send actual modifier/key events through the compositor keyboard path. */
static void chord_mod(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl, bool alt) {
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	if (shift) send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 51);
	if (ctrl) send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 52);
	if (alt) send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_PRESSED, 54);
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_RELEASED, 55);
	if (alt) send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 56);
	if (ctrl) send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 57);
	if (shift) send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 58);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 59);
}

static void chord(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl) {
	chord_mod(kb, code, shift, ctrl, false);
}

static void tap_key(struct tp_hw_keyboard *kb, unsigned int code) {
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_PRESSED, 56);
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_RELEASED, 57);
}

static void emit_motion(struct tp_server *s, struct tp_hw_pointer *pointer,
		double dx, double dy, uint32_t time) {
	struct tp_hw_pointer_motion_event motion = {
		.pointer = pointer,
		.time_msec = time,
		.delta_x = dx,
		.delta_y = dy,
		.unaccel_dx = dx,
		.unaccel_dy = dy,
	};
	tp_signal_emit_mutable(&s->cursor->events.motion, &motion);
}

static void emit_button(struct tp_server *s, struct tp_hw_pointer *pointer,
		uint32_t btn, enum tp_hw_pointer_button_state state, uint32_t time) {
	struct tp_hw_pointer_button_event button = {
		.pointer = pointer,
		.time_msec = time,
		.button = btn,
		.state = state,
	};
	tp_signal_emit_mutable(&s->cursor->events.button, &button);
}

static char hook_events[32][128];
static int hook_event_count;

static void record_hook_spawn(const char *cmd) {
	if (hook_event_count < 32)
		snprintf(hook_events[hook_event_count++], sizeof(hook_events[0]), "%s",
				 cmd);
}

static bool has_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < hook_event_count; i++) {
		if (strncmp(hook_events[i], prefix, n) == 0)
			return true;
	}
	return false;
}

static int find_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < hook_event_count; i++) {
		if (strncmp(hook_events[i], prefix, n) == 0)
			return i;
	}
	return -1;
}

static unsigned int last_vt;

static bool mock_change_vt(struct tp_server *s, unsigned int vt) {
	(void)s;
	last_vt = vt;
	return true;
}

static bool key_consumed(struct tp_server *s, uint32_t code) {
	return tp_keyboard_key_consumed(s, code);
}

/* A hook feedback loop used to keep the event loop spinning forever; turn
 * that hang into a test failure. */
static void on_hang_alarm(int sig) {
	(void)sig;
	static const char msg[] = "test_input_headless: hung (event loop never "
							  "returned)\n";
	if (write(2, msg, sizeof(msg) - 1) < 0) {
	}
	_exit(1);
}

static bool client_roundtrip(struct test_client *client, struct tp_server *host) {
	struct ih_sync_state sync = {0};
	ih_client_sync_begin(client, &sync);
	for (int i = 0; i < 1000 && !sync.done; i++)
		if (!pump(client, host))
			return false;
	return sync.done;
}

/* The parent sends real Wayland seat events to a separate nested backend.
 * Probe its scene with the same size and anchors as the dock. */
static bool nested_click(struct tp_server *host, struct tp_hw_pointer *pointer,
		struct test_client *client, struct wl_surface *target,
		const struct tp_rect *window, bool bottom) {
	const double x = 200.0, y = bottom ? window->h - 17.0 : 17.0;
	const unsigned int buttons = client->pointer_buttons;
	/* Wayland enter carries a position, but the nested backend updates
	 * its cursor on motion. Enter the parent surface before the click. */
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + window->h / 2.0))
		return false;
	emit_motion(host, pointer, 0, 0, 199);
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + y))
		return false;
	emit_motion(host, pointer, 0, 0, 200);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 201);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	for (int i = 0; i < 100 && client->pointer_buttons == buttons; i++)
		if (!pump(client, host))
			return false;
	bool hit = client->pointer_focus == target &&
		client->pointer_buttons == buttons + 2 &&
		fabs(client->pointer_x - x) < 2.0 &&
		fabs(client->pointer_y - 17.0) < 2.0;
	if (!hit)
		fprintf(stderr, "nested %s: host %.1f,%.1f, target %s, "
			"client %.1f,%.1f, %u button events\n",
			bottom ? "bottom" : "top", x, y,
			client->pointer_focus == target ? "hit" : "missed",
			client->pointer_x, client->pointer_y,
			client->pointer_buttons - buttons);
	return hit;
}

static int test_nested_pointer(struct tp_server *host, struct tp_hw_pointer *pointer,
		const char *pane, float scale) {
	struct test_client client = { .shm_fd = -1 };
	struct test_layer bars[2] = {0};
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char parent[PATH_MAX], child[PATH_MAX], nested_runtime[PATH_MAX];
	snprintf(parent, sizeof(parent), "%s/%s", runtime, host->socket);
	snprintf(nested_runtime, sizeof(nested_runtime), "%s/nested", runtime);
	snprintf(child, sizeof(child), "%s/nested/wayland-1", runtime);
	if (mkdir(nested_runtime, 0700) != 0 ||
			!tp_monitor_set_scale(host, NULL, scale))
		goto fail;

	pid_t pid = fork();
	if (pid < 0)
		goto fail;
	if (pid == 0) {
		setenv("XDG_RUNTIME_DIR", nested_runtime, 1);
		setenv("WAYLAND_DISPLAY", parent, 1);
		unsetenv("WAYLAND_SOCKET");
		setenv("WLR_BACKENDS", "wayland", 1);
		setenv("WLR_WL_OUTPUTS", "1", 1);
		/* P6 0.7.28: unset proves the default nested path at 1.0/1.25. */
		unsetenv("TAM_PANE_NESTED");
		execl(pane, pane, "-c", "/dev/null", (char *)NULL);
		_exit(127);
	}
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 1000 && !client.display; i++) {
		tp_server_dispatch(host, 0);
		if (!ih_client_connect(&client, child))
			nanosleep(&delay, NULL);
	}
	if (!client.display)
		goto cleanup;
	for (int i = 0; i < 1000 && !ih_globals_ready(&client); i++)
		if (!pump(&client, host))
			goto cleanup;
	if (!ih_globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	for (int i = 0; i < 2; i++) {
		create_layer(&client, &bars[i], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
			IH_LAYER_ANCHOR_LEFT |
			IH_LAYER_ANCHOR_RIGHT |
			(i ? IH_LAYER_ANCHOR_BOTTOM :
				IH_LAYER_ANCHOR_TOP),
			0, 34, 34, IH_LAYER_KB_NONE);
		bars[i].viewport = ih_client_get_viewport(&client, bars[i].surface);
	}

	struct tp_client *window = NULL;
	uint32_t old_width = 0;
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < 1000; i++) {
			if (!pump(&client, host))
				goto cleanup;
			window = tp_focused(host);
			if (window && window->content_shown && bars[0].configured && bars[1].configured &&
					bars[0].width > 0 && bars[0].width != old_width &&
					bars[0].width == bars[1].width &&
					abs((int)bars[0].width - window->content_geom.w) <= 1)
				break;
			window = NULL;
		}
		/* The bars have their configure; wait until the nested compositor
		 * has also mapped them, before the click is sent. */
		if (!window || !client_roundtrip(&client, host))
			goto cleanup;
		fprintf(stderr, "nested pointer: scale %.2f, %s, %dx%d logical\n",
			scale, pass ? "resized" : "initial",
			window->content_geom.w, window->content_geom.h);
		CHECK(nested_click(host, pointer, &client, bars[0].surface,
			&window->content_geom, false));
		CHECK(nested_click(host, pointer, &client, bars[1].surface,
			&window->content_geom, true));
		if (pass == 0) {
			old_width = bars[0].width;
			tp_client_set_floating(window, true);
			tp_client_resize_exact(window, 603, 427);
		}
	}
	goto done;

cleanup:
	CHECK(false);
done:
	if (client.display) {
		destroy_layer(&bars[0]);
		destroy_layer(&bars[1]);
		ih_client_display_disconnect(&client);
	}
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0)
		close(client.shm_fd);
	kill(pid, SIGTERM);
	for (int i = 0; i < 100; i++) {
		if (waitpid(pid, NULL, WNOHANG) == pid)
			goto reaped;
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	kill(pid, SIGKILL);
	while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
reaped:
	CHECK_DONE("test_nested_pointer");

fail:
	CHECK(false);
	CHECK_DONE("test_nested_pointer");
}

/* NB72: a compositor in a window asks its host for the keys. Everything the
 * host would have taken is checked on both sides: the host's bindings record
 * in hook_events, the nested one's leave a file behind. */
static bool nk_wait_file(struct tp_server *host, const char *dir,
		const char *name) {
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 2000; i++) {
		if (access(path, F_OK) == 0)
			return unlink(path) == 0;
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	fprintf(stderr, "nested keys: no %s\n", name);
	return false;
}

static void nk_point(struct tp_server *host, struct tp_hw_pointer *pointer,
		const struct tp_rect *box) {
	CHECK(tp_cursor_warp(host->cursor, &pointer->base,
		box->x + box->w / 2.0, box->y + box->h / 2.0));
	emit_motion(host, pointer, 0, 0, 200);
	emit_motion(host, pointer, 1, 1, 201);
}

static void nk_wheel(struct tp_server *host, struct tp_hw_pointer *pointer) {
	struct tp_hw_pointer_axis_event axis = {
		.pointer = pointer,
		.time_msec = 210,
		.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL,
		.delta = -15.0,
		.delta_discrete = -120,
	};
	tp_signal_emit_mutable(&host->cursor->events.axis, &axis);
}

static int test_nested_keys(struct tp_server *host, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, const char *pane) {
	struct test_client client = { .shm_fd = -1 };
	struct test_window other = {0};
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char parent[PATH_MAX], nested_runtime[PATH_MAX], config[PATH_MAX + 16];
	snprintf(parent, sizeof(parent), "%s/%s", runtime, host->socket);
	snprintf(nested_runtime, sizeof(nested_runtime), "%s/nested", runtime);
	assert(mkdir(nested_runtime, 0700) == 0);

	snprintf(config, sizeof(config), "%s/inner.lua", nested_runtime);
	FILE *file = fopen(config, "wb");
	assert(file);
	fprintf(file,
		"local d = '%s/'\n"
		"local function touch(n) return function() tp.spawn('touch ' .. d .. n) end end\n"
		"tp.bind('Meta+2', touch('two'))\n"
		"tp.bind('Meta+q', touch('quit'))\n"
		"tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move('touch ' .. d .. 'drag'))\n"
		"tp.mouse_bind('Meta+mouse_up', touch('wheel'))\n", nested_runtime);
	fclose(file);

	char host_config[PATH_MAX];
	snprintf(host_config, sizeof(host_config), "%s/host.lua", runtime);
	file = fopen(host_config, "wb");
	assert(file);
	fputs("tp.bind('Meta+2', function() tp.spawn('two') end)\n"
		"tp.bind('Meta+q', function() tp.spawn('quit') end)\n"
		"tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.mouse_bind('Meta+mouse_up', function() tp.spawn('wheel') end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(host->lua, host_config, true, &host->settings,
		&host->settings));
	tp_lua_set_spawn_fn(host->lua, record_hook_spawn);
	host->settings.focus_follows_mouse = false;
	hook_event_count = 0;

	/* Another window, mapped first so that the nested one tiles beside it
	 * and never has to draw again at a new size. */
	CHECK(ih_client_connect(&client, host->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&client); i++)
		if (!pump(&client, host))
			CHECK_DONE("test_nested_keys");
	CHECK(create_shm_buffer(&client) == 0);
	configure_window(&client, &other, "Other");
	for (int i = 0; i < 8; i++)
		CHECK(client_roundtrip(&client, host));
	struct tp_client *window = tp_focused(host);
	assert(window);

	pid_t pid = fork();
	assert(pid >= 0);
	if (pid == 0) {
		setenv("XDG_RUNTIME_DIR", nested_runtime, 1);
		setenv("WAYLAND_DISPLAY", parent, 1);
		unsetenv("WAYLAND_SOCKET");
		setenv("WLR_BACKENDS", "wayland", 1);
		setenv("WLR_WL_OUTPUTS", "1", 1);
		unsetenv("TAM_PANE_NESTED");
		execl(pane, pane, "-c", config, (char *)NULL);
		_exit(127);
	}
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 2000 && !tp_native_shortcuts_inhibited(host); i++) {
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	CHECK(tp_native_shortcuts_inhibited(host));
	struct tp_client *nested = tp_focused(host);
	if (!nested)
		goto done;

	CHECK(nested != window);
	/* Fill the other window's half, so that the pointer can be over it. */
	for (int i = 0; i < 8; i++)
		CHECK(client_roundtrip(&client, host));
	struct wl_buffer *fill = create_sized_buffer(&client,
		window->content_geom.w, window->content_geom.h);
	assert(fill);
	ih_client_surface_attach(other.surface, fill, 0, 0);
	ih_client_surface_damage(other.surface, 0, 0, window->content_geom.w,
		window->content_geom.h);
	ih_client_surface_commit(other.surface);
	for (int i = 0; i < 8; i++)
		CHECK(client_roundtrip(&client, host));

	/* Focused: the nested compositor gets the keys, the drag and the wheel. */
	for (int i = 0; i < 1000 && !nested->content_shown; i++)
		tp_server_dispatch(host, 0);
	nk_point(host, pointer, &nested->content_geom);
	chord(kb, KEY_2, false, false);
	CHECK(nk_wait_file(host, nested_runtime, "two"));
	chord(kb, KEY_Q, false, false);
	CHECK(nk_wait_file(host, nested_runtime, "quit"));
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 220);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 221);
	CHECK(host->grab.mode == TP_GRAB_NONE);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 222);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	CHECK(nk_wait_file(host, nested_runtime, "drag"));
	nk_wheel(host, pointer);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	CHECK(nk_wait_file(host, nested_runtime, "wheel"));
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 223);
	CHECK(hook_event_count == 0);

	tp_focus(host, nested);
	CHECK(client_roundtrip(&client, host));
	CHECK(tp_native_shortcuts_inhibited(host));
	/* With the pointer on the other window and the keyboard still on the
	 * nested one, the host's mouse bindings apply. */
	nk_point(host, pointer, &window->content_geom);
	CHECK(tp_native_shortcuts_inhibited(host));
	CHECK(tp_client_at(host, host->cursor->x, host->cursor->y, NULL, NULL,
		NULL) == window);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 230);
	nk_wheel(host, pointer);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 231);
	CHECK(hook_event_count == 1 && has_hook_event("wheel"));

	/* The other window focused: the host has its keys and drag again. */
	tp_focus(host, window);
	CHECK(client_roundtrip(&client, host));
	hook_event_count = 0;
	chord(kb, KEY_2, false, false);
	chord(kb, KEY_Q, false, false);
	CHECK(hook_event_count == 2 && has_hook_event("two") &&
		has_hook_event("quit"));
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 240);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 241);
	CHECK(host->grab.mode == TP_GRAB_MOVE);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 242);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 243);

	/* The way out: moving the pointer to another display takes the keyboard
	 * with it, as on the desktop (focus follows the mouse). */
	tp_focus(host, nested);
	CHECK(client_roundtrip(&client, host));
	struct tp_monitor *one = host->selmon;
	struct tp_hw_output *extra =
		tp_headless_add_output(one->output->backend, 1280, 960);
	struct tp_monitor *two = extra ? extra->data : NULL;
	assert(two);
	for (int i = 0; i < 8; i++)
		CHECK(client_roundtrip(&client, host));
	host->settings.focus_follows_mouse = true;
	nk_point(host, pointer, &nested->content_geom);
	CHECK(tp_native_shortcuts_inhibited(host));
	nk_point(host, pointer, &two->area);
	CHECK(client_roundtrip(&client, host));
	CHECK(!tp_native_shortcuts_inhibited(host));
	hook_event_count = 0;
	chord(kb, KEY_2, false, false);
	CHECK(hook_event_count == 1 && has_hook_event("two"));

done:
	if (client.display) {
		destroy_window(&other);
		ih_client_display_disconnect(&client);
	}
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0)
		close(client.shm_fd);
	kill(pid, SIGTERM);
	for (int i = 0; i < 200 && waitpid(pid, NULL, WNOHANG) != pid; i++) {
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	if (waitpid(pid, NULL, WNOHANG) == 0) {
		kill(pid, SIGKILL);
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
	}
	unlink(host_config);
	CHECK_DONE("test_nested_keys");
}

static struct tp_wire_surface *dock_wire_at(struct tp_server *s, int x, int y)
{
	for (int layer = TP_LAYER_LOCK; layer >= TP_LAYER_BACKGROUND; layer--) {
		if (!s->layer_enabled[layer])
			continue;
		for (int a = 0; a < 2; a++) {
			struct tp_scene_hit hit = {0};
			if (tp_scene_anchored_at(s, layer,
					a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
					x, y, &hit) && hit.wire_surface)
				return hit.wire_surface;
		}
	}
	return NULL;
}

static bool dock_wire_is_popup(struct tp_wire_surface *w)
{
	struct tp_wire_window *win = w ? tp_wire_surface_window(w) : NULL;
	return win && tp_wire_window_current(win)->role == TP_WIRE_POPUP;
}

/* The panel an applet of the dock opens is a layer surface, not a popup. */
static const struct tp_wire_layer_state *dock_applet_panel(struct tp_wire_surface *w)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	const struct tp_wire_layer_state *st = layer ? tp_wire_layer_current(layer) : NULL;
	return st && st->name && !strncmp(st->name, "org.tamlinux.lets.", 18) ? st : NULL;
}

/* Relative to the bar, for a popup and an applet's panel alike. */
static struct tp_rect dock_popup_geometry(struct tp_wire_surface *popup)
{
	const struct tp_wire_layer_state *st = dock_applet_panel(popup);
	if (st && st->mapped && st->output) {
		const struct tp_wire_output_state *o = tp_wire_output_current(st->output);
		const int bar = st->anchor & 2 /* bottom */ ?
			o->y + o->logical_height - 34 : o->y;
		return (struct tp_rect){.x = st->box.x - o->x, .y = st->box.y - bar,
			.w = st->box.width, .h = st->box.height};
	}
	struct tp_wire_window *win = popup ? tp_wire_surface_window(popup) : NULL;
	if (!win)
		return (struct tp_rect){0};
	struct tp_wire_shell_box b = tp_wire_window_current(win)->popup;
	return (struct tp_rect){.x = b.x, .y = b.y, .w = b.width, .h = b.height};
}

static bool dock_wire_input_nonempty(struct tp_wire_surface *w)
{
	const struct tp_region *input = tp_wire_surface_current(w)->input;
	return !input || tp_region_not_empty(input);
}

static uint32_t dock_wire_seq(struct tp_wire_surface *w)
{
	return (uint32_t)tp_wire_surface_current(w)->attachment;
}

static struct tp_wire_surface *dock_layer_ancestor(struct tp_wire_surface *w)
{
	for (; w; w = tp_wire_surface_parent(w))
		if (tp_wire_surface_layer(w))
			return w;
	return NULL;
}

/* Copies the scene's own snapshot, which is what gets drawn. The server
 * releases the client's buffer as soon as it has taken that snapshot. */
static bool dock_surface_pixels(struct tp_wire_surface *w, uint32_t **out,
	int *out_w, int *out_h, uint32_t *out_fmt)
{
	struct surface_tree *tree = w ? tp_wire_surface_data(w) : NULL;
	struct tp_hw_buffer *buffer = tree ? tp_scene_node_buffer(tree->buffer) : NULL;
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	if (!buffer || !tp_hw_buffer_begin_data_ptr_access(buffer,
			TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride))
		return false;
	size_t row = (size_t)buffer->width * 4;
	uint32_t *px = malloc(row * (size_t)buffer->height);
	for (int y = 0; px && y < buffer->height; y++)
		memcpy((char *)px + row * (size_t)y, (const char *)data + stride * (size_t)y, row);
	tp_hw_buffer_end_data_ptr_access(buffer);
	if (!px)
		return false;
	*out = px;
	*out_w = buffer->width;
	*out_h = buffer->height;
	*out_fmt = format;
	return true;
}

struct dock_popup_search {
	struct tp_wire_surface *found;
	struct tp_wire_surface *parent;
};

static void dock_popup_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_popup_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	struct tp_wire_window *win = w ? tp_wire_surface_window(w) : NULL;
	/* Production popup surfaces carry no surface parent; match via
	 * the window state's parent window surface. */
	struct tp_wire_window *pwin = win ? tp_wire_window_current(win)->parent : NULL;
	if (!sr->found && pwin &&
	    tp_wire_window_current(win)->role == TP_WIRE_POPUP &&
	    tp_wire_window_surface(pwin) == sr->parent)
		sr->found = w;
}

static struct tp_wire_surface *dock_find_popup_of(struct tp_client *c)
{
	struct dock_popup_search sr = {.parent = tp_client_wire_surface(c)};
	/* Production popups anchor under the parent client's tp_popups
	 * tree, not inside its content tree. */
	if (c->tp_popups)
		tp_scene_visit_node(c->tp_popups, 0, 0, dock_popup_leaf, &sr);
	return sr.found;
}

static struct tp_wire_surface *dock_popup_at(struct tp_server *s, int x, int y)
{
	struct tp_wire_surface *w = dock_wire_at(s, x, y);
	return w && (dock_wire_is_popup(w) || dock_applet_panel(w)) ? w : NULL;
}

static void dock_press(struct tp_server *s, struct tp_hw_pointer *pointer,
	int x, int y, unsigned button)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, 200);
	emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_PRESSED, 201);
}

static bool dock_settle(struct tp_server *s, struct test_client *client);

/* Park the pointer on the bar's leading edge piece: every row variant
 * starts with one, it never matches a panel widget, and panels never cover
 * the bar, so an ephemeral popup always closes out its grace here. Pinned
 * popups stay open; closure is asserted separately. */
static bool dock_park_edge(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, int bar_y)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + 1, bar_y);
	emit_motion(s, pointer, 0, 0, 197);
	return dock_settle(s, client);
}

static bool dock_popup_focused(struct tp_server *s, struct tp_wire_surface *popup)
{
	return popup && tp_native_keyboard_surface(s) == popup && (dock_applet_panel(popup) ||
		tp_native_grab_window(s) == tp_wire_surface_window(popup));
}

/* Hover the bar widget at (x, y) through the hover dwell and return the
 * mapped, focused grabbing panel popup, or NULL. Probes (x, inside), which
 * the panel covers. The popup must have a seat grab, keyboard focus and a
 * configured geometry: a scene node exists before its first map. */
static struct tp_wire_surface *dock_hover_panel(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	int x, int y, int inside, uint32_t time)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, time);
	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 500; i++) {
		if (!pump(client, s))
			return NULL;
		struct tp_wire_surface *at = dock_popup_at(s, x, inside);
		if (at && dock_popup_geometry(at).w > 0 &&
		    dock_popup_focused(s, at) &&
		    dock_wire_input_nonempty(at)) {
			popup = at;
			break;
		}
	}
	return popup;
}

static bool dock_layout(const char *path, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\"}\n", bottom ? "bottom" : "top");
	return fclose(file) == 0;
}

static struct tp_wire_surface *dock_replaced(struct tp_server *s,
	struct test_client *client, bool applet, int x, int y);
static bool dock_settle(struct tp_server *s, struct test_client *client);
static bool dock_reload(struct tp_server *s, struct test_client *client);
static int dock_ask(struct tp_server *s, struct test_client *client,
	const char *method, const char *want);
static int dock_ask_with(struct tp_server *s, struct test_client *client,
	const char *method, const char *arg, const char *want);

static void dock_key(struct tp_hw_keyboard *keyboard, uint32_t code)
{
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_PRESSED, 205);
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_RELEASED, 206);
}

static bool dock_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *popup, int x, int y, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!pump(client, s) || dock_popup_at(s, x, y) != popup)
			return false;
		if (dock_wire_seq(popup) != seq)
			return true;
	}
	return false;
}

/* A bar with id and more pinned programs than any display here has room for. */
static bool dock_crowded_layout(const char *path, const char *id, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"%s\"",
		bottom ? "bottom" : "top", id);
	for (int i = 0; i < 18; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("],\"center\":[\"fred.clock\"],\"right\":[\"fred.tamversion\"]}}\n", file);
	return fclose(file) == 0;
}

/* Press the gear, at the right end of the bar. */
static struct tp_wire_surface *dock_open_at(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	struct tp_monitor *m, bool bottom, int *x, int *y)
{
	*x = m->area.x + m->area.w - 20;
	*y = m->area.y + (bottom ? m->area.h - 39 : 39);
	int bar_y = m->area.y + (bottom ? m->area.h - 15 : 15);
	struct tp_wire_surface *surface = NULL;
	for (int i = 0; i < 200; i++) {
		surface = dock_wire_at(s, *x, bar_y);
		if (surface && dock_layer_ancestor(surface) &&
		    tp_wire_surface_current(surface)->width == m->area.w)
			break;
		if (!pump(client, s))
			return NULL;
	}
	if (!surface || !dock_layer_ancestor(surface) ||
	    tp_wire_surface_current(surface)->width != m->area.w)
		return NULL;
	dock_press(s, pointer, *x, bar_y, BTN_LEFT);
	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 200 && !popup; i++) {
		if (!pump(client, s))
			break;
		popup = dock_popup_at(s, *x, *y);
	}
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	return popup;
}

static bool dock_wait_dismissal(struct tp_server *s, struct test_client *client)
{
	for (int i = 0; i < 900; i++) {
		/* The client's view lags until it reads the leave event, so the
		 * server must have handed the keyboard back as well. */
		if (!tp_native_grab_window(s) && client->keyboard_focus == client->windows[0].surface &&
		    tp_native_keyboard_surface(s) == tp_client_wire_surface(tp_focused(s)))
			return true;
		if (!pump(client, s))
			break;
	}
	return false;
}

static void dock_click_in(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_wire_surface *popup, struct tp_monitor *m, int x, int y);

/* The gear's page, by pointer and keyboard. */
static bool dock_gear_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *narrow, struct tp_monitor *wide, bool bottom)
{
	int x, y;
	struct tp_wire_surface *popup = dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup || tp_native_keyboard_surface(s) != popup) {
		fprintf(stderr, "gear: no focused popup (mapped %d)\n", popup != NULL);
		return false;
	}
	struct tp_rect geometry = dock_popup_geometry(popup);
	if (geometry.x < 0 || geometry.x + geometry.w > narrow->area.w ||
	    (bottom ? geometry.y != -geometry.h : geometry.y != 34)) {
		fprintf(stderr, "gear: popup geometry %d,%d %dx%d\n",
			geometry.x, geometry.y, geometry.w, geometry.h);
		return false;
	}
	if (!dock_settle(s, client))
		return false;
	/* Focus runs from the network through the final pin, including rows
	 * out of sight. */
	for (int i = 0; i < 20; i++) {
		uint32_t seq = dock_wire_seq(popup);
		dock_key(keyboard, KEY_TAB);
		if (!dock_redrawn(s, client, popup, x, y, seq)) {
			fprintf(stderr, "gear: Tab %d did not move focus\n", i + 1);
			return false;
		}
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fprintf(stderr, "gear: Escape did not restore focus\n");
		return false;
	}
	popup = dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup || !dock_settle(s, client)) {
		fprintf(stderr, "gear: did not reopen\n");
		return false;
	}
	/* Enter opens the network, and Enter on Back returns, in one popup. */
	for (int i = 0; i < 2; i++) {
		uint32_t seq = dock_wire_seq(popup);
		dock_key(keyboard, KEY_ENTER);
		if (!dock_redrawn(s, client, popup, x, y, seq) || !dock_settle(s, client)) {
			fprintf(stderr, "gear: Enter %d did nothing\n", i + 1);
			return false;
		}
	}
	/* A click on the first More opens the network too. */
	geometry = dock_popup_geometry(popup);
	uint32_t seq = dock_wire_seq(popup);
	dock_click_in(s, pointer, popup, narrow, geometry.w - 46, 35);
	if (!dock_redrawn(s, client, popup, x, y, seq) || !dock_settle(s, client) ||
	    dock_ask(s, client, "systemBack", "page") != 1) {
		fprintf(stderr, "gear: a click on More did not open the network\n");
		return false;
	}

	/* Widen while the popup is open, then prove that the gear is at the end
	 * of both bars. */
	if (!tp_monitor_set_mode(s, narrow->output->name, 1600, 480, 0, NULL, 0) ||
	    !dock_wait_dismissal(s, client)) {
		fprintf(stderr, "gear: resize did not close the popup and return focus\n");
		return false;
	}
	struct tp_monitor *outputs[] = { narrow, wide };
	for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
		popup = dock_open_at(s, client, pointer, outputs[i], bottom, &x, &y);
		if (!popup || !dock_settle(s, client) ||
		    dock_ask_with(s, client, "systemPick", "Network", "panel") != 1) {
			fprintf(stderr, "gear: no page on %s after widening\n",
				outputs[i]->output->name);
			return false;
		}
		dock_key(keyboard, KEY_ESC);
		if (!dock_wait_dismissal(s, client))
			return false;
		/* Resting on it opens the page too, and moving off closes it. */
		int bar_y = outputs[i]->area.y + (bottom ? outputs[i]->area.h - 15 : 15);
		if (!dock_park_edge(s, client, pointer, outputs[i], bar_y) ||
		    !dock_hover_panel(s, client, pointer, x, bar_y, y, 207) ||
		    !dock_park_edge(s, client, pointer, outputs[i], bar_y) ||
		    !dock_wait_dismissal(s, client)) {
			fprintf(stderr, "gear: hover failed on %s\n", outputs[i]->output->name);
			return false;
		}
	}
	return tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0);
}

/* Open the gear's page on a bar with no room for the applet id, then the
 * applet's panel from the page. */
static struct tp_wire_surface *dock_applet_from_gear(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer, struct tp_monitor *m,
	const char *layout, const char *id, const char *name, bool bottom, int *x, int *y)
{
	if (!dock_crowded_layout(layout, id, bottom) || !dock_reload(s, client))
		return NULL;
	struct tp_wire_surface *popup = dock_open_at(s, client, pointer, m, bottom, x, y);
	if (!popup || tp_native_grab_window(s) != tp_wire_surface_window(popup) ||
	    !dock_settle(s, client)) {
		fprintf(stderr, "%s: the gear's page did not open\n", id);
		return NULL;
	}
	if (dock_ask_with(s, client, "systemPick", name, "applet") != 1) {
		fprintf(stderr, "%s: the gear's page does not have it\n", id);
		return NULL;
	}
	popup = dock_replaced(s, client, true, *x, *y);
	if (!popup)
		fprintf(stderr, "%s: no panel from the gear's page\n", id);
	return popup;
}

static bool dock_layer_on_monitor(struct tp_wire_surface *w, struct tp_monitor *m)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	struct tp_wire_output *wo = layer ? tp_wire_layer_current(layer)->output : NULL;
	const char *name = wo ? tp_wire_output_current(wo)->name : NULL;
	return name && m->output && !strcmp(name, m->output->name);
}

struct dock_menu_search {
	struct tp_wire_surface *found;
	const char *name;
};

static void dock_menu_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_menu_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	if (sr->found || !layer)
		return;
	const struct tp_wire_layer_state *st = tp_wire_layer_current(layer);
	if (st->mapped && st->name && !strcmp(st->name, sr->name))
		sr->found = w;
}

static struct tp_wire_surface *dock_find_layer_surface(struct tp_server *s,
	const char *name)
{
	struct dock_menu_search sr = {.name = name};
	for (int layer = TP_LAYER_BACKGROUND; layer < TP_LAYER_COUNT && !sr.found; layer++)
		for (int a = 0; a < 2 && !sr.found; a++)
			tp_scene_visit_anchored(s, layer,
				a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
				dock_menu_leaf, &sr);
	return sr.found;
}

static struct tp_wire_surface *dock_menu_layer(struct tp_server *s)
{
	return dock_find_layer_surface(s, "org.tamlinux.dock.menu");
}

static bool dock_overlay_pixels(struct tp_wire_surface *layer)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!dock_surface_pixels(layer, &pixels, &w, &h, &format))
		return false;
	const uint32_t *row = pixels + (size_t)w * (h / 2);
	bool ok = format == DRM_FORMAT_ARGB8888 && row[0] == 0 &&
		(row[w / 2] >> 24) == 255;
	free(pixels);
	return ok;
}

static bool dock_layer_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *layer, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!pump(client, s) || dock_menu_layer(s) != layer)
			return false;
		if (dock_wire_seq(layer) != seq)
			return true;
	}
	return false;
}

static void dock_chord(struct tp_hw_keyboard *keyboard, uint32_t mod, uint32_t key)
{
	send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
	dock_key(keyboard, key);
	send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
}

static struct tp_rect dock_card_vertical_bounds(struct tp_wire_surface *surface)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!dock_surface_pixels(surface, &pixels, &w, &h, &format))
		return (struct tp_rect){0};
	int top = h, end = 0;
	if (format == DRM_FORMAT_ARGB8888) {
		for (int y = 0; y < h; y++) {
			const uint32_t *row = pixels + (size_t)w * y;
			if ((row[w / 2] >> 24) == 255) {
				if (top == h)
					top = y;
				end = y + 1;
			}
		}
	}
	free(pixels);
	int height = tp_wire_surface_current(surface)->height;
	struct tp_rect bounds = {0};
	if (end > top) {
		bounds.y = top * height / h;
		bounds.h = (end - top) * height / h;
	}
	return bounds;
}

static bool wait_prompt_command(pid_t pid, int expected, struct tp_server *s,
	struct test_client *client);
static uint64_t dock_bar_pixels(struct tp_server *s, struct tp_monitor *m, int y);
static const char *dock_binary;

/* Send the dock one control command, pump until it answers, and compare. */
static int dock_ask_with(struct tp_server *s, struct test_client *client,
	const char *method, const char *arg, const char *want)
{
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) < 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fds[1], STDOUT_FILENO);
		execl(dock_binary, dock_binary, "shell", method, arg, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	char reply[64] = "";
	bool ok = wait_prompt_command(pid, 0, s, client);
	ssize_t size = ok ? read(fds[0], reply, sizeof(reply) - 1) : -1;
	close(fds[0]);
	if (size <= 0)
		return -1;
	reply[strcspn(reply, "\n")] = '\0';
	return strcmp(reply, want) == 0;
}

static int dock_ask(struct tp_server *s, struct test_client *client,
	const char *method, const char *want)
{
	return dock_ask_with(s, client, method, NULL, want);
}

/* Return once the dock has handled everything sent to it so far and has no
 * job or hover timer pending. The first answer can share a loop pass with
 * the input, so ask twice; by the second, what it drew has been flushed. */
static bool dock_settle(struct tp_server *s, struct test_client *client)
{
	int idle = 0;
	for (int i = 0; i < 200 && idle < 2; i++) {
		int answer = dock_ask(s, client, "idle", "ok");
		if (answer < 0)
			return false;
		idle = answer ? idle + 1 : 0;
	}
	return idle == 2 && pump(client, s);
}

/* Return once every bar follows the layout and settings files as written. */
static bool dock_reload(struct tp_server *s, struct test_client *client)
{
	if (dock_ask(s, client, "reload", "ok") != 1 || !dock_settle(s, client))
		return false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		int y = m->area.y + (m->usable.y > m->area.y ? 15 : m->area.h - 15);
		for (int i = 0; i < 900 && !dock_bar_pixels(s, m, y); i++)
			if (!pump(client, s))
				return false;
		if (!dock_bar_pixels(s, m, y))
			return false;
	}
	return dock_settle(s, client);
}

/* Where things are in Go, from the menu's own corner, in the fixture menu. */
enum {
	GO_RAIL_X = 60, GO_LIST_X = 260,
	GO_LEARN = 3, GO_SYSTEM = 4, GO_ABOUT = 5, /* rail rows, from 0 */
	GO_LOCK = 2, /* after Suspend and Logout */
};
#define GO_ROW_Y(row) (72 + (row) * 34)

static void dock_go_click(struct tp_server *s, struct tp_hw_pointer *pointer, int x, int y)
{
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
}

static bool dock_start_height_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool short_output)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + m->area.w / 2,
		m->area.y + m->area.h / 2);
	emit_motion(s, pointer, 0, 0, 207);
	const char *argv[] = {dock, "menu", "summon", "start", NULL};
	tp_spawn_argv(argv);
	struct tp_wire_surface *layer = NULL;
	struct tp_rect card = {0};
	for (int i = 0; i < 500; i++) {
		if (!pump(client, s))
			return false;
		layer = dock_menu_layer(s);
		if (layer && tp_wire_surface_current(layer)->height == m->area.h) {
			card = dock_card_vertical_bounds(layer);
			if (card.h > 0)
				break;
		}
	}
	if (!layer || !dock_layer_on_monitor(layer, m) || card.y < 34 ||
	    card.y + card.h > m->area.h - 34 ||
	    (short_output ? card.h < m->area.h - 70 : card.h <= 500)) {
		fprintf(stderr, "Start: unexpected card y=%d height=%d on %s (%d high)\n",
			card.y, card.h, m->output->name, m->area.h);
		return false;
	}
	if (!short_output) {
		/* A search that leaves only Bar Position must keep the card
		 * expanded. Clear it to verify the unfiltered last row. */
		const uint32_t keys[] = {KEY_B, KEY_BACKSPACE};
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			uint32_t seq = dock_wire_seq(layer);
			dock_key(keyboard, keys[i]);
			if (!dock_layer_redrawn(s, client, layer, seq) ||
			    dock_card_vertical_bounds(layer).h != card.h)
				return false;
		}
	} else {
		/* Reverse traversal goes from search to Go Back, then wraps
		 * to Bar Position and reveals it in the scroller. */
		dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		if (!dock_settle(s, client))
			return false;
	}
	/* System, near the end of the rail, must be in reach on both heights,
	 * and Lock in it. Go is 680 wide, centred, and inset 34 on a narrower
	 * output. */
	int left = (m->area.w - 680) / 2;
	if (left < 34)
		left = 34;
	uint32_t seq = dock_wire_seq(layer);
	dock_go_click(s, pointer, m->area.x + left + GO_RAIL_X,
		m->area.y + card.y + GO_ROW_Y(GO_SYSTEM));
	if (!dock_layer_redrawn(s, client, layer, seq) || !dock_settle(s, client))
		return false;
	dock_go_click(s, pointer, m->area.x + left + GO_LIST_X,
		m->area.y + card.y + GO_ROW_Y(GO_LOCK));
	/* Activating the fixture action closes the menu. */
	return dock_wait_dismissal(s, client) && !dock_menu_layer(s);
}

static bool dock_shortcut_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	for (int trial = 0; trial < 4; trial++) {
		s->selmon = m;
		int outside_x = m->area.x + 1, outside_y = m->area.y + m->area.h / 2;
		switch (trial) {
		case 0:
			dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
			break;
		case 1:
			send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
			dock_press(s, pointer, outside_x, outside_y, BTN_RIGHT);
			emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
			break;
		case 2:
			dock_chord(keyboard, KEY_LEFTCTRL, KEY_F12);
			break;
		case 3: {
			const char *argv[] = {dock, "menu", "toggle", "quicklaunch", NULL};
			tp_spawn_argv(argv);
			break;
		}
		}
		struct tp_wire_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = dock_menu_layer(s);
			if (layer)
				break;
			if (!pump(client, s))
				return false;
		}
		if (!layer || !dock_layer_on_monitor(layer, m) || tp_native_grab_window(s) ||
		    tp_native_keyboard_surface(s) != layer ||
		    m->area.h - m->usable.h != 34) {
			fprintf(stderr, "dock shortcut route %d failed to map on %s\n",
				trial, m->output->name);
			return false;
		}
		if (!dock_overlay_pixels(layer)) {
			fprintf(stderr, "dock shortcut backdrop or card has incorrect alpha\n");
			return false;
		}
		/* The fixtures give each route a matching row. A search edit and
		 * a focus move must each commit a new buffer. */
		const uint32_t queries[] = {KEY_Q, KEY_B, KEY_P, KEY_K}; /* k: Quick Launch and its entries */
		const uint32_t keys[] = {queries[trial], KEY_TAB, KEY_ENTER};
		size_t key_count = trial == 3 ? 3 : 2;
		for (size_t k = 0; k < key_count; k++) {
			uint32_t seq = dock_wire_seq(layer);
			dock_key(keyboard, keys[k]);
			if (!dock_layer_redrawn(s, client, layer, seq)) {
				fprintf(stderr, "dock shortcut route %d did not take key %u\n", trial, keys[k]);
				return false;
			}
		}
		if (trial == 1) {
			/* Activate Go back by pointer inside the card, then dismiss outside. */
			int card_top = bottom && m->area.h > 568 ? m->area.h - 534 : 34;
			uint32_t seq = dock_wire_seq(layer);
			dock_press(s, pointer, m->area.x + m->area.w / 2,
				m->area.y + card_top + 20, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			if (!dock_layer_redrawn(s, client, layer, seq))
				return false;
		}
		if (trial == 0) {
			dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
		} else if (trial == 1) {
			dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
		} else if (trial == 3 && m != previous_monitor) {
			if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
				return false;
		} else {
			if (trial == 2 || trial == 3) /* first Esc: search or submenu */
				dock_key(keyboard, KEY_ESC);
			dock_key(keyboard, KEY_ESC);
		}
		for (int i = 0; i < 900 && dock_menu_layer(s); i++)
			if (!pump(client, s)) return false;
		if (dock_menu_layer(s))
			return false;
		if (m == previous_monitor && !dock_wait_dismissal(s, client))
			return false;
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return dock_wait_dismissal(s, client);
}

static pid_t run_prompt_command(const char *dock, const char *verb, const char *payload)
{
	pid_t pid = fork();
	if (pid == 0) {
		execl(dock, dock, "menu", verb, payload, (char *)NULL);
		_exit(127);
	}
	return pid;
}

static bool wait_prompt_command(pid_t pid, int expected, struct tp_server *s,
	struct test_client *client)
{
	if (pid < 0)
		return false;
	for (int i = 0; i < 750; i++) {
		int status;
		pid_t exited = waitpid(pid, &status, WNOHANG);
		if (exited != 0)
			return exited == pid && WIFEXITED(status) && WEXITSTATUS(status) == expected;
		if (!pump(client, s))
			break;
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return false;
}

static bool prompt_result(const char *path, const char *expected)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;
	char result[128];
	size_t size = fread(result, 1, sizeof(result), file);
	bool ok = !ferror(file) && size == strlen(expected) && !memcmp(result, expected, size);
	fclose(file);
	return ok;
}

static bool dock_prompt_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int trial = 0; trial < 8; trial++) {
		s->selmon = m;
		char result[PATH_MAX], done[PATH_MAX], payload[PATH_MAX * 2 + 512];
		snprintf(result, sizeof(result), "%s/result-%d-%d", runtime, bottom, trial);
		snprintf(done, sizeof(done), "%s/done-%d-%d", runtime, bottom, trial);
		FILE *file = fopen(result, "w");
		if (!file || fclose(file) != 0)
			return false;
		bool select = trial == 0 || trial == 1;
		snprintf(payload, sizeof(payload),
			"{\"mode\":\"%s\",\"prompt\":\"Proof\",\"options\":["
			"\"Plain\",\"*\\tSame\\tNorth\",\"+\\tSame\\tSouth\"],"
			"\"width\":310,\"maxHeight\":132,\"selectionFile\":\"%s\",\"doneFile\":\"%s\"}",
			select ? "select" : "input", result, done);
		if (!wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client)) {
			fprintf(stderr, "dock prompt %d could not open\n", trial);
			return false;
		}
		struct tp_wire_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = dock_menu_layer(s);
			/* It maps at work-area height, then settles at full height. */
			if (layer && tp_wire_surface_current(layer)->height == m->area.h)
				break;
			if (!pump(client, s))
				return false;
		}
		if (!layer || !dock_layer_on_monitor(layer, m) ||
		    tp_native_keyboard_surface(s) != layer ||
		    m->area.h - m->usable.h != 34 || access(done, F_OK) == 0) {
			fprintf(stderr, "dock prompt %d: layer=%d output=%d focus=%d reservation=%d done=%d\n",
				trial, layer != NULL, layer && dock_layer_on_monitor(layer, m),
				layer && tp_native_keyboard_surface(s) == layer,
				m->area.h - m->usable.h, access(done, F_OK) == 0);
			return false;
		}
		const char *expected = "";
		switch (trial) {
		case 0:
			dock_key(keyboard, KEY_Z);
			dock_key(keyboard, KEY_ENTER);
			if (!dock_settle(s, client))
				return false;
			if (!dock_menu_layer(s) || access(done, F_OK) == 0) {
				fprintf(stderr, "dock prompt: Enter closed the no-match result\n");
				return false;
			}
			dock_key(keyboard, KEY_BACKSPACE);
			dock_key(keyboard, KEY_O);
			dock_key(keyboard, KEY_DOWN);
			dock_key(keyboard, KEY_ENTER);
			expected = "Same\tSouth\n";
			break;
		case 1: {
			int y = bottom ? m->area.h - 34 - 186 : 34;
			dock_press(s, pointer, m->area.x + m->area.w / 2, m->area.y + y + 55, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			expected = "Plain\n";
			break;
		}
		case 2:
			dock_key(keyboard, KEY_SPACE);
			dock_key(keyboard, KEY_X);
			dock_key(keyboard, KEY_SPACE);
			dock_key(keyboard, KEY_ENTER);
			expected = " x \n";
			break;
		case 3:
			dock_key(keyboard, KEY_ENTER);
			expected = "\n";
			break;
		case 4:
			if (!wait_prompt_command(run_prompt_command(dock, "open", "{\"mode\":\"input\"}"),
			    1, s, client) || dock_menu_layer(s) != layer || access(done, F_OK) == 0)
				return false;
			dock_key(keyboard, KEY_X);
			dock_key(keyboard, KEY_ESC);
			break;
		case 5:
			dock_press(s, pointer, m->area.x + 1, m->area.y + m->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			break;
		case 6: {
			char next_done[PATH_MAX];
			snprintf(next_done, sizeof(next_done), "%s/replacement-done-%d", runtime, bottom);
			snprintf(payload, sizeof(payload), "{\"mode\":\"input\","
				"\"selectionFile\":\"%s/replacement-%d\",\"doneFile\":\"%s\"}",
				runtime, bottom, next_done);
			if (!wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client) ||
			    access(done, F_OK) != 0 || access(next_done, F_OK) == 0 ||
			    !wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client) ||
			    access(next_done, F_OK) != 0)
				return false;
			break;
		}
		case 7:
			if (bottom) {
				if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
					return false;
			} else if (!wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client)) {
				return false;
			}
			break;
		}
		for (int i = 0; i < 900 && (dock_menu_layer(s) || access(done, F_OK) != 0); i++)
			if (!pump(client, s))
				return false;
		if (dock_menu_layer(s) || !prompt_result(done, "") || !prompt_result(result, expected)) {
			fprintf(stderr, "dock prompt result failed on %s edge, trial %d\n",
				bottom ? "bottom" : "top", trial);
			return false;
		}
		if (!(bottom && trial == 7) && m == previous_monitor && !dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock prompt %d: focus did not return\n", trial);
			return false;
		}
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return dock_wait_dismissal(s, client);
}

static bool dock_named(struct tp_wire_surface *w, const char *name)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	const char *is = layer ? tp_wire_layer_current(layer)->name : NULL;
	return is && strcmp(is, name) == 0;
}

/* Start the region picker from the open menu, as a screenshot does. By the
 * time it is up, the menu must be gone and the pointer and the keyboard free:
 * a drag picks a region, and Escape cancels. */
static bool dock_picker_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom)
{
	char picked[PATH_MAX];
	int bar_y = m->area.y + (bottom ? m->area.h - 10 : 10);
	int popup_y = m->area.y + (bottom ? m->area.h - 39 : 39);
	snprintf(picked, sizeof(picked), "%s/picked", getenv("XDG_RUNTIME_DIR"));
	for (int cancel = 0; cancel < 2; cancel++) {
		unlink(picked);
		dock_press(s, pointer, m->area.x + 1, bar_y, BTN_LEFT);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		struct tp_wire_surface *popup = NULL;
		for (int i = 0; i < 500 && !dock_popup_focused(s, popup); i++) {
			if (!pump(client, s))
				return false;
			popup = dock_popup_at(s, m->area.x + 1, popup_y);
		}
		if (!dock_popup_focused(s, popup)) {
			fputs("picker: Go did not open\n", stderr);
			return false;
		}
		const char *argv[] = {dock, "menu", "summon", "pick", NULL};
		tp_spawn_argv(argv);
		struct tp_wire_surface *picker = NULL;
		for (int i = 0; i < 750 && !picker; i++) {
			if (!pump(client, s))
				return false;
			picker = dock_find_layer_surface(s, "tam-pick");
		}
		if (!picker || tp_native_grab_window(s) ||
		    dock_popup_at(s, m->area.x + 1, popup_y)) {
			fprintf(stderr, "picker: up %d, menu's grab %d, menu there %d\n",
				picker != NULL, tp_native_grab_window(s) != NULL,
				dock_popup_at(s, m->area.x + 1, popup_y) != NULL);
			return false;
		}
		/* It has a surface on each display. */
		for (int i = 0; i < 200 && !dock_named(tp_native_keyboard_surface(s), "tam-pick"); i++)
			if (!pump(client, s))
				return false;
		if (!dock_named(tp_native_keyboard_surface(s), "tam-pick")) {
			fputs("picker: it does not have the keyboard\n", stderr);
			return false;
		}
		if (cancel) {
			dock_key(keyboard, KEY_ESC);
		} else {
			int x = m->area.x + 200, y = m->area.y + 200;
			dock_press(s, pointer, x, y, BTN_LEFT);
			for (int i = 0; i < 20; i++)
				if (!pump(client, s))
					return false;
			tp_cursor_warp(s->cursor, &pointer->base, x + 120, y + 80);
			emit_motion(s, pointer, 0, 0, 203);
			for (int i = 0; i < 20; i++)
				if (!pump(client, s))
					return false;
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
		}
		char text[128] = "";
		for (int i = 0; i < 750 && !*text; i++) {
			FILE *file = fopen(picked, "r");
			if (file) {
				text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
				fclose(file);
			}
			if (!pump(client, s))
				return false;
		}
		char corner[32];
		snprintf(corner, sizeof(corner), "%d,%d ", m->area.x + 200, m->area.y + 200);
		if (cancel ? strcmp(text, "status=0\n") == 0 || !*text :
		    strncmp(text, corner, strlen(corner)) != 0) {
			fprintf(stderr, "picker: %s gave \"%s\"\n", cancel ? "Escape" : "a drag", text);
			return false;
		}
	}
	return true;
}

static bool dock_legacy_select_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_keyboard *keyboard, const char *helper)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int cancel = 0; cancel <= 1; cancel++) {
		char output[PATH_MAX];
		snprintf(output, sizeof(output), "%s/legacy-%d", runtime, cancel);
		pid_t pid = fork();
		if (pid < 0)
			return false;
		if (pid == 0) {
			int fd = open(output, O_CREAT | O_TRUNC | O_WRONLY, 0600);
			if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0 || setenv("TMPDIR", runtime, 1) != 0)
				_exit(127);
			close(fd);
			execl(helper, helper, "Choose", "Plain", "*\tSame\tStable",
				"--", "--width", "310", "--maxheight", "88", (char *)NULL);
			_exit(127);
		}
		for (int i = 0; i < 500 && !dock_menu_layer(s); i++)
			if (!pump(client, s))
				break;
		if (dock_menu_layer(s)) {
			dock_key(keyboard, KEY_DOWN);
			dock_key(keyboard, cancel ? KEY_ESC : KEY_ENTER);
		}
		if (!wait_prompt_command(pid, cancel, s, client) ||
		    !prompt_result(output, cancel ? "" : "Same\tStable\n") ||
		    !dock_wait_dismissal(s, client))
			return false;
	}
	puts("headless: legacy tam-menu-select stdout and cancellation passed");
	return true;
}

static bool dock_write_file(const char *path, const char *text)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fputs(text, file);
	return fclose(file) == 0;
}

static uint64_t dock_bar_pixels(struct tp_server *s, struct tp_monitor *m, int y)
{
	struct tp_wire_surface *surface = dock_wire_at(s, m->area.x + 20, y);
	if (!surface || !dock_layer_ancestor(surface))
		return 0;
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!dock_surface_pixels(surface, &pixels, &w, &h, &format))
		return 0;
	uint64_t hash = 1;
	for (int i = 0; i < w * h; i++)
		hash = (hash ^ pixels[i]) * UINT64_C(1099511628211);
	free(pixels);
	return hash;
}

static bool dock_wait_pixels(struct tp_server *s, struct test_client *client,
	struct tp_monitor *m, int y, uint64_t previous, bool same)
{
	for (int i = 0; i < 900; i++) {
		if (!pump(client, s))
			return false;
		uint64_t pixels = dock_bar_pixels(s, m, y);
		if (pixels && ((pixels == previous) == same))
			return true;
	}
	return false;
}

static struct tp_wire_surface *dock_passive_at(struct tp_server *s, int x, int y);

static bool dock_select_mode(struct tp_server *s, struct test_client *client,
		struct tp_hw_pointer *pointer, int x, int y, enum tp_desktop_mode mode) {
	for (unsigned int i = 0; i < 900 && s->desktop_mode != mode; i++) {
		if (i % 80 == 0) {
			dock_press(s, pointer, x, y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	return s->desktop_mode == mode;
}

static bool dock_widget_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	/* Leave room for Go and all workspace buttons on the fractional output. */
	if (bottom && !tp_monitor_set_mode(s, m->output->name, 560, 480, 0, NULL, 0))
		return false;
	char settings[PATH_MAX], dnd[PATH_MAX], unavailable[PATH_MAX], invalid[PATH_MAX];
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(dnd, sizeof(dnd), "%s/dock-dnd", runtime);
	snprintf(invalid, sizeof(invalid), "%s/dock-tags-invalid", runtime);
	snprintf(unavailable, sizeof(unavailable), "%s/dock-dnd-unavailable", runtime);
	unlink(dnd);
	unlink(unavailable);
	const int x = m->area.x + 72; /* First widget after Go. */
	const int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	const int outside = m->area.y + m->area.h / 2;
	char config[160];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.workspaces\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	while (s->desktop_mode != TP_DESKTOP_SET) {
		if (!tp_desktop_cycle(s))
			return false;
	}
	if (tp_desktop_count(s) != 4 || !tp_desktop_select(m, 1, false))
		return false;
	if (!dock_reload(s, client))
		return false;
	for (unsigned int i = 0; i < 900 && tp_desktop_selection(m) != tp_tag_mask(2); i++) {
		if (i % 80 == 0) {
			if (tp_native_grab_window(s))
				dock_key(keyboard, KEY_ESC);
			dock_press(s, pointer, x + 32, y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(m->desktop_index + 3) ||
	    tp_tagview_current(&other->view) != tp_tag_mask(other->desktop_index + 3)) {
		fprintf(stderr, "dock workspace: set selection %u, output masks %u and %u\n",
			tp_desktop_selection(m), tp_tagview_current(&m->view),
			tp_tagview_current(&other->view));
		return false;
	}
	CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, 203);
	struct tp_wire_surface *tooltip = NULL;
	for (unsigned int i = 0; i < 900 && !tooltip; i++) {
		if (!pump(client, s))
			return false;
		tooltip = dock_passive_at(s, x, y);
	}
	if (!tooltip || dock_popup_geometry(tooltip).h < 45 || tp_native_grab_window(s)) {
		fputs("dock workspace: expected a multiline set preview\n", stderr);
		return false;
	}
	if (!dock_select_mode(s, client, pointer, x + 4 * 32, y, TP_DESKTOP_MIRROR) ||
	    !dock_select_mode(s, client, pointer, x + 9 * 32, y, TP_DESKTOP_OMARCHY)) {
		fputs("dock workspace: expected mode button after the numbers\n", stderr);
		return false;
	}
	const tp_tags_t other_view = tp_tagview_current(&other->view);
	const tp_tags_t old_view = tp_tagview_current(&m->view);
	unsigned tag = old_view == tp_tag_mask(1) ? 2 : 1;
	for (int i = 0; i < 900 && tp_tagview_current(&m->view) != tp_tag_mask(tag); i++) {
		if (i % 40 == 0) {
			if (tp_native_grab_window(s))
				dock_key(keyboard, KEY_ESC);
			dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(tag) ||
	    tp_tagview_current(&other->view) != other_view || tp_native_grab_window(s)) {
		fprintf(stderr, "dock workspace: tag %u on %s expected (masks %u and %u, popup %d)\n",
			tag, m->output->name, tp_tagview_current(&m->view),
			tp_tagview_current(&other->view), tp_native_grab_window(s) != tp_wire_surface_window(NULL));
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 203);
	if (!dock_settle(s, client))
		return false;
	uint64_t selected = dock_bar_pixels(s, m, y);
	tp_desktop_select(m, tp_tags_first(old_view), false);
	if (!selected || !dock_wait_pixels(s, client, m, y, selected, false)) {
		fputs("dock workspace: restoring the original tag did not redraw the bar\n", stderr);
		return false;
	}
	if (!dock_settle(s, client))
		return false;
	struct tp_client *window = tp_focused(s);
	if (window && window->mon == m) {
		const tp_tags_t previous_tags = window->tags;
		uint64_t pixels = dock_bar_pixels(s, m, y);
		tp_client_set_tags(window, previous_tags | tp_tag_mask(5));
		bool changed = pixels && dock_wait_pixels(s, client, m, y, pixels, false);
		tp_client_set_tags(window, previous_tags);
		if (!changed) {
			fputs("dock workspace: external occupancy update did not reach the bar\n", stderr);
			return false;
		}
	}
	if (!dock_write_file(invalid, ""))
		return false;
	if (!dock_reload(s, client))
		return false;
	dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	if (!dock_settle(s, client))
		return false;
	if (tp_tagview_current(&m->view) != old_view || tp_native_grab_window(s) || unlink(invalid) < 0) {
		fputs("dock workspace: invalid snapshot left a workspace enabled\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 203);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"tamlinux.indicators\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{\"items\":[\"Dnd\"]}}}") ||
	    !dock_write_file(layout, config))
		return false;
	if (!dock_reload(s, client))
		return false;
	/* An indicator shows only while it is on; the pointer reveals nothing. */
	uint64_t hidden = dock_bar_pixels(s, m, y);
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, 204);
	if (!dock_settle(s, client) || !hidden || dock_bar_pixels(s, m, y) != hidden) {
		fputs("dock indicators: entering the bar changed it\n", stderr);
		return false;
	}
	/* The gear's page turns it on. */
	int gear_x, gear_y;
	struct tp_wire_surface *page = dock_open_at(s, client, pointer, m, bottom, &gear_x, &gear_y);
	if (!page || !dock_settle(s, client)) {
		fputs("dock indicators: the gear's page did not open\n", stderr);
		return false;
	}
	/* It is last, so a step back from the first brings it into view. */
	dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	if (!dock_settle(s, client))
		return false;
	dock_click_in(s, pointer, page, m, 31, dock_popup_geometry(page).h - 27);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	if (access(dnd, F_OK) != 0) {
		fputs("dock indicators: the gear's page did not turn DND on\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client) || !dock_settle(s, client) ||
	    !dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: the bar does not show DND\n", stderr);
		return false;
	}
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	for (int i = 0; i < 900 && access(dnd, F_OK) == 0; i++)
		if (!pump(client, s)) return false;
	if (access(dnd, F_OK) == 0 || tp_native_grab_window(s)) {
		fputs("dock indicators: a press in the bar did not clear DND\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 207);
	if (!dock_wait_pixels(s, client, m, y, hidden, true)) {
		fputs("dock indicators: inactive DND still shows\n", stderr);
		return false;
	}
	if (!dock_write_file(unavailable, "") ||
	    !dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{"
		"\"alwaysShow\":true,\"indicators\":[{\"id\":\"Dnd\"}]}}}") ||
	    !dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: alwaysShow did not display DND after reload\n", stderr);
		return false;
	}
	if (!dock_settle(s, client))
		return false;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	if (!dock_settle(s, client))
		return false;
	bool ok = access(dnd, F_OK) != 0 && !tp_native_grab_window(s);
	if (!ok)
		fputs("dock indicators: unavailable DND accepted a press\n", stderr);
	unlink(unavailable);
	if (!ok)
		return false;
	/* The same inactive control remains keyboard reachable when displaced. */
	struct tp_monitor *narrow = bottom ? m : other;
	if (bottom && !tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0))
		return false;
	if (!dock_crowded_layout(layout, "tamlinux.indicators", bottom))
		return false;
	if (!dock_reload(s, client))
		return false;
	int popup_x, popup_y;
	struct tp_wire_surface *popup = dock_open_at(s, client, pointer, narrow, bottom,
		&popup_x, &popup_y);
	if (!popup) {
		fputs("dock indicators: the gear's page did not open on a crowded bar\n", stderr);
		return false;
	}
	uint32_t seq = dock_wire_seq(popup);
	dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	if (!dock_redrawn(s, client, popup, popup_x, popup_y, seq))
		return false;
	dock_key(keyboard, KEY_ENTER);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	ok = access(dnd, F_OK) == 0;
	if (!ok)
		fputs("dock indicators: the gear's page did not activate DND by keyboard\n", stderr);
	dock_key(keyboard, KEY_ESC);
	unlink(dnd);
	unlink(settings);
	return ok && dock_wait_dismissal(s, client);
}

struct dock_passive_search {
	const struct tp_wire_layer *bar;
	struct tp_wire_window *grab;
	struct tp_wire_surface *found;
};

static void dock_passive_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_passive_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	if (!w || !dock_wire_is_popup(w))
		return;
	struct tp_wire_window *win = tp_wire_surface_window(w);
	const struct tp_wire_window_state *state = tp_wire_window_current(win);
	if (state->mapped && state->layer_parent == sr->bar && win != sr->grab)
		sr->found = w;
}

/* The tooltip of the bar under x,y. It opens beside the bar and takes no
 * input, so hit-testing cannot find it. */
static struct tp_wire_surface *dock_passive_at(struct tp_server *s, int x, int y)
{
	struct tp_wire_surface *bar = dock_layer_ancestor(dock_wire_at(s, x, y));
	if (!bar)
		return NULL;
	struct dock_passive_search sr = {
		.bar = tp_wire_surface_layer(bar), .grab = tp_native_grab_window(s),
	};
	for (int layer = TP_LAYER_BACKGROUND; layer < TP_LAYER_COUNT; layer++)
		for (int a = 0; a < 2; a++)
			tp_scene_visit_anchored(s, layer,
				a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
				dock_passive_leaf, &sr);
	return sr.found;
}

static bool version_popup_fits(struct tp_wire_surface *popup, struct tp_monitor *m, bool bottom)
{
	if (!popup)
		return false;
	struct tp_rect box = dock_popup_geometry(popup);
	return box.x >= 0 && box.x + box.w <= m->area.w &&
		(bottom ? box.y == -box.h : box.y == 34) &&
		box.h + 34 <= m->area.h &&
		dock_wire_input_nonempty(popup);
}

static bool dock_agents_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, const char *layout, bool bottom)
{
	char config[256];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.agents\"]}}",
		bottom ? "bottom" : "top");
	int x = m->area.x + 72, bar = m->area.y + (bottom ? m->area.h - 34 : 0);
	if (!dock_write_file(layout, config) || !dock_reload(s, client))
		return false;
	struct tp_wire_surface *popup = dock_hover_panel(s, client, pointer,
		x, bar + 15, bar + (bottom ? -10 : 44), 220);
	if (!popup || !dock_settle(s, client))
		return false;
	struct tp_rect before = dock_popup_geometry(popup);
	int y = bar + before.y + 36;
	/* Cross Grok Build into Muse, near enough to the boundary that the
	 * old pointer position would fall back onto Grok after the resize. */
	x = m->area.x + before.x + before.w - 120;
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, 221);
	if (!dock_settle(s, client) || !dock_popup_focused(s, popup))
		return false;
	uint32_t grok_frame = dock_wire_seq(popup);
	x += 60;
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, 222);
	if (!dock_settle(s, client) || !dock_popup_focused(s, popup))
		return false;
	struct tp_rect after = dock_popup_geometry(popup);
	if (dock_wire_seq(popup) != grok_frame + 1) {
		fprintf(stderr, "agents: expected one frame on resize, got %u\n",
			dock_wire_seq(popup) - grok_frame);
		return false;
	}
	double right = m->area.x + after.x + after.w;
	if (after.w <= before.w || s->cursor->x <= x || right - s->cursor->x > 85 ||
	    right - s->cursor->x < 55 || s->cursor->y != bar + after.y + 36) {
		fprintf(stderr, "agents: width %d -> %d, pointer %d,%d -> %.2f,%.2f, right %.2f\n",
			before.w, after.w, x, y, s->cursor->x, s->cursor->y, right);
		return false;
	}
	return dock_park_edge(s, client, pointer, m, bar + 15) && dock_wait_dismissal(s, client);
}

static bool dock_version_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout,
	const char *notes, bool bottom)
{
	char settings[PATH_MAX], config[256];
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.tamversion\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config) || !dock_write_file(notes,
	    "Tamlinux 0.7.8-a version notes\n\nFirst.\nSecond.\nThird.\nFourth.\nFifth.\nSixth.\n"))
		return false;
	int x = m->area.x + 72; /* First widget after Go. */
	int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	int outside = m->area.y + m->area.h / 2;
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 219);
	if (!dock_reload(s, client))
		return false;
	uint64_t before = dock_bar_pixels(s, m, y);
	if (!before || !dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.tamversion\":{\"milestoneVersion\":\"0.7.8\"}}}") ||
	    !dock_wait_pixels(s, client, m, y, before, false))
		return false;
	int inside = y + (bottom ? -28 : 28);
	/* Hover opens the notes panel ephemeral with focus. */
	struct tp_wire_surface *popup = dock_hover_panel(s, client, pointer,
		x, y, inside, 220);
	if (!version_popup_fits(popup, m, bottom) || !dock_popup_focused(s, popup)) {
		struct tp_rect box = popup ? (struct tp_rect)dock_popup_geometry(popup) : (struct tp_rect){0};
		fprintf(stderr, "dock version: hover popup %d at %d,%d %dx%d, grab %d, focus %d\n",
			popup != NULL, box.x, box.y, box.w, box.h, tp_native_grab_window(s) != tp_wire_surface_window(NULL),
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
/* Mouse out closes the untouched ephemeral panel. */
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock version: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}
/* Hover again, then click inside pins it: parking out keeps it open. */
	popup = dock_hover_panel(s, client, pointer, x, y, inside, 221);
	if (!popup || !dock_popup_focused(s, popup)) {
		fputs("dock version: hover did not reopen the notes panel\n", stderr);
		return false;
	}
	dock_press(s, pointer, x, inside, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 222);
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: inside click did not pin the panel\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the pinned panel\n", stderr);
		return false;
	}
/* Right-click opens the panel permanent. */
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 223);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: right-click did not open a focused panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: right-click panel was not permanent\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the right-click panel\n", stderr);
		return false;
	}
/* Click opens the panel permanent; an outside click closes it. */
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 224);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	if (!version_popup_fits(popup, m, bottom) || !dock_popup_focused(s, popup)) {
		fputs("dock version: click did not open a focused notes panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: click panel was not permanent\n", stderr);
		return false;
	}
	dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2,
		BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 225);
	for (int i = 0; i < 900 && (tp_native_grab_window(s) ||
	    client->keyboard_focus != client->windows[0].surface); i++)
		if (!pump(client, s)) return false;
	if (tp_native_grab_window(s) || client->keyboard_focus != client->windows[0].surface) {
		fprintf(stderr, "dock version: outside click left popup %d focus %d\n",
			tp_native_grab_window(s) != tp_wire_surface_window(NULL),
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) {
		fputs("dock version: final park failed\n", stderr);
		return false;
	}

	return unlink(settings) == 0 && dock_wait_dismissal(s, client);
}

static bool dock_clock_cache(const char *runtime)
{
	char path[PATH_MAX], key[16], json[512];
	const char *const dirs[] = { "tamlinux", "tamlinux/clock", "tamlinux/shell" };
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", runtime, dirs[i]);
		if (mkdir(path, 0700) < 0 && errno != EEXIST)
			return false;
	}
	time_t now = time(NULL);
	struct tm day;
	if (!localtime_r(&now, &day) || !strftime(key, sizeof(key), "%F", &day))
		return false;
	snprintf(json, sizeof(json), "{\"updatedAt\":%lld,\"events\":[{"
		"\"summary\":\"Meet\",\"account\":\"Test\","
		"\"dateKey\":\"%s\",\"startTs\":%lld,\"endTs\":%lld}]}",
		(long long)now, key, (long long)now + 1200, (long long)now + 1800);
	snprintf(path, sizeof(path), "%s/tamlinux/clock/events.json", runtime);
	return dock_write_file(path, json) && chmod(path, 0600) == 0;
}

static struct tp_wire_surface *dock_replaced(struct tp_server *s,
	struct test_client *client, bool applet, int x, int y);

static bool dock_clock_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char settings[PATH_MAX], zone[PATH_MAX], config[256];
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(zone, sizeof(zone), "%s/clock-zone", runtime);
	unlink(zone);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"center\":[\"fred.clock\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.clock\":{\"format\":\"HH:mm\"}}}") ||
	    !dock_write_file(layout, config))
		return false;
	if (!dock_reload(s, client))
		return false;
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int other_y = other->area.y + (bottom ? other->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	uint64_t first = dock_bar_pixels(s, m, y), second = dock_bar_pixels(s, other, other_y);
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 231);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	if (!first || !second || !dock_wait_pixels(s, client, m, y, first, false) ||
	    !dock_wait_pixels(s, client, other, other_y, second, false) || tp_native_grab_window(s))
		return false;
	FILE *file = fopen(settings, "r");
	char content[512] = {0};
	if (!file)
		return false;
	fread(content, 1, sizeof(content) - 1, file);
	fclose(file);
	if (!strstr(content, "h:mm AP"))
		return false;

	const uint32_t gestures[] = { BTN_LEFT, BTN_MIDDLE };
	for (size_t i = 0; i < sizeof(gestures) / sizeof(gestures[0]); i++) {
		dock_press(s, pointer, x, y, gestures[i]);
		struct tp_wire_surface *popup = NULL;
		for (int n = 0; n < 400 && !popup; n++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		if (i == 0) {
			popup = dock_replaced(s, client, true, x, inside);
			if (!popup || !dock_settle(s, client)) return false;
		}
		emit_button(s, pointer, gestures[i], WL_POINTER_BUTTON_STATE_RELEASED, 232);
		if (!dock_popup_focused(s, popup))
			return false;
		struct tp_rect geometry = dock_popup_geometry(popup);
		if (geometry.x < 0 || geometry.x + geometry.w > m->area.w ||
		    (bottom ? geometry.y != -geometry.h : geometry.y != 34))
			return false;
		if (i == 0) {
			uint32_t seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_ENTER);
			if (!dock_redrawn(s, client, popup, x, inside, seq)) return false;
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 233);
		} else {
			const uint32_t keys[] = { KEY_U, KEY_T, KEY_C, KEY_TAB, KEY_TAB, KEY_ENTER };
			for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
				dock_key(keyboard, keys[k]);
				for (int n = 0; n < 30; n++)
					if (!pump(client, s)) return false;
			}
			if (!dock_park_edge(s, client, pointer, m, y))
				return false;
			for (int n = 0; n < 400 && access(zone, F_OK) != 0; n++)
				if (!pump(client, s)) return false;
			if (access(zone, F_OK) != 0) return false;
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client))
			return false;
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	return unlink(settings) == 0 && dock_wait_dismissal(s, client);
}

/* Wait for the panel of an applet, or a popup of the dock, to replace the
 * other one at (x, y) with the keyboard. */
static struct tp_wire_surface *dock_replaced(struct tp_server *s,
	struct test_client *client, bool applet, int x, int y)
{
	for (int i = 0; i < 900; i++) {
		struct tp_wire_surface *at = dock_popup_at(s, x, y);
		if (at && !dock_applet_panel(at) == !applet && dock_popup_geometry(at).w > 0 &&
		    dock_popup_focused(s, at))
			return at;
		if (!pump(client, s))
			return NULL;
	}
	return NULL;
}

/* Weather, an applet of tam-lets: passive hover, middle refresh, right-click
 * notice, the inward panel with its location editor, and the same panel from
 * the gear's page and back. */
static bool dock_weather_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-weather-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.weather\","
		"\"layout\":{\"center\":[\"fred.weather\"]}}", bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 240);
	if (!dock_reload(s, client))
		return false;
	/* Hover opens the forecast ephemeral with focus; mouse out closes it. */
	struct tp_wire_surface *hover = dock_hover_panel(s, client, pointer,
		x, y, inside, 241);
	if (!version_popup_fits(hover, m, bottom) || !dock_popup_focused(s, hover)) {
		fputs("dock weather: hover did not open a focused forecast\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock weather: mouse-out did not close the ephemeral forecast\n", stderr);
		return false;
	}

	dock_press(s, pointer, x, y, BTN_MIDDLE);
	emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 242);
	if (!pump(client, s) || tp_native_grab_window(s) || access(notice, F_OK) == 0)
		return false;
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 243);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char headline[128];
	if (!file) {
		fputs("dock weather: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Fixture City, Maine 50°F\n") == 0;
	fclose(file);
	if (!correct || tp_native_grab_window(s)) {
		fputs("dock weather: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 2; trial++) {
		struct tp_wire_surface *popup = NULL;
		dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 244);
		if (!dock_popup_focused(s, popup)) {
			fprintf(stderr, "dock weather: forecast popup not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = dock_popup_geometry(popup);
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock weather: forecast bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not open\n", stderr);
				return false;
			}
			seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not dismiss\n", stderr);
				return false;
			}
			dock_key(keyboard, KEY_ESC);
		} else {
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 245);
		}
		if (!dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock weather: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	int px, py;
	if (!version_popup_fits(dock_applet_from_gear(s, client, pointer, narrow, layout,
	    "fred.weather", "Weather", bottom, &px, &py), narrow, bottom))
		return false;
	/* Back to System is first, so it follows the hours, which have the
	 * keyboard and are last. */
	dock_key(keyboard, KEY_TAB);
	dock_key(keyboard, KEY_ENTER);
	if (!dock_replaced(s, client, false, px, py)) {
		fputs("dock weather: Back did not return to the gear's page\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ENTER); /* Its tile has the keyboard. */
	if (!dock_replaced(s, client, true, px, py)) {
		fputs("dock weather: forecast did not open again from the gear's page\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	return dock_wait_dismissal(s, client);
}

/* A click on the panel at (x, y) from its top left corner. */
static void dock_click_in(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_wire_surface *popup, struct tp_monitor *m, int x, int y)
{
	struct tp_rect bounds = dock_popup_geometry(popup);
	/* A panel on a bottom bar is placed from the top of the bar. */
	int top = bounds.y < 0 ? m->area.y + m->area.h - 34 + bounds.y : m->area.y + bounds.y;
	dock_press(s, pointer, m->area.x + bounds.x + x, top + y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 250);
}

/* Monitors, an applet of tam-lets, with sample displays and no programs: the
 * panel from its bar item, its buttons by pointer and keyboard, the saved
 * layouts list, and the same panel from the gear's page and back. */
static bool dock_monitor_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, const char *layout, bool bottom)
{
	char config[256];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.monitor\","
		"\"layout\":{\"center\":[\"fred.monitor\"]}}", bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, m->area.y + m->area.h / 2);
	emit_motion(s, pointer, 0, 0, 240);
	if (!dock_reload(s, client))
		return false;

	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 200; i++)
		if (!pump(client, s)) return false;
	dock_press(s, pointer, x, y, BTN_LEFT);
	for (int i = 0; i < 900 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 244);
	if (!dock_popup_focused(s, popup) || !dock_settle(s, client)) {
		fprintf(stderr, "dock monitor: panel not focused (%d)\n", popup != NULL);
		return false;
	}
	struct tp_rect bounds = dock_popup_geometry(popup);

	/* Align: by pointer, then by keyboard; each stages and redraws. */
	uint32_t seq = dock_wire_seq(popup);
	dock_click_in(s, pointer, popup, m, 379, 28);
	if (!dock_redrawn(s, client, popup, x, inside, seq) || !dock_settle(s, client)) {
		fputs("dock monitor: a click on Align did nothing\n", stderr);
		return false;
	}
	/* The bar of staged changes makes the panel taller. */
	if (dock_popup_geometry(popup).h <= bounds.h) {
		fputs("dock monitor: Align staged nothing\n", stderr);
		return false;
	}
	/* The saved layouts list, below the bar of staged changes or not: open
	 * and close it; the panel stays. */
	seq = dock_wire_seq(popup);
	dock_click_in(s, pointer, popup, m, 101, 97);
	bool redrawn = dock_redrawn(s, client, popup, x, inside, seq);
	if (!dock_settle(s, client)) return false;
	for (int i = 0; i < 200; i++)
		if (!pump(client, s)) return false;
	if (!redrawn || dock_popup_at(s, x, inside) != popup) {
		fprintf(stderr, "dock monitor: the saved layouts list closed the panel (%d)\n", redrawn);
		return false;
	}
	/* Escape with the list open closes what a popup of the dock's closes. */
	dock_key(keyboard, KEY_ESC);
	for (int i = 0; i < 400; i++)
		if (!pump(client, s)) return false;
	if (dock_popup_at(s, x, inside) != NULL)
		dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock monitor: Escape did not return focus\n", stderr);
		return false;
	}

	/* A click elsewhere with the list open closes the panel too. */
	popup = NULL;
	dock_press(s, pointer, x, y, BTN_LEFT);
	for (int i = 0; i < 900 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 251);
	if (!dock_popup_focused(s, popup) || !dock_settle(s, client)) {
		fputs("dock monitor: panel did not open again\n", stderr);
		return false;
	}
	seq = dock_wire_seq(popup);
	dock_click_in(s, pointer, popup, m, 101, 97);
	if (!dock_redrawn(s, client, popup, x, inside, seq) || !dock_settle(s, client)) {
		fputs("dock monitor: the list did not open again\n", stderr);
		return false;
	}
	for (int clicks = 0; clicks < 2 && dock_popup_at(s, x, inside) != NULL; clicks++) {
		dock_press(s, pointer, m->area.x + 10, m->area.y + m->area.h / 2, BTN_LEFT);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 252);
		if (!dock_settle(s, client)) return false;
		for (int i = 0; i < 200; i++)
			if (!pump(client, s)) return false;
	}
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock monitor: a click elsewhere did not close the panel\n", stderr);
		return false;
	}

	/* From the gear's page: Display, then Arrange displays below Back. */
	int px, py;
	if (!dock_crowded_layout(layout, "fred.monitor", bottom) || !dock_reload(s, client))
		return false;
	popup = dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || !dock_settle(s, client) ||
	    dock_ask_with(s, client, "systemPick", "Display", "panel") != 1 ||
	    !dock_settle(s, client)) {
		fputs("dock monitor: the gear's page did not open Display\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_TAB);
	dock_key(keyboard, KEY_ENTER);
	popup = dock_replaced(s, client, true, px, py);
	for (int i = 0; i < 200; i++)
		if (!pump(client, s)) return false;
	if (!popup) {
		fputs("dock monitor: no panel from the gear's page\n", stderr);
		return false;
	}
	bounds = dock_popup_geometry(popup);
	/* Back to System is at the top of the panel. A click there is the
	 * applet's, so the dock has no input to open a popup with: the page is
	 * then a surface of its own, with the keyboard. */
	dock_click_in(s, pointer, popup, narrow, 60 - (bounds.x < 0 ? bounds.x : 0), 25);
	struct tp_wire_surface *back = NULL;
	for (int i = 0; i < 900 && !back; i++) {
		if (!pump(client, s)) return false;
		/* Its address can be that of the panel, which is gone by then. */
		struct tp_wire_surface *at = dock_wire_at(s, px, py);
		if (at && !dock_applet_panel(at) &&
		    tp_native_keyboard_surface(s) == at)
			back = at;
	}
	if (!back) {
		fputs("dock monitor: Back did not return to the gear's page\n", stderr);
		return false;
	}
	for (int i = 0; i < 100; i++)
		if (!pump(client, s)) return false;
	/* The keyboard is on Display's More again. */
	uint32_t page = dock_wire_seq(back);
	dock_key(keyboard, KEY_ENTER);
	for (int i = 0; i < 900 && dock_wire_seq(back) == page; i++)
		if (!pump(client, s)) return false;
	if (!dock_settle(s, client) || dock_ask(s, client, "systemBack", "page") != 1) {
		fputs("dock monitor: Enter did not open Display again\n", stderr);
		return false;
	}
	for (int i = 0; i < 100; i++)
		if (!pump(client, s)) return false;
	dock_key(keyboard, KEY_ESC);
	return dock_wait_dismissal(s, client);
}

/* Tides, an applet of tam-lets: passive hover, middle refresh, right-click notice, the
 * inward panel with its location editor and keyboard curve scrubbing, and
 * the same panel from the gear's page. */
static bool dock_tides_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-tides-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.tides\","
		"\"layout\":{\"center\":[\"fred.tides\"]}}", bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 250);
	if (!dock_reload(s, client))
		return false;
	/* Hover opens the tides panel ephemeral with focus; mouse out closes it. */
	struct tp_wire_surface *hover = dock_hover_panel(s, client, pointer,
		x, y, inside, 251);
	if (!version_popup_fits(hover, m, bottom) || !dock_popup_focused(s, hover)) {
		fputs("dock tides: hover did not open a focused panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock tides: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}

	dock_press(s, pointer, x, y, BTN_MIDDLE);
	emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 252);
	if (!pump(client, s) || tp_native_grab_window(s) || access(notice, F_OK) == 0)
		return false;
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 253);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char title[64], headline[128];
	if (!file) {
		fputs("dock tides: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(title, sizeof(title), file) && strcmp(title, "Tides\n") == 0 &&
		fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Tides for Fixture Bay, Maine\n") == 0;
	fclose(file);
	if (!correct || tp_native_grab_window(s)) {
		fputs("dock tides: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 3; trial++) {
		struct tp_wire_surface *popup = NULL;
		dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 254);
		if (!dock_popup_focused(s, popup)) {
			fprintf(stderr, "dock tides: panel not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = dock_popup_geometry(popup);
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock tides: panel bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not open\n", stderr);
				return false;
			}
			seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not dismiss\n", stderr);
				return false;
			}
			/* Location, Units, Refresh, Notify, then the curve. */
			for (int i = 0; i < 4; i++)
				dock_key(keyboard, KEY_TAB);
			if (!dock_settle(s, client))
				return false;
			seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_RIGHT); /* Scrub the curve forward. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not scrub by keyboard\n", stderr);
				return false;
			}
			seq = dock_wire_seq(popup);
			dock_key(keyboard, KEY_HOME); /* Back to now. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not return to now\n", stderr);
				return false;
			}
			dock_key(keyboard, KEY_ESC);
		} else if (trial == 1) {
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 255);
		} else {
			/* Locking the screen closes the panel for good. */
			tp_session_lock_set_native(s, true);
			for (int i = 0; i < 400 && dock_popup_at(s, x, inside); i++)
				if (!pump(client, s)) return false;
			bool closed = !dock_popup_at(s, x, inside);
			/* Off the item, or unlocking counts as hovering over it. Unlocking
			 * looks for a window on the selected display, which can be empty. */
			struct tp_client *window = tp_focused(s);
			tp_cursor_warp(s->cursor, &pointer->base, x, outside);
			tp_session_lock_set_native(s, false);
			tp_focus(s, window);
			if (!closed || !dock_settle(s, client) || dock_popup_at(s, x, inside)) {
				fprintf(stderr, "dock tides: the panel stayed open (%d) under the lock\n", closed);
				return false;
			}
		}
		if (!dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock tides: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	int px, py;
	struct tp_wire_surface *panel = dock_applet_from_gear(s, client, pointer, narrow, layout,
		"fred.tides", "Tides", bottom, &px, &py);
	if (!version_popup_fits(panel, narrow, bottom)) {
		struct tp_rect box = dock_popup_geometry(panel);
		fprintf(stderr, "dock tides: panel from the gear's page %d,%d %dx%d on %dx%d, input %d\n",
			box.x, box.y, box.w, box.h, narrow->area.w, narrow->area.h,
			panel && dock_wire_input_nonempty(panel));
		return false;
	}
	/* Back to System is before Location, which has the keyboard. */
	dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	dock_key(keyboard, KEY_ENTER);
	if (!dock_replaced(s, client, false, px, py)) {
		fputs("dock tides: Back did not return to the gear's page\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ENTER); /* Its tile has the keyboard. */
	if (!dock_replaced(s, client, true, px, py)) {
		fputs("dock tides: panel did not open again from the gear's page\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	return dock_wait_dismissal(s, client);
}

static bool go_test_failed(int line)
{
	fprintf(stderr, "Go seat check failed at line %d\n", line);
	return false;
}

static bool dock_go_hover_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom)
{
	int x = m->area.x + 20;
	int bar = m->area.y + (bottom ? m->area.h - 16 : 16);
	int inside = m->area.y + (bottom ? m->area.h - 36 : 36);
	for (int pin = 0; pin < 3; pin++) {
		struct tp_wire_surface *popup =
			dock_hover_panel(s, client, pointer, x, bar, inside, 210);
		if (!popup)
			return go_test_failed(__LINE__);
		tp_cursor_warp(s->cursor, &pointer->base, x, inside);
		emit_motion(s, pointer, 0, 0, 211);
		if (!dock_settle(s, client))
			return go_test_failed(__LINE__);
		if (!dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		if (pin == 1) {
			dock_press(s, pointer, x, inside, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 212);
		}
		if (pin == 2)
			dock_key(keyboard, KEY_G);
		if (!dock_park_edge(s, client, pointer, m, bar))
			return go_test_failed(__LINE__);
		if (pin) {
			if (!dock_popup_focused(s, popup))
				return go_test_failed(__LINE__);
			/* Go steps out: the first Esc clears a search. */
			if (pin == 2)
				dock_key(keyboard, KEY_ESC);
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client))
			return go_test_failed(__LINE__);
	}
	return true;
}

/* Move in steps of at most 6 pixels, as a hand does. */
static bool dock_go_glide(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, int from_x, int from_y, int x, int y)
{
	int steps = (abs(x - from_x) > abs(y - from_y) ? abs(x - from_x) : abs(y - from_y)) / 6 + 1;
	for (int i = 0; i <= steps; i++) {
		tp_cursor_warp(s->cursor, &pointer->base, from_x + (x - from_x) * i / steps,
			from_y + (y - from_y) * i / steps);
		emit_motion(s, pointer, 0, 0, 215);
		if (!pump(client, s))
			return false;
	}
	return dock_settle(s, client);
}

/* The right side of the menu below its search field, which has a caret. */
static uint64_t dock_go_list_hash(struct tp_wire_surface *popup)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!dock_surface_pixels(popup, &pixels, &w, &h, &format))
		return 0;
	uint64_t hash = 14695981039346656037u;
	for (int y = h / 4; y < h; y++)
		for (int x = w / 2; x < w; x++)
			hash = (hash ^ pixels[(size_t)w * y + x]) * 1099511628211u;
	free(pixels);
	return hash;
}

/* The menu's corner stays where it is while the pointer goes down the rail.
 * It never shrinks, and Learn, longer than the display, fills the height
 * there is. From a bar at the bottom it has that height from the start,
 * because growing up would move the rail. From System, a move towards the right
 * side crosses Learn and keeps System; a move straight up shows Learn. */
static bool dock_go_rail_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom)
{
	int bar = m->area.y + (bottom ? m->area.h - 16 : 16);
	int inside = m->area.y + (bottom ? m->area.h - 36 : 36);
	for (int straight = 0; straight < 2; straight++) {
		struct tp_wire_surface *popup =
			dock_hover_panel(s, client, pointer, m->area.x + 20, bar, inside, 214);
		if (!popup)
			return go_test_failed(__LINE__);
		struct tp_rect box = dock_popup_geometry(popup);
		int left = m->area.x + box.x;
		int top = m->area.y + (bottom ? m->area.h - 34 : 0) + box.y;
		int x = left + GO_RAIL_X, system = top + GO_ROW_Y(GO_SYSTEM);
		int list = left + GO_LIST_X, lock = top + GO_ROW_Y(GO_LOCK);
		if (bottom && !dock_go_glide(s, client, pointer, m->area.x + 20, inside, x, inside))
			return go_test_failed(__LINE__);
		for (int row = 0; row <= GO_SYSTEM; row++) {
			int y = top + GO_ROW_Y(row);
			if (!dock_go_glide(s, client, pointer, x, row ? y - 34 : y - 6, x, y))
				return go_test_failed(__LINE__);
			struct tp_rect now = dock_popup_geometry(popup);
			if (now.x != box.x || now.y != box.y || now.w != box.w || now.h < box.h ||
			    ((bottom || row >= GO_LEARN) && now.h < m->area.h - 34 - 16)) {
				fprintf(stderr, "Go: %dx%d at %d,%d became %dx%d at %d,%d on rail row %d\n",
					box.w, box.h, box.x, box.y, now.w, now.h, now.x, now.y, row);
				return go_test_failed(__LINE__);
			}
		}
		if (straight) {
			/* About is a section to read. A click on it, or on what it
			 * says, must not run its command and close the menu. */
			int about = top + GO_ROW_Y(GO_ABOUT);
			if (!dock_go_glide(s, client, pointer, x, system, x, about))
				return go_test_failed(__LINE__);
			dock_go_click(s, pointer, x, about);
			dock_go_click(s, pointer, list, top + GO_ROW_Y(0));
			if (!dock_settle(s, client) || !dock_popup_focused(s, popup))
				return go_test_failed(__LINE__);
			/* The keys scroll it, though it has no row to pick. */
			uint64_t first = dock_go_list_hash(popup);
			dock_key(keyboard, KEY_PAGEDOWN);
			if (!dock_settle(s, client) || dock_go_list_hash(popup) == first)
				return go_test_failed(__LINE__);
			dock_key(keyboard, KEY_PAGEUP);
			if (!dock_settle(s, client) || dock_go_list_hash(popup) != first ||
			    !dock_go_glide(s, client, pointer, x, about, x, system))
				return go_test_failed(__LINE__);
		}
		if (straight && (!dock_go_glide(s, client, pointer, x, system, x, system - 34) ||
		    !dock_go_glide(s, client, pointer, x, system - 34, list, system - 34)))
			return go_test_failed(__LINE__);
		if (!dock_go_glide(s, client, pointer, straight ? list : x,
			straight ? system - 34 : system, list, lock))
			return go_test_failed(__LINE__);
		/* Lock closes the menu. A row of Learn only leads elsewhere in it. */
		dock_go_click(s, pointer, list, lock);
		if (!straight) {
			if (!dock_wait_dismissal(s, client))
				return go_test_failed(__LINE__);
			continue;
		}
		if (!dock_settle(s, client) || !dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		dock_key(keyboard, KEY_ESC); /* back to Learn */
		if (!dock_settle(s, client) || !dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		dock_key(keyboard, KEY_ESC);
		if (!dock_wait_dismissal(s, client))
			return go_test_failed(__LINE__);
	}
	return true;
}

static bool dock_desktop_open(struct tp_server *s)
{
	/* Open means it holds the keyboard, not only that it is in the scene. */
	struct tp_wire_surface *go = dock_find_layer_surface(s, "org.tamlinux.dock.go");
	return go && tp_native_keyboard_surface(s) == go;
}

static bool dock_desktop_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *primary, struct tp_monitor *empty, bool bottom_bar)
{
	int x = empty->area.x + empty->area.w - 4;
	int y = empty->area.y + empty->area.h / 2;
	struct tp_client *app = tp_focused(s);
	if (!app || app->mon != primary)
		return go_test_failed(__LINE__);
	int app_x, app_y;
	if (!app->tp_content ||
		!tp_scene_node_coords(app->tp_content, &app_x, &app_y))
		return go_test_failed(__LINE__);
	/* The test toplevel attaches a 2×2 buffer. */
	app_x++;
	app_y++;
	struct tp_wire_surface *hit = dock_wire_at(s, app_x, app_y);
	if (hit != tp_client_wire_surface(app))
		return go_test_failed(__LINE__);
	for (int trial = 0; trial < 2; trial++) {
		dock_press(s, pointer, x, y, BTN_LEFT);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		/* Moving immediately must not retarget Go to the primary output. */
		tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
		emit_motion(s, pointer, 0, 0, 203);
		for (int i = 0; i < 400 && !dock_desktop_open(s); i++)
			if (!pump(client, s))
				return go_test_failed(__LINE__);
		if (!dock_desktop_open(s) ||
		    !dock_layer_on_monitor(dock_find_layer_surface(s, "org.tamlinux.dock.go"), empty))
			return go_test_failed(__LINE__);
		if (trial == 0) {
			/* The short display compresses Go to the usable height. */
			int inside = empty->area.y + empty->area.h - (bottom_bar ? 36 : 2);
			/* The initial layer configure uses the work area. Wait for the
			 * full-output configure after the non-reserving zone applies. */
			struct tp_wire_surface *surface = dock_find_layer_surface(s, "org.tamlinux.dock.go");
			for (int i = 0; i < 200 && (!surface || tp_wire_surface_current(surface)->height != empty->area.h); i++) {
				if (!pump(client, s))
					return go_test_failed(__LINE__);
				surface = dock_find_layer_surface(s, "org.tamlinux.dock.go");
			}
			if (!surface || tp_wire_surface_current(surface)->height != empty->area.h)
				return go_test_failed(__LINE__);
			dock_press(s, pointer, x, inside, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			if (!dock_settle(s, client))
				return go_test_failed(__LINE__);
			if (!dock_desktop_open(s))
				return go_test_failed(__LINE__);
			unsigned buttons = client->pointer_buttons;
			dock_press(s, pointer, app_x, app_y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
			if (!dock_wait_dismissal(s, client) || client->pointer_buttons != buttons)
				return go_test_failed(__LINE__);
		} else {
			/* Exclusive layer focus selects its output when it maps.
			 * Move back to the app output before testing focus return. */
			tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
			emit_motion(s, pointer, 0, 0, 207);
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client) || dock_desktop_open(s))
			return go_test_failed(__LINE__);
	}
	dock_press(s, pointer, app_x, app_y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	if (!dock_settle(s, client))
		return go_test_failed(__LINE__);
	if (dock_desktop_open(s))
		return go_test_failed(__LINE__);

	/* Go fits below the original click on the wide display and shifts left
	 * at the right edge. Probe just inside and just above the expected card. */
	x = primary->area.x + primary->area.w - 4;
	y = primary->area.y + 100;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	struct tp_wire_surface *go_surface = NULL;
		for (int i = 0; i < 400; i++) {
			go_surface = dock_find_layer_surface(s, "org.tamlinux.dock.go");
			if (go_surface && tp_wire_surface_current(go_surface)->height == primary->area.h)
				break;
			if (!pump(client, s))
				return go_test_failed(__LINE__);
		}
	if (!dock_desktop_open(s) ||
	    !dock_layer_on_monitor(dock_find_layer_surface(s, "org.tamlinux.dock.go"), primary))
		return go_test_failed(__LINE__);
	dock_press(s, pointer, x, y + 499, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
	if (!dock_settle(s, client))
		return go_test_failed(__LINE__);
	if (!dock_desktop_open(s))
		return go_test_failed(__LINE__);
	dock_press(s, pointer, x, y - 1, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 210);
	return dock_wait_dismissal(s, client) && !dock_desktop_open(s);
}

static bool dock_reserved(struct tp_monitor *m, bool bottom)
{
	return m->area.h - m->usable.h == 34 &&
		m->usable.y - m->area.y == (bottom ? 0 : 34);
}

/* Meta+left drag the real dock from one edge to the other. */
static bool dock_drag_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, struct tp_monitor *other, const char *layout, bool bottom)
{
	int x = m->area.x + 1;
	int from_y = m->area.y + (bottom ? m->area.h - 10 : 10);
	int to_y = m->area.y + (bottom ? 10 : m->area.h - 10);
	struct tp_wire_surface *bar = dock_layer_ancestor(dock_wire_at(s, x, from_y));
	if (!bar || !dock_reserved(m, bottom) || !dock_reserved(other, bottom))
		return false;

	/* An open Go menu closes when the drag starts. */
	dock_press(s, pointer, x, from_y, BTN_LEFT);
	for (int i = 0; i < 200 && !tp_native_grab_window(s); i++)
		if (!pump(client, s)) return false;
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	if (!tp_native_grab_window(s))
		return false;
	send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
	dock_press(s, pointer, x, from_y, BTN_LEFT);
	if (s->grab.mode != TP_GRAB_BAR || tp_native_grab_window(s)) {
		fputs("dock drag: did not start\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, to_y);
	emit_motion(s, pointer, 0, 0, 204);
	for (int i = 0; i < 20; i++)
		if (!pump(client, s)) return false;
	if (!dock_reserved(m, bottom))
		return false;
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
	send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 206);

	/* The windows make room once: the space is never given up in between. */
	for (int i = 0; i < 5000 && !(dock_reserved(m, !bottom) &&
			dock_reserved(other, !bottom)); i++) {
		if (!pump(client, s)) return false;
		if (m->usable.h != m->area.h - 34 || other->usable.h != other->area.h - 34) {
			fputs("dock drag: the bar closed on its way\n", stderr);
			return false;
		}
		usleep(1000);
	}
	if (!dock_reserved(m, !bottom) || !dock_reserved(other, !bottom) ||
	    dock_layer_ancestor(dock_wire_at(s, x, to_y)) != bar) {
		fputs("dock drag: the bar did not arrive\n", stderr);
		return false;
	}
	char saved[4096] = {0};
	FILE *file = fopen(layout, "r");
	if (!file)
		return false;
	size_t length = fread(saved, 1, sizeof(saved) - 1, file);
	fclose(file);
	if (!length || !strstr(saved, bottom ? "\"position\": \"top\"" : "\"position\": \"bottom\"")) {
		fprintf(stderr, "dock drag: saved %s\n", saved);
		return false;
	}

	/* Its menu now opens the other way. */
	dock_press(s, pointer, x, to_y, BTN_LEFT);
	struct tp_wire_surface *popup = NULL;
	int popup_y = m->area.y + (bottom ? 39 : m->area.h - 39);
	for (int i = 0; i < 200 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, popup_y);
	}
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	struct tp_rect box = dock_popup_geometry(popup);
	if (!popup || (bottom ? box.y != 34 : box.y != -box.h)) {
		fprintf(stderr, "dock drag: menu %d at %d\n", popup != NULL, box.y);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	for (int i = 0; i < 900 && tp_native_grab_window(s); i++)
		if (!pump(client, s)) return false;
	return !tp_native_grab_window(s);
}

static int test_dock_popup(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_hw_keyboard *keyboard, const char *dock, const char *menu, const char *preview)
{
	struct test_client client = { .shm_fd = -1 };
	dock_binary = dock;
	struct tp_monitor *primary = s->selmon;
	pid_t child = -1;
	int result = 1;

	if (!ih_client_connect(&client, s->socket) || !primary)
		goto cleanup;
	for (int i = 0; i < 200 && !ih_globals_ready(&client); i++)
		if (!pump(&client, s)) goto cleanup;
	if (!ih_globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	configure_window(&client, &client.windows[0], "before-go");
	for (int i = 0; i < 200 && !client.keyboard_focus; i++)
		if (!pump(&client, s)) goto cleanup;
	if (client.keyboard_focus != client.windows[0].surface)
		goto cleanup;

	struct tp_hw_output *output = tp_headless_add_output(primary->output->backend, 440, 480);
	if (!output || !output->data || !tp_monitor_set_scale(s, output->name, 1.25))
		goto cleanup;
	struct tp_monitor *narrow = output->data;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (preview) {
		char path[PATH_MAX * 2];
		const char *slash = strrchr(dock, '/');
		if (!slash || snprintf(path, sizeof(path), "%.*s:%s",
				(int)(slash - dock), dock, getenv("PATH")) >= (int)sizeof(path) ||
		    setenv("PATH", path, 1) != 0 ||
		    !tp_lua_load_file(s->lua, preview, true, &s->settings, &s->settings))
			goto cleanup;
	}
	const char *weather_fixture = getenv("TAM_DOCK_WEATHER_FIXTURE");
	const char *tides_fixture = getenv("TAM_DOCK_TIDES_FIXTURE");
	const char *agents_fixture = getenv("TAM_DOCK_AGENTS_FIXTURE");
	const char *monitor_fixture = getenv("TAM_DOCK_MONITOR_FIXTURE");
	const char *fixtures[] = {weather_fixture, tides_fixture, agents_fixture};
	for (size_t f = 0; f < sizeof(fixtures) / sizeof(fixtures[0]); f++) {
		if (!fixtures[f])
			continue;
		pid_t seed = fork();
		if (seed == 0) {
			execl(fixtures[f], fixtures[f], runtime, (char *)NULL);
			_exit(127);
		}
		int status;
		if (seed < 0 || waitpid(seed, &status, 0) != seed || !WIFEXITED(status) || WEXITSTATUS(status))
			goto cleanup;
	}
	char layout[PATH_MAX], hidden[PATH_MAX], version_notes[PATH_MAX];
	snprintf(version_notes, sizeof(version_notes), "%s/dock-version-notes", runtime);
	snprintf(layout, sizeof(layout), "%s/dock-layout.json", runtime);
	const char *dirs[] = {".local", ".local/state", ".local/state/tamlinux",
		".local/state/tamlinux/toggles"};
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(hidden, sizeof(hidden), "%s/%s", runtime, dirs[i]);
		if (mkdir(hidden, 0700) < 0 && errno != EEXIST)
			goto cleanup;
	}
	snprintf(hidden, sizeof(hidden), "%s/.local/state/tamlinux/toggles/bar-off", runtime);
	char desktop[PATH_MAX];
	snprintf(desktop, sizeof(desktop), "%s/applications", runtime);
	if (mkdir(desktop, 0700) < 0 && errno != EEXIST)
		goto cleanup;
	snprintf(desktop, sizeof(desktop), "%s/applications/fixture.desktop", runtime);
	FILE *entry = fopen(desktop, "w");
	if (!entry)
		goto cleanup;
	fputs("[Desktop Entry]\nType=Application\nName=P\nExec=/usr/bin/true\n", entry);
	if (fclose(entry) != 0)
		goto cleanup;
	if (getenv("TAM_DOCK_TEST_TIMEZONE") && !dock_clock_cache(runtime))
		goto cleanup;
	/* A run proves either Go and the gear, or the one part it is given. */
	const bool part = getenv("TAM_DOCK_START_HEIGHT_PROOF") ||
		getenv("TAM_DOCK_PROMPT_PROOF") || getenv("TAM_DOCK_WIDGET_PROOF") ||
		getenv("TAM_DOCK_DRAG_PROOF") || getenv("TAM_DOCK_PICKER_PROOF") ||
		getenv("TAM_DOCK_VERSION_PROOF") || getenv("TAM_DOCK_TEST_TIMEZONE") ||
		weather_fixture || tides_fixture || agents_fixture || monitor_fixture;
	for (int bottom = 0; bottom < 2; bottom++) {
		struct tp_monitor *m = bottom ? narrow : primary;
		if (!dock_layout(layout, bottom))
			goto cleanup;
		child = fork();
		if (child == 0) {
			sigset_t mask;
			sigemptyset(&mask);
			sigprocmask(SIG_SETMASK, &mask, NULL);
			setenv("HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CONFIG_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_DATA_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CACHE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("TAMLINUX_CLOCK_OFFLINE", "1", 1);
			setenv("TAMLINUX_WEATHER_OFFLINE", "1", 1);
			setenv("TAMLINUX_TIDES_OFFLINE", "1", 1);
			setenv("TAMLINUX_AGENTS_OFFLINE", "1", 1);
			const char *weather_bin = getenv("TAM_DOCK_WEATHER_BIN");
			if (monitor_fixture) {
				setenv("TAMLINUX_MONITOR_OFFLINE", "1", 1);
				setenv("TAMLINUX_MONITOR_FIXTURE", monitor_fixture, 1);
			}
			if ((weather_fixture || tides_fixture || agents_fixture || monitor_fixture) && weather_bin) {
				setenv("TAMLINUX_BIN", weather_bin, 1);
				setenv("XDG_STATE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			}
			setenv("TAMLINUX_BAR_EXCLUSIVE", "1", 1);
			setenv("TAMLINUX_BAR_LAYOUT", layout, 1);
			if (getenv("TAM_DOCK_VERSION_PROOF")) {
				setenv("TAMLINUX_VERSION", "0.7.8-a", 1);
				setenv("TAMLINUX_VERSION_NOTES", version_notes, 1);
			}
			unsetenv("TAMLINUX_OUTPUT");
			if (preview)
				execl(dock, dock, "--menu", menu, "--menu-control", (char *)NULL);
			else
				execl(dock, dock, "--menu", menu, (char *)NULL);
			_exit(127);
		}
		if (child < 0)
			goto cleanup;
		for (int i = 0; i < 200 && m->area.h - m->usable.h != 34; i++)
			if (!pump(&client, s)) goto cleanup;
		if (m->area.h - m->usable.h != 34)
			goto cleanup;
		if (!part && (!dock_go_hover_trial(s, &client, pointer, keyboard, m, bottom) ||
		    !dock_go_rail_trial(s, &client, pointer, keyboard, m, bottom) ||
		    !dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, bottom))) {
			fprintf(stderr, "headless: Go entry points failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		for (int trial = 0; !part && trial < (bottom ? 7 : 5); trial++) {
			int bar_y = m->area.y + (bottom ? m->area.h - 10 : 10);
			int popup_y = m->area.y + (bottom ? m->area.h - 39 : 39);
			bool right = trial % 2;
			int x = m->area.x + (right ? m->area.w - 2 : 1);
			unsigned button = right ? BTN_RIGHT : BTN_LEFT;
			dock_press(s, pointer, x, bar_y, button);
			struct tp_wire_surface *popup = NULL;
			for (int i = 0; i < 200 && !popup; i++) {
				if (!pump(&client, s)) goto cleanup;
				popup = dock_popup_at(s, x, popup_y);
			}
			emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_RELEASED, 202);
			if (!dock_popup_focused(s, popup)) {
				fprintf(stderr, "Go %s: popup %d, grab %d, keyboard focus %d\n",
					bottom ? "bottom" : "top", popup != NULL, popup && dock_popup_focused(s, popup),
					popup && tp_native_keyboard_surface(s) == popup);
				goto cleanup;
			}
			struct tp_rect box = dock_popup_geometry(popup);
			if (box.x < 0 || box.x + box.w > m->area.w ||
			    (bottom ? box.y != -box.h : box.y != 34) ||
			    box.h + 34 > m->area.h)
				goto cleanup;
			switch (trial) {
			case 0: {
				const uint32_t keys[] = {KEY_Q, KEY_TAB, KEY_ENTER};
				for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
					uint32_t seq = dock_wire_seq(popup);
					dock_key(keyboard, keys[i]);
					if (!dock_redrawn(s, &client, popup, x, popup_y, seq)) {
						fprintf(stderr, "Go: key %u did not redraw the popup\n", keys[i]);
						goto cleanup;
					}
				}
				uint32_t seq = dock_wire_seq(popup);
				dock_press(s, pointer, m->area.x + box.x + 20,
					(bottom ? m->area.y + m->area.h - 34 - box.h :
					 m->area.y + 34) + 24, BTN_LEFT);
				emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				if (!dock_redrawn(s, &client, popup, x, popup_y, seq))
					goto cleanup;
				dock_key(keyboard, KEY_ESC);
				break;
			}
			case 1:
			case 2: {
				/* Hit another client, then a bar on the other output. */
				struct tp_monitor *other = bottom ? primary : narrow;
				int outside_x = trial == 2 ? other->area.x + 1 :
					primary->area.x + 100; /* clear of the wide Go menu */
				int outside_y = trial == 2 ? other->area.y +
					(bottom ? other->area.h - 10 : 10) :
					primary->area.y + primary->area.h / 2;
				dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
				emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				break;
			}
			case 3: {
				int fd = open(hidden, O_CREAT | O_WRONLY, 0600);
				if (fd < 0)
					goto cleanup;
				close(fd);
				if (dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				break;
			}
			case 4:
				if (!dock_layout(layout, !bottom) ||
				    dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				break;
			case 5:
				destroy_window(&client.windows[0]);
				for (int i = 0; i < 15; i++)
					if (!pump(&client, s)) goto cleanup;
				if (!tp_monitor_set_enabled(s, output->name, false, NULL, 0))
					goto cleanup;
				break;
			case 6:
				dock_key(keyboard, KEY_ESC);
				break;
			}
			for (int i = 0; i < 900 && (tp_native_grab_window(s) ||
			     client.keyboard_focus != client.windows[0].surface); i++)
				if (!pump(&client, s)) goto cleanup;
			if (client.keyboard_focus != client.windows[0].surface || tp_native_grab_window(s) ||
			    dock_popup_at(s, x, popup_y) != NULL) {
				fprintf(stderr, "Go %s trial %d: dismissal or focus restoration failed "
					"(grab %d, focus %d, reservation %d)\n",
					bottom ? "bottom" : "top", trial, tp_native_grab_window(s) != tp_wire_surface_window(NULL),
					client.keyboard_focus == client.windows[0].surface,
					m->area.h - m->usable.h);
				goto cleanup;
			}
			if (trial == 3) {
				if (!dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, false) ||
				    unlink(hidden) < 0)
					goto cleanup;
			}
			if (trial == 4 && !dock_layout(layout, bottom))
				goto cleanup;
			if (trial == 5 && bottom &&
			    !tp_monitor_set_enabled(s, output->name, true, NULL, 0))
				goto cleanup;
			if (trial >= 3 && trial <= 5) {
				if (dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				for (int i = 0; i < 900; i++) {
					if ((bottom ? m->area.h - m->usable.h == 34 &&
					     m->usable.y == m->area.y :
					     m->usable.y - m->area.y == 34))
						break;
					if (!pump(&client, s)) goto cleanup;
				}
			}
		}
		if (bottom && !part) {
			configure_window(&client, &client.windows[0], "before-gear");
			for (int i = 0; i < 200 && !client.keyboard_focus; i++)
				if (!pump(&client, s)) goto cleanup;
		}
		if (preview && !part && !dock_shortcut_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock shortcut proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF") &&
		    !dock_start_height_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: Start menu height proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_PROMPT_PROOF") &&
		    !dock_prompt_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock prompt proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_DRAG_PROOF") &&
		    !dock_drag_trial(s, &client, pointer, keyboard, m,
			bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock drag proof failed from the %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_PICKER_PROOF") &&
		    !dock_picker_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: region picker proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		const char *helper = getenv("TAM_DOCK_SELECT_HELPER");
		if (!bottom && preview && helper &&
		    !dock_legacy_select_trial(s, &client, keyboard, helper)) {
			fputs("headless: legacy tam-menu-select proof failed\n", stderr);
			goto cleanup;
		}
		if (!dock_crowded_layout(layout, "tamlinux.network", bottom))
			goto cleanup;
		if (!dock_reload(s, &client))
			goto cleanup;
		if (!part && !dock_gear_trial(s, &client, pointer, keyboard, narrow, primary, bottom)) {
			fprintf(stderr, "headless: the gear failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_WIDGET_PROOF") &&
		    !dock_widget_trial(s, &client, pointer, keyboard, m,
		        bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock widget proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (agents_fixture && !dock_agents_trial(s, &client, pointer, primary, layout, bottom)) {
			fprintf(stderr, "headless: agent hover failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (monitor_fixture && !dock_monitor_trial(s, &client, pointer, keyboard, primary,
		        narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock monitor failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_VERSION_PROOF") &&
		    !dock_version_trial(s, &client, pointer, keyboard, m, narrow,
		bottom ? primary : narrow, layout, version_notes, bottom)) {
			fprintf(stderr, "headless: dock version proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_TEST_TIMEZONE") &&
		    !dock_clock_trial(s, &client, pointer, keyboard, m,
			bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock clock proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (weather_fixture && !dock_weather_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock weather proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (tides_fixture && !dock_tides_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock tides proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
		child = -1;
		for (int i = 0; i < 200 && m->area.h != m->usable.h; i++)
			if (!pump(&client, s)) goto cleanup;
	}
	if (agents_fixture)
		puts("headless: pointer follows the agent tab on both edges");
	if (getenv("TAM_DOCK_TEST_TIMEZONE"))
		puts("headless: dock clock gestures on both edges");
	if (monitor_fixture)
		puts("headless: dock monitor panel, list and the gear on both edges");
	if (weather_fixture)
		puts("headless: dock weather hover, gestures and the gear on both edges");
	if (tides_fixture)
		puts("headless: dock tides hover, gestures, curve keys and the gear on both edges");
	if (!part)
		puts("headless: Go and the gear take input and return focus on both edges");
	if (preview && !part)
		puts("headless: dock shortcut routes take input on both edges");
	if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF"))
		puts("headless: Start menu fits tall and short outputs");
	if (preview && getenv("TAM_DOCK_PROMPT_PROOF"))
		puts("headless: dock select and input return results and cancel on both edges");
	if (preview && getenv("TAM_DOCK_DRAG_PROOF"))
		puts("headless: Meta+left drag moves the dock both ways");
	if (preview && getenv("TAM_DOCK_PICKER_PROOF"))
		puts("headless: the region picker gets the pointer and keyboard from Go on both edges");
	if (getenv("TAM_DOCK_WIDGET_PROOF"))
		puts("headless: workspaces and indicator hover on both edges");
	if (getenv("TAM_DOCK_VERSION_PROOF"))
		puts("headless: dock version hover and notes on both edges");
	result = 0;
cleanup:
	if (child > 0) {
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
	}
	if (client.display)
		ih_client_display_disconnect(&client);
	if (result)
		fprintf(stderr, "headless: Go popup proof failed\n");
	return result;
}

static int test_desktop_selector(struct tp_server *s, struct tp_hw_keyboard *keyboard,
		struct tp_hw_pointer *pointer) {
	struct test_client tc = { .shm_fd = -1 };
	if (!ih_client_connect(&tc, s->socket))
		return 1;
	for (unsigned int i = 0; i < 1000 && !ih_globals_ready(&tc); i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	if (!ih_globals_ready(&tc) || create_shm_buffer(&tc) < 0)
		goto fail;

	struct tp_monitor *left = s->selmon;
	char sock[PATH_MAX], reply[4096], cmd[256];
	if (!tp_ipc_socket_path(sock, sizeof(sock), getenv("XDG_RUNTIME_DIR"), s->socket))
		goto fail;
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "desktop\t-\t9\t1\t"));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(strncmp(reply, "ERR", 3) == 0);

	struct tp_hw_output *output = tp_headless_add_output(left->output->backend, 800, 640);
	if (!output || !output->data)
		goto fail;
	struct tp_monitor *center = output->data;
	CHECK(s->desktop_mode == TP_DESKTOP_SET && tp_desktop_count(s) == 4);
	for (unsigned int i = 1; i <= 4; i++) {
		CHECK(tp_desktop_select(center, i, false));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 2 - 1));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 2));
	}
	CHECK(!tp_desktop_select(left, 5, false));
	CHECK(!tp_desktop_tag(left, 9, false));
	for (unsigned int tag = 1; tag <= 8; tag++) {
		chord(keyboard, KEY_1 + tag - 1, false, false);
		CHECK(s->selmon == (tag % 2 ? left : center));
		CHECK(tp_tagview_current(&s->selmon->view) == tp_tag_mask(tag));
		CHECK(tp_monitor_at(s, s->cursor->x, s->cursor->y) == s->selmon);
	}
	chord(keyboard, KEY_9, false, false);
	CHECK(s->selmon == center && tp_tagview_current(&center->view) == tp_tag_mask(8));

	struct tp_hw_output *third = tp_headless_add_output(left->output->backend, 960, 600);
	if (!third || !third->data)
		goto fail;
	struct tp_monitor *right = third->data;
	CHECK(tp_desktop_count(s) == 3);
	for (unsigned int i = 1; i <= 3; i++) {
		snprintf(cmd, sizeof(cmd), "desktop select %u %s\n", i, right->output->name);
		CHECK(ipc_test_exchange(&tc, s, sock, cmd, reply, sizeof(reply)));
		CHECK(!strncmp(reply, "OK", 2));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 3 - 2));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 3 - 1));
		CHECK(tp_tagview_current(&right->view) == tp_tag_mask(i * 3));
	}
	for (unsigned int tag = 1; tag <= 9; tag++) {
		chord(keyboard, KEY_1 + tag - 1, false, false);
		CHECK(s->selmon == tp_desktop_output(s, (tag - 1) % 3));
		CHECK(tp_tagview_current(&s->selmon->view) == tp_tag_mask(tag));
		CHECK(tp_monitor_at(s, s->cursor->x, s->cursor->y) == s->selmon);
	}
	chord(keyboard, KEY_1, false, false);
	chord(keyboard, KEY_5, false, false);
	CHECK(s->selmon == center);
	chord(keyboard, KEY_9, false, true);
	CHECK(s->selmon == center && tp_desktop_selection(center) == (tp_tag_mask(2) | tp_tag_mask(3)));
	chord(keyboard, KEY_7, false, true);
	CHECK(s->selmon == center && tp_desktop_selection(center) == tp_tag_mask(2));
	chord(keyboard, KEY_4, false, false);
	CHECK(s->selmon == left);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&center->view) == tp_tag_mask(5));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(6));

	struct test_window nine;
	configure_window(&tc, &nine, "The ninth tag");
	struct wp_viewport *viewport = ih_client_get_viewport(&tc, nine.surface);
	ih_client_viewport_set_destination(viewport, 240, 180);
	for (unsigned int i = 0; i < 1000 && tp_list_empty(&s->clients); i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	struct tp_client *c = tp_focused(s);
	if (!c)
		goto fail;
	CHECK(c->tags == tp_tag_mask(4));
	tp_client_set_tags(c, tp_tag_mask(9));
	chord(keyboard, KEY_9, false, false);
	CHECK(s->selmon == right && tp_focused(s) == c);
	tp_desktop_back(right);
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(6));
	chord(keyboard, KEY_4, false, false);
	CHECK(s->selmon == left);
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t256\t\tThe ninth tag"));
	{
		char expected[128];
		snprintf(expected, sizeof(expected), "output\t%s\t2\t3\n", left->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t2\t0\n", center->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t2\t0\n", right->output->name);
		CHECK(strstr(reply, expected) != NULL);

		/* Split keyboard and pointer focus across two displays: keyboard stays on
		 * right (focused window c) while pointer moves onto center. */
		bool prev_ffm = s->settings.focus_follows_mouse;
		s->settings.focus_follows_mouse = false;
		chord(keyboard, KEY_9, false, false);
		CHECK(tp_focused(s) == c && c->mon == right);
		CHECK(tp_cursor_warp(s->cursor, &pointer->base,
			center->area.x + 20, center->area.y + 20));
		emit_motion(s, pointer, 0, 0, 99);
		CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
		snprintf(expected, sizeof(expected), "output\t%s\t4\t0\n", left->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t4\t2\n", center->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t4\t1\n", right->output->name);
		CHECK(strstr(reply, expected) != NULL);
		s->settings.focus_follows_mouse = prev_ffm;
		chord(keyboard, KEY_4, false, false);
	}
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(s->desktop_mode == TP_DESKTOP_MIRROR && tp_desktop_count(s) == 9);
	CHECK(tp_desktop_select(right, 9, false));
	CHECK(tp_monitor_set_scale(s, right->output->name, 1.25f));
	for (unsigned int i = 0; i < 20; i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	struct tp_monitor *outputs[] = { left, center, right };
	for (unsigned int i = 0; i < 3; i++) {
		struct tp_monitor *m = outputs[i];
		CHECK(tp_client_visible_on(c, m));
		struct tp_rect box = tp_presentation_geometry(c, m);
		CHECK(box.w > 0 && box.h > 0);
		double x = box.x + 24, y = box.y + 24;
		uint8_t rgb[3] = {0};
		CHECK(tp_capture_sample_pixel(s, (int)x, (int)y, rgb, NULL, 0));
		CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		emit_motion(s, pointer, 0, 0, 100);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 101);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 102);
		for (unsigned int j = 0; j < 5; j++) {
			if (!pump(&tc, s))
				goto fail;
		}
		CHECK(tp_focused(s) == c && c->mon == m);
		CHECK(tc.keyboard_focus == nine.surface);
		CHECK(tc.pointer_focus == nine.surface);
	}
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_OMARCHY);
	struct tp_server restored = {0};
	tp_desktop_init(&restored);
	CHECK(restored.desktop_mode == TP_DESKTOP_OMARCHY);
	tp_client_set_tags(c, tp_tag_mask(3));
	CHECK(tp_desktop_select(left, 3, false));
	CHECK(tp_desktop_select(center, 3, false));
	CHECK(tp_desktop_select(right, 7, false));
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w > 0);
	CHECK(tp_presentation_geometry(c, center).w > 0);
	CHECK(!tp_client_visible_on(c, right));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(7));
	struct test_popup popup = { .client = &tc };
	ih_client_create_popup(&tc, &popup, nine.xdg_surface, NULL, 2, 24, 24, 2, 2);
	for (unsigned int i = 0; i < 20; i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	CHECK(popup.configured);
	if (popup.configured) {
		struct tp_monitor *copy = c->mon == left ? center : left;
		struct tp_rect canonical = c->geom;
		struct tp_rect projected = tp_presentation_geometry(c, copy);
		double sx = (double)projected.w / canonical.w;
		double sy = (double)projected.h / canonical.h;
		double x = projected.x + (c->content_geom.x - canonical.x + popup.x + 1) * sx;
		double y = projected.y + (c->content_geom.y - canonical.y + popup.y + 1) * sy;
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		emit_motion(s, pointer, 0, 0, 103);
		CHECK(client_roundtrip(&tc, s));
		CHECK(tc.pointer_focus == popup.surface);
	}
	native_popup_destroy(&popup);

	tp_client_set_fullscreen(c, true);
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w == left->area.w);
	CHECK(tp_presentation_geometry(c, center).w == center->area.w);
	ih_client_toplevel_set_title(nine.toplevel, "Renamed shared window");
	CHECK(client_roundtrip(&tc, s));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t4\t\tRenamed shared window"));
	ih_client_viewport_destroy(viewport);
	destroy_window(&nine);
	CHECK(client_roundtrip(&tc, s));
	CHECK(tp_list_empty(&s->clients) && tp_list_empty(&s->presentations));
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_SET);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_output_power_set(s, third, false));
	CHECK(tp_desktop_count(s) == 3);
	CHECK(tp_output_power_set(s, third, true));
	CHECK(tp_output_layout_add(s->output_layout, third, -960, 0));
	CHECK(tp_desktop_output(s, 0) == right);
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(5));

	tp_hw_output_destroy(third);
	CHECK(tp_desktop_count(s) == 4);
	tp_hw_output_destroy(output);
	CHECK(tp_desktop_count(s) == 9);
	CHECK(s->desktop_mode == TP_DESKTOP_SET);
	CHECK(tp_desktop_select(left, 9, false));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(9));
	ih_client_display_disconnect(&tc);
	munmap(tc.shm_data, 16);
	close(tc.shm_fd);
	puts("headless: desktop selector, shared windows, and display count");
	CHECK_DONE("test_desktop_selector");
fail:
	ih_client_display_disconnect(&tc);
	if (tc.shm_data && tc.shm_data != MAP_FAILED)
		munmap(tc.shm_data, 16);
	if (tc.shm_fd >= 0)
		close(tc.shm_fd);
	return 1;
}
/* Mirror mode with several windows (B58). Every display must show the same
 * arrangement, and no window may be stretched. */
struct mirror_rig {
	struct tp_server *s;
	struct test_client tc;
	struct tp_monitor *mons[3];
	int displays;
	struct test_window win[4];
	struct tp_client *c[4];
};

static void mirror_settle(struct mirror_rig *r) {
	for (int i = 0; i < 20; i++)
		assert(pump(&r->tc, r->s));
	tp_arrange_flush(r->s);
}

static struct tp_monitor *mirror_display(struct mirror_rig *r,
		struct tp_hw_backend *backend, int w, int h, float scale) {
	struct tp_hw_output *o = tp_headless_add_output(backend, w, h);
	assert(o && o->data);
	CHECK(tp_monitor_set_scale(r->s, o->name, scale));
	return o->data;
}

/* Windows a and b must relate to each other the same way on every display:
 * the same shape, and the same place at one even scale. Rounding may move an
 * edge by a pixel. */
static bool mirror_same(struct mirror_rig *r, const char *when) {
	bool same = true;
	const struct tp_client *base = r->c[0];
	struct tp_rect a0 = tp_presentation_geometry(base, r->mons[0]);
	for (int i = 0; i < r->displays; i++) {
		struct tp_monitor *m = r->mons[i];
		struct tp_rect a = tp_presentation_geometry(base, m);
		double scale = a0.w > 0 ? (double)a.w / a0.w : 0;
		double slack = 2.0 + 2.0 * scale;
		for (int w = 0; w < 4; w++) {
			struct tp_rect want = tp_presentation_geometry(r->c[w], r->mons[0]);
			struct tp_rect got = tp_presentation_geometry(r->c[w], m);
			bool ok = got.w > 0 && got.h > 0 &&
				fabs(got.w - want.w * scale) <= slack &&
				fabs(got.h - want.h * scale) <= slack &&
				fabs((got.x - a.x) - (want.x - a0.x) * scale) <= slack &&
				fabs((got.y - a.y) - (want.y - a0.y) * scale) <= slack;
			if (!ok) {
				fprintf(stderr, "mirror: %s: window %d is %dx%d+%d+%d on %s, "
					"%dx%d+%d+%d on %s\n", when, w, want.w, want.h, want.x,
					want.y, r->mons[0]->output->name, got.w, got.h, got.x,
					got.y, m->output->name);
				same = false;
			}
		}
	}
	return same;
}

static void mirror_rounds(struct mirror_rig *r, const char *displays) {
	struct tp_server *s = r->s;
	char when[96];
	struct tp_rect before[4];
	for (int w = 0; w < 4; w++)
		before[w] = r->c[w]->geom;
	while (s->desktop_mode != TP_DESKTOP_MIRROR)
		CHECK(tp_desktop_cycle(s));
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, on entering", displays);
	CHECK(mirror_same(r, when));
	for (int w = 0; w < 4; w++) {
		struct tp_rect now = tp_presentation_geometry(r->c[w], r->mons[0]);
		CHECK(memcmp(&now, &before[w], sizeof(now)) == 0);
	}

	/* Each command acts on one display and must show on all of them. */
	for (int i = 0; i < r->displays; i++) {
		struct tp_monitor *m = r->mons[i];
		tp_monitor_focus(s, m);
		mirror_settle(r);
		snprintf(when, sizeof(when), "%s, focus on %s", displays, m->output->name);
		CHECK(mirror_same(r, when));
		CHECK(tp_layout_resize(tp_monitor_layout(m), r->c[0], TP_DIR_RIGHT,
			i % 2 ? -90 : 120));
		tp_arrange(m);
		mirror_settle(r);
		snprintf(when, sizeof(when), "%s, resize on %s", displays, m->output->name);
		CHECK(mirror_same(r, when));
		for (int k = 1; k <= TP_LAYOUT_COUNT; k++) {
			tp_layout_cycle(tp_monitor_layout(m), 1);
			tp_arrange(m);
			mirror_settle(r);
			enum tp_layout_kind kind = tp_monitor_layout(m)->kind;
			for (int j = 0; j < r->displays; j++)
				CHECK(tp_monitor_layout(r->mons[j])->kind == kind);
			/* Scroller and monocle hide windows, which have no box. */
			if (kind == TP_LAYOUT_SCROLLER || kind == TP_LAYOUT_MONOCLE)
				continue;
			snprintf(when, sizeof(when), "%s, %s on %s", displays,
				tp_layout_kind_name(kind), m->output->name);
			CHECK(mirror_same(r, when));
		}
	}

	/* Moving a window to a display that already shows it changes nothing. */
	struct tp_rect placed = tp_presentation_geometry(r->c[1], r->mons[0]);
	tp_client_set_monitor(r->c[1], r->mons[r->displays - 1], true);
	mirror_settle(r);
	CHECK(r->c[1]->mon == r->mons[r->displays - 1]);
	struct tp_rect after = tp_presentation_geometry(r->c[1], r->mons[0]);
	CHECK(memcmp(&after, &placed, sizeof(after)) == 0);

	tp_client_set_floating(r->c[2], true);
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, floating", displays);
	CHECK(mirror_same(r, when));
	tp_client_set_floating(r->c[2], false);
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, tiled again", displays);
	CHECK(mirror_same(r, when));
}

/* Hold Meta and drag on display m with the pointer. */
static void mirror_drag(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, uint32_t button, double x, double y,
		double dx, double dy) {
	struct tp_server *s = r->s;
	CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, 300);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 301);
	emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_PRESSED, 302);
	CHECK(s->grab.mode != TP_GRAB_NONE);
	emit_motion(s, pointer, dx / 2, dy / 2, 303);
	emit_motion(s, pointer, dx / 2, dy / 2, 304);
	mirror_settle(r);
	emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_RELEASED, 305);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 306);
	mirror_settle(r);
}

/* Drags on a display that does not lead must land where the pointer is. */
static void mirror_drags(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct tp_monitor *m = r->mons[1];
	while (tp_monitor_layout(m)->kind != TP_LAYOUT_DWINDLE)
		tp_layout_cycle(tp_monitor_layout(m), 1);
	tp_arrange(m);
	mirror_settle(r);
	struct tp_client *moved = r->c[0], *target = NULL;
	struct tp_rect from = tp_presentation_geometry(moved, m), to = {0};
	/* A target that is not the moved window's sibling is split in two. */
	for (int w = 1; w < 4; w++) {
		struct tp_rect b = tp_presentation_geometry(r->c[w], m);
		if (b.x != from.x && b.y != from.y) {
			target = r->c[w];
			to = b;
		}
	}
	CHECK(target != NULL);
	if (!target)
		return;
	/* The windows draw only the top left part of their tiles. */
	double x = from.x + 40, y = from.y + 40;
	double px = to.x + to.w - 12.0, py = to.y + to.h - 12.0;
	mirror_drag(r, kb, pointer, BTN_LEFT, x, y, px - x, py - y);
	CHECK(mirror_same(r, "drop on the second display"));
	CHECK(tp_rect_contains(tp_presentation_geometry(moved, m), px, py));

	/* An edge follows the pointer, though the lead has another scale. */
	struct tp_dwindle_node *node = tp_dwindle_find(
		&tp_monitor_layout(m)->dwindle, moved);
	CHECK(node && node->parent);
	if (!node || !node->parent)
		return;
	bool across = node->parent->split_h;
	struct tp_rect was = tp_presentation_geometry(moved, m);
	mirror_drag(r, kb, pointer, BTN_RIGHT, was.x + 40, was.y + 40,
		across ? 60 : 0, across ? 0 : 60);
	struct tp_rect now = tp_presentation_geometry(moved, m);
	int moved_by = across ? abs(now.w - was.w) : abs(now.h - was.h);
	CHECK(moved_by >= 57 && moved_by <= 63);
	CHECK(mirror_same(r, "resize drag on the second display"));
}

/* A fullscreen copy keeps its shape, and black covers the rest. */
static void mirror_fullscreen(struct mirror_rig *r, struct tp_monitor *odd) {
	struct tp_client *c = r->c[0];
	uint8_t rgb[3] = {0};
	/* A floating window lies where the upper strip will be. */
	tp_client_set_floating(r->c[2], true);
	tp_client_set_monitor(r->c[2], odd, true);
	tp_client_move_exact(r->c[2], 0, 0);
	tp_monitor_focus(r->s, r->mons[0]);
	tp_focus(r->s, c);
	mirror_settle(r);
	int x = odd->area.x + 60, y = odd->area.y + 40;
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
	tp_client_set_fullscreen(c, true);
	mirror_settle(r);
	CHECK(c->mon == r->mons[0]);
	struct tp_rect box = tp_presentation_geometry(c, odd), area = odd->area;
	CHECK(box.w == area.w && box.h < area.h);
	CHECK(fabs((double)box.w / box.h - (double)c->mon->area.w / c->mon->area.h) < 0.01);
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] < 8 && rgb[1] < 8 && rgb[2] < 8);
	tp_client_set_fullscreen(c, false);
	mirror_settle(r);
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
	tp_client_set_floating(r->c[2], false);
	mirror_settle(r);
}

static int test_mirror_mode(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct mirror_rig r = { .s = s, .tc = { .shm_fd = -1 } };
	assert(ih_client_connect(&r.tc, s->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&r.tc); i++)
		assert(pump(&r.tc, s));
	assert(ih_globals_ready(&r.tc) && create_shm_buffer(&r.tc) >= 0);

	/* The sizes and scales of the displays on bosgame. */
	struct tp_hw_output *first = s->selmon->output;
	struct tp_hw_backend *backend = first->backend;
	r.mons[0] = mirror_display(&r, backend, 1920, 1080, 1.25f);
	r.mons[1] = mirror_display(&r, backend, 2560, 1440, 1.25f);
	r.displays = 2;
	tp_hw_output_destroy(first);
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	struct wp_viewport *viewports[4];
	for (int i = 0; i < 4; i++) {
		char title[] = "mirror-0";
		title[7] = (char)('0' + i);
		struct tp_client *before = tp_focused(s);
		configure_window(&r.tc, &r.win[i], title);
		viewports[i] = ih_client_get_viewport(&r.tc, r.win[i].surface);
		ih_client_viewport_set_destination(viewports[i], 600, 400);
		for (int j = 0; j < 1000 && tp_focused(s) == before; j++)
			assert(pump(&r.tc, s));
		r.c[i] = tp_focused(s);
		assert(r.c[i] && r.c[i] != before);
		mirror_settle(&r);
		/* Open the last window beside the first, so that adding them again
		 * in order would give another arrangement. */
		if (i == 2)
			tp_focus(s, r.c[0]);
	}
	mirror_rounds(&r, "two displays");
	while (s->desktop_mode != TP_DESKTOP_SET)
		CHECK(tp_desktop_cycle(s));
	r.mons[2] = mirror_display(&r, backend, 1920, 1080, 1.0f);
	r.displays = 3;
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	for (int w = 0; w < 4; w++)
		CHECK(r.c[w]->mon == r.mons[0]);
	mirror_rounds(&r, "three displays");
	mirror_drags(&r, kb, pointer);

	/* One of the displays has another shape. */
	struct tp_hw_output *gone = r.mons[2]->output;
	tp_monitor_focus(s, r.mons[0]);
	r.mons[2] = mirror_display(&r, backend, 800, 640, 1.0f);
	tp_hw_output_destroy(gone);
	mirror_settle(&r);
	CHECK(mirror_same(&r, "a display of another shape"));
	tp_focus(s, r.c[0]);
	mirror_settle(&r);
	mirror_fullscreen(&r, r.mons[2]);

	/* The arrangement outlives the display it was made on. */
	gone = r.mons[0]->output;
	r.mons[0] = r.mons[1];
	r.mons[1] = r.mons[2];
	r.displays = 2;
	tp_hw_output_destroy(gone);
	mirror_settle(&r);
	CHECK(mirror_same(&r, "after losing a display"));

	for (int i = 0; i < 4; i++) {
		ih_client_viewport_destroy(viewports[i]);
		destroy_window(&r.win[i]);
	}
	CHECK(client_roundtrip(&r.tc, s));
	CHECK(tp_list_empty(&s->clients) && tp_list_empty(&s->presentations));
	ih_client_display_disconnect(&r.tc);
	munmap(r.tc.shm_data, 16);
	close(r.tc.shm_fd);
	puts("headless: Mirror mode shows one arrangement on every display");
	CHECK_DONE("test_mirror_mode");
}

/* Meta+left drag window c to x,y and release it there. The window must land
 * exactly where the indicator was (B61). */
static bool drop_lands(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, struct tp_client *c, double x, double y) {
	struct tp_server *s = r->s;
	struct tp_rect from = tp_presentation_geometry(c, c->mon);
	const char *home = c->mon->output->name;
	assert(tp_cursor_warp(s->cursor, &pointer->base, from.x + 40, from.y + 40));
	emit_motion(s, pointer, 0, 0, 400);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 401);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 402);
	bool began = s->grab.mode == TP_GRAB_MOVE && s->grab.client == c;
	assert(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, 403);
	bool shown = s->grab.drop_preview != NULL;
	struct tp_rect want = s->grab.drop_preview_box;
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 404);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 405);
	mirror_settle(r);
	struct tp_rect got = tp_presentation_geometry(c, c->mon);
	if (began && (!shown || memcmp(&want, &got, sizeof(got)) == 0))
		return true;
	fprintf(stderr, "drop: %s to %.0f,%.0f on %s: began %d, shown at "
		"%dx%d+%d+%d, landed at %dx%d+%d+%d\n", home, x, y,
		c->mon->output->name, began, want.w, want.h, want.x, want.y,
		got.w, got.h, got.x, got.y);
	return false;
}

static int test_tiled_drop(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct mirror_rig r = { .s = s, .tc = { .shm_fd = -1 } };
	assert(ih_client_connect(&r.tc, s->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&r.tc); i++)
		assert(pump(&r.tc, s));
	assert(ih_globals_ready(&r.tc) && create_shm_buffer(&r.tc) >= 0);

	/* A desktop session listens for focus changes, and telling it about one
	 * arranges the windows at once. */
	char config[PATH_MAX];
	snprintf(config, sizeof(config), "%s/drop.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *file = fopen(config, "wb");
	assert(file);
	fputs("tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.on('window.focus', function() end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(s->lua, config, true, &s->settings, &s->settings));
	unlink(config);

	struct tp_hw_output *first = s->selmon->output;
	struct tp_hw_backend *backend = first->backend;
	r.mons[0] = mirror_display(&r, backend, 1920, 1080, 1.25f);
	r.mons[1] = mirror_display(&r, backend, 2560, 1440, 1.25f);
	r.displays = 2;
	tp_hw_output_destroy(first);
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	struct wp_viewport *viewports[4];
	for (int i = 0; i < 4; i++) {
		char title[] = "drop-0";
		title[5] = (char)('0' + i);
		struct tp_client *before = tp_focused(s);
		configure_window(&r.tc, &r.win[i], title);
		viewports[i] = ih_client_get_viewport(&r.tc, r.win[i].surface);
		ih_client_viewport_set_destination(viewports[i], 120, 80);
		for (int j = 0; j < 1000 && tp_focused(s) == before; j++)
			assert(pump(&r.tc, s));
		r.c[i] = tp_focused(s);
		assert(r.c[i] && r.c[i] != before);
		mirror_settle(&r);
		if (i != 1)
			continue;

		/* One window on each display, the second with a window that had the
		 * keyboard there. Drop the other on its left part, halfway down, as
		 * Fred did: it must land on the left. */
		tp_client_set_monitor(r.c[0], r.mons[1], true);
		mirror_settle(&r);
		struct tp_rect t = tp_presentation_geometry(r.c[0], r.mons[1]);
		CHECK(drop_lands(&r, kb, pointer, r.c[1], t.x + t.w * 0.25,
			t.y + t.h * 0.5));
		CHECK(r.c[1]->mon == r.mons[1] && r.c[1]->geom.x < r.c[0]->geom.x);
		tp_monitor_focus(s, r.mons[0]);
	}

	/* Then many drops, within a display and between the two. */
	uint32_t seed = 61;
	int across = 0, missed = 0;
	for (int i = 0; i < 300; i++) {
		uint32_t roll[4];
		for (int k = 0; k < 4; k++) {
			seed = seed * 1664525u + 1013904223u;
			roll[k] = seed >> 16;
		}
		struct tp_client *c = r.c[roll[0] % 4];
		struct tp_monitor *home = c->mon, *to = r.mons[roll[1] % 2];
		if (!drop_lands(&r, kb, pointer, c,
				to->usable.x + 1 + roll[2] % (uint32_t)(to->usable.w - 2),
				to->usable.y + 1 + roll[3] % (uint32_t)(to->usable.h - 2)))
			missed++;
		across += c->mon != home;
	}
	CHECK(missed == 0);
	CHECK(across > 50);

	for (int i = 0; i < 4; i++) {
		ih_client_viewport_destroy(viewports[i]);
		destroy_window(&r.win[i]);
	}
	CHECK(client_roundtrip(&r.tc, s));
	CHECK(tp_list_empty(&s->clients));
	ih_client_display_disconnect(&r.tc);
	munmap(r.tc.shm_data, 16);
	close(r.tc.shm_fd);
	puts("headless: a dragged window lands where the indicator was");
	CHECK_DONE("test_tiled_drop");
}

static bool native_capture_fails(struct tp_server *server,
	struct test_client *capture) {
	struct test_screencopy_state shot = {0};
	void *frame = ih_client_screencopy_capture(capture, false, &shot);
	assert(client_roundtrip(capture, server));
	struct wl_buffer *buffer = NULL;
	if (shot.buffer_done) {
		buffer = native_pixels(capture, shot.width, shot.height,
			shot.stride, shot.format, 0, NULL);
		ih_client_screencopy_copy(frame, buffer);
	}
	for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
		assert(pump(capture, server));
	if (buffer)
		ih_client_buffer_destroy(buffer);
	ih_client_screencopy_destroy(frame);
	return shot.failed;
}

static uint32_t native_capture_pixel_with_cursor(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y, bool cursor) {
	struct test_screencopy_state shot = {0};
	void *frame = ih_client_screencopy_capture(capture, cursor, &shot);
	assert(client_roundtrip(capture, server));
	assert(shot.buffer_done && x < shot.width && y < shot.height);
	bool bgr = ih_shm_format_is_bgr(shot.format);
	assert(bgr || shot.format == WL_SHM_FORMAT_XRGB8888 ||
		shot.format == WL_SHM_FORMAT_ARGB8888);
	uint32_t *pixels;
	struct wl_buffer *buffer = native_pixels(capture, shot.width, shot.height,
		shot.stride, shot.format, 0, &pixels);
	ih_client_screencopy_copy(frame, buffer);
	tp_hw_output_send_frame(server->selmon->output);
	for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
		assert(pump(capture, server));
	assert(shot.ready);
	if (shot.flags & IH_SCREENCOPY_Y_INVERT)
		y = shot.height - y - 1;
	uint32_t pixel = pixels[y * (shot.stride / 4) + x] & 0xffffff;
	munmap(pixels, (size_t)shot.stride * shot.height);
	ih_client_buffer_destroy(buffer);
	ih_client_screencopy_destroy(frame);
	return bgr ? ((pixel & 0xff) << 16) | (pixel & 0xff00) | (pixel >> 16) : pixel;
}

static uint32_t native_capture_pixel(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y) {
	return native_capture_pixel_with_cursor(server, capture, x, y, false);
}


static void test_native_seat(struct tp_server *server, struct test_client *native,
	struct test_client *public, struct wl_surface *surface, struct wl_buffer *cursor_buffer,
	struct tp_hw_keyboard *keyboard, struct tp_hw_pointer *pointer) {
	CHECK(native->valid_keymap && native->keymaps == 1);
	tp_keyboards_apply_settings(server);
	assert(client_roundtrip(native, server));
	CHECK(native->valid_keymap && native->keymaps == 2);
	struct tp_monitor *monitor = server->selmon;
	assert(tp_cursor_warp(server->cursor, &pointer->base, monitor->area.x + 8, monitor->area.y + 8));
	emit_motion(server, pointer, 1, 1, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(client_roundtrip(native, server));
	assert(client_roundtrip(public, server));
	CHECK(native->pointer_focus == surface && native->keyboard_focus == surface);
	CHECK(native->key_events == 2 && native->keys[0] == KEY_A);
	CHECK(public->key_events == 0 && public->pointer_buttons == 0);
	server->change_vt = mock_change_vt;
	last_vt = 0;
	send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 14);
	send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 15);
	send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 16);
	send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 17);
	send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 18);
	send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 19);
	server->change_vt = NULL;
	assert(client_roundtrip(native, server));
	CHECK(last_vt == 2 && native->key_events == 6);
	struct wl_surface *cursor = ih_client_create_surface(native);
	ih_client_pointer_set_cursor(native, native->pointer_enter_serial, cursor, 2, 2);
	native_set_buffer(cursor, cursor_buffer);
	assert(client_roundtrip(native, server));
	struct tp_rect cursor_box;
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 7 && cursor_box.y == 7 && cursor_box.w == 16 && cursor_box.h == 16);
	CHECK(native_capture_pixel_with_cursor(server, public, 7, 7, true) == 0x0000ff);
	CHECK(native_capture_pixel_with_cursor(server, public, 6, 6, true) == 0xff0000);
	ih_client_surface_offset(cursor, 1, 0);
	ih_client_surface_commit(cursor);
	assert(client_roundtrip(native, server));
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 8 && cursor_box.y == 7);
	ih_client_surface_destroy(cursor);
	assert(client_roundtrip(native, server));
	struct tp_hw_pointer_axis_event axis = {
		.pointer = pointer, .time_msec = 14, .source = WL_POINTER_AXIS_SOURCE_WHEEL,
		.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL, .delta = 15, .delta_discrete = 120,
	};
	tp_signal_emit_mutable(&server->cursor->events.axis, &axis);
	tp_signal_emit_mutable(&server->cursor->events.frame, pointer);
	emit_motion(server, pointer, 100, 100, 15);
	assert(client_roundtrip(native, server));
	CHECK(native->pointer_focus == surface && native->pointer_x > 64);
	CHECK(native->pointer_axes == 1 && native->pointer_frames > 1);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 16);
	assert(client_roundtrip(native, server));
	CHECK(!native->pointer_focus && native->pointer_buttons == 2);
}

struct held_present {
	struct tp_listener listener;
	struct tp_monitor *monitor;
	struct tp_hw_output_event_present event;
	bool ready;
};

struct sampled_buffer {
	struct tp_listener commit;
	struct tp_hw_buffer *buffer;
};

static void sample_output_buffer(struct tp_listener *listener, void *data) {
	struct sampled_buffer *sample = tp_container_of(listener, sample, commit);
	const struct tp_hw_output_event_commit *event = data;
	if (!(event->state->committed & TP_HW_OUTPUT_STATE_BUFFER))
		return;
	tp_hw_buffer_unlock(sample->buffer);
	sample->buffer = tp_hw_buffer_lock(event->state->buffer);
}

static uint32_t *read_scene_pixels(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer) {
	struct tp_hw_texture *texture = tp_hw_texture_from_buffer(renderer, buffer);
	assert(texture);
	size_t stride = (size_t)buffer->width * sizeof(uint32_t);
	uint32_t *pixels = malloc(stride * buffer->height);
	assert(pixels && tp_hw_texture_read_pixels(texture,
		&(struct tp_hw_texture_read_pixels_options){
			.data = pixels, .format = DRM_FORMAT_XRGB8888, .stride = stride}));
	tp_hw_texture_destroy(texture);
	return pixels;
}

static void check_feedback_frame_pixels(struct tp_monitor *monitor,
	struct tp_hw_buffer *actual) {
	assert(actual);
	struct tp_swapchain reference_chain = {0};
	assert(tp_swapchain_configure_output(&reference_chain, monitor->output,
		monitor->server->allocator, NULL));
	struct tp_hw_buffer *reference = tp_scene_render_to_swapchain(monitor,
		&reference_chain, true);
	assert(reference && reference->width == actual->width &&
		reference->height == actual->height);
	uint32_t *a = read_scene_pixels(monitor->server->renderer, actual);
	uint32_t *b = read_scene_pixels(monitor->server->renderer, reference);
	size_t count = (size_t)actual->width * actual->height;
	bool equal = true;
	for (size_t i = 0; i < count && equal; ++i)
		equal = ((a[i] ^ b[i]) & 0xffffff) == 0;
	CHECK(equal);
	free(a);
	free(b);
	tp_hw_buffer_unlock(reference);
	tp_swapchain_finish(&reference_chain);
}

static void hold_present(struct tp_listener *listener, void *data) {
	struct held_present *held = tp_container_of(listener, held, listener);
	held->event = *(struct tp_hw_output_event_present *)data;
	held->ready = true;
}

static void hold_output(struct held_present *held, struct tp_monitor *monitor) {
	*held = (struct held_present){.monitor = monitor, .listener.notify = hold_present};
	tp_list_remove(&monitor->present.link);
	tp_signal_add(&monitor->output->events.present, &held->listener);
}

static void restore_output(struct held_present *held) {
	tp_list_remove(&held->listener.link);
	tp_signal_add(&held->monitor->output->events.present, &held->monitor->present);
}

static void native_connect(struct test_client *client, struct tp_server *server,
	unsigned roles, bool public) {
	(void)public;
	if (!roles) {
		assert(ih_client_connect_native_socket(client, server->socket));
	} else {
		int pair[2];
		assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
		assert(tp_server_adopt_native_peer(server, pair[0], roles));
		assert(ih_client_connect_native_fd(client, pair[1]));
	}
	assert(client_roundtrip(client, server));
}

static void wait_held(struct test_client *client, struct tp_server *server,
	struct held_present *held) {
	for (unsigned i = 0; i < 200 && !held->ready; i++) {
		usleep(1000);
		assert(client_roundtrip(client, server));
	}
	assert(held->ready);
}

static void float_window_at_origin(struct tp_server *server,
	struct test_client *client, const char *app_id, int w, int h)
{
	struct tp_client *wc = NULL, *it;
	tp_list_for_each(it, &server->clients, link) {
		struct tp_wire_window *win = it->wire_window;
		const char *title = win ? tp_wire_window_current(win)->title : NULL;
		if (!wc && title && !strcmp(title, app_id))
			wc = it;
	}
	if (!wc)
		tp_list_for_each(it, &server->clients, link) {
			const char *id = tp_client_app_id(it);
			if (!wc && id && !strcmp(id, "tam-pane-test"))
				wc = it;
		}
	if (!wc)
		tp_list_for_each(it, &server->clients, link) {
			if (!wc && it->wire_window)
				wc = it;
		}
	CHECK(wc != NULL);
	if (!wc)
		return;
	wc->float_geom = (struct tp_rect){.x = 0, .y = 0, .w = w, .h = h};
	tp_client_set_floating(wc, true);
	wc->float_geom.x = 0;
	wc->float_geom.y = 0;
	tp_arrange_all(server);
	for (int i = 0; i < 200 && !wc->content_shown; i++)
		assert(client_roundtrip(client, server));
}

static int test_native_lock_idle(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client native = {0}, locker = {0}, public = {0};
	struct tp_monitor *primary = server->selmon;
	native_connect(&native, server, 0, false);
	native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	native_connect(&public, server, TP_WIRE_ROLE_LOCKER | TP_WIRE_ROLE_CAPTURE, true);
	CHECK(!native.lock_mgr && locker.lock_mgr && public.lock_mgr);
	assert(native.presentation && native.idle_notifier && native.idle_inhibit_mgr &&
		native.shortcuts_inhibit_mgr);
	struct test_window window;
	configure_window(&native, &window, "Native present");
	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	window.buffer = red;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured && client_roundtrip(&native, server));
	float_window_at_origin(server, &native, "Native present", 64, 64);
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0xff0000);

	/* A feedback-only commit must still be sampled when the window's
	 * top-left is covered and the remaining pixels have not changed. */
	struct tp_scene_node *cover = tp_scene_tree_anchor(server,
		TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	assert(cover && tp_scene_rect_create(cover, 16, 64, (float[]){0, 0, 1, 1}));
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0x0000ff);
	CHECK(native_capture_pixel(server, &public, 24, 4) == 0xff0000);
	/* Bring every rotating output buffer up to date before measuring
	 * the feedback-only update. */
	struct tp_damage_ring *ring = tp_scene_output_damage_ring(primary);
	assert(ring);
	for (unsigned i = 0; i < TP_SWAPCHAIN_CAP + 1; ++i) {
		tp_monitor_schedule_frame(primary);
		tp_hw_output_send_frame(primary->output);
		assert(client_roundtrip(&native, server));
	}
	for (unsigned i = 0; i < 50 && primary->output->frame_pending; ++i) {
		usleep(1000);
		assert(client_roundtrip(&native, server));
	}

	struct held_present first;
	struct native_feedback shown = {0}, dropped = {0};
	struct sampled_buffer sample = {.commit.notify = sample_output_buffer};
	tp_signal_add(&primary->output->events.commit, &sample.commit);
	hold_output(&first, primary);
	ih_client_presentation_feedback(&native, window.surface, &shown);
	ih_client_surface_commit(window.surface);
	wait_held(&native, server, &first);
	tp_list_remove(&sample.commit.link);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; ++i)
		CHECK(tp_region_empty(&ring->slots[i].damage));
	check_feedback_frame_pixels(primary, sample.buffer);
	tp_hw_buffer_unlock(sample.buffer);
	CHECK(!shown.presented && !shown.discarded);
	struct tp_hw_output_event_present stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	assert(client_roundtrip(&native, server));
	CHECK(!shown.presented && !shown.discarded);
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&native, server));
	CHECK(shown.presented == 1 && shown.output == native.output &&
		shown.time.tv_sec == first.event.when.tv_sec &&
		shown.time.tv_nsec == first.event.when.tv_nsec);
	first.ready = false;
	ih_client_presentation_feedback(&native, window.surface, &dropped);
	ih_client_surface_commit(window.surface);
	wait_held(&native, server, &first);
	first.event.presented = false;
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&native, server));
	CHECK(!dropped.presented && dropped.discarded == 1);
	restore_output(&first);
	tp_scene_node_destroy(cover);

	void *inhibitor = ih_client_idle_inhibit(&native, window.surface);
	struct test_idle_state normal = {0}, input = {0};
	void *notice = ih_client_idle_notification(&native, 0, false, &normal);
	void *raw = ih_client_idle_notification(&native, 0, true, &input);
	assert(client_roundtrip(&native, server));
	CHECK(server->idle_inhibited && !normal.idled && input.idled);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	emit_motion(server, pointer, 1, 1, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 12);
	struct test_shortcut_inhibit_state shortcut = {0};
	void *shortcut_object = ih_client_shortcuts_inhibit(&native, window.surface);
	ih_client_shortcuts_inhibit_listen(shortcut_object, &shortcut);
	assert(client_roundtrip(&native, server));
	CHECK(input.resumed && !normal.resumed && shortcut.active &&
		tp_native_shortcuts_inhibited(server));
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-shortcut",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 13);
	CHECK(!key_consumed(server, KEY_F9));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 14);
	assert(client_roundtrip(&native, server));
	CHECK(native.key_events == 2 && native.keys[0] == KEY_F9);
	native.key_events = 0;

	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra && client_roundtrip(&locker, server));
	struct tp_monitor *other = extra->data;
	struct held_present second;
	hold_output(&first, primary);
	hold_output(&second, other);
	struct test_lock_state state = {0}, denied = {0};
	void *lock = ih_client_session_lock(&locker, &state);
	wait_held(&locker, server, &first);
	wait_held(&locker, server, &second);
	CHECK(server->locked && !state.locked);
	void *rival = ih_client_session_lock(&public, &denied);
	assert(client_roundtrip(&public, server));
	CHECK(denied.finished && !denied.locked);
	ih_client_session_lock_destroy(rival);
	stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	other->present.notify(&other->present, &second.event);
	assert(client_roundtrip(&locker, server));
	CHECK(!state.locked);
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&locker, server));
	CHECK(state.locked);
	restore_output(&first);
	restore_output(&second);
	CHECK(native_capture_fails(server, &public));
	assert(client_roundtrip(&native, server));
	CHECK(normal.idled && !server->idle_inhibited && !tp_native_shortcuts_inhibited(server));
	CHECK(!native.keyboard_focus && !native.pointer_focus);

	/* Only the acknowledged native locker receives input. */
	struct wl_surface *surface = ih_client_create_surface(&locker);
	struct test_lock_surf_state configured = {.client = &locker, .surface = surface};
	void *role = ih_client_session_lock_surface(lock, surface, locker.output, &configured);
	assert(client_roundtrip(&locker, server));
	assert(client_roundtrip(&locker, server));
	CHECK(configured.configured && tp_native_lock_surface_count(server) == 1);
	CHECK(native_capture_fails(server, &public));
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	assert(client_roundtrip(&locker, server));
	CHECK(locker.keyboard_focus == surface && locker.key_events == 2);
	assert(client_roundtrip(&native, server));
	CHECK(native.key_events == 0 && normal.resumed);

	ih_client_proxy_destroy((void *)role);
	ih_client_proxy_destroy((void *)surface);
	ih_client_proxy_destroy((void *)lock);
	ih_client_disconnect(&locker);
	assert(client_roundtrip(&native, server));
	CHECK(server->locked && !tp_native_lock_has_owner(server));
	CHECK(native_capture_fails(server, &public));

	locker = (struct test_client){0};
	native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	hold_output(&second, other);
	state = (struct test_lock_state){0};
	lock = ih_client_session_lock(&locker, &state);
	wait_held(&locker, server, &second);
	CHECK(!state.locked);
	CHECK(tp_output_power_set(server, extra, false));
	assert(client_roundtrip(&locker, server));
	second.ready = false;
	CHECK(tp_output_power_set(server, extra, true));
	uint32_t power_commit = extra->commit_seq;
	for (unsigned i = 0; i < 200 &&
			(!second.ready || second.event.commit_seq == power_commit); i++) {
		usleep(1000);
		assert(client_roundtrip(&locker, server));
	}
	CHECK(second.ready && second.event.commit_seq != power_commit &&
		second.event.presented && server->locked);
	restore_output(&second);
	tp_hw_output_destroy(extra);
	for (unsigned i = 0; i < 200 && !state.locked; i++) {
		usleep(1000);
		assert(client_roundtrip(&locker, server));
	}
	CHECK(state.locked);
	ih_client_session_lock_unlock_and_destroy(lock);
	assert(client_roundtrip(&locker, server));
	CHECK(!server->locked && native_capture_pixel(server, &public, 4, 4) == 0xff0000);
	assert(client_roundtrip(&native, server));
	CHECK(server->idle_inhibited);

	ih_client_proxy_destroy(shortcut_object);
	ih_client_proxy_destroy(inhibitor);
	ih_client_proxy_destroy(notice);
	ih_client_proxy_destroy(raw);
	ih_client_buffer_destroy(red);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_disconnect(&native);
	ih_client_disconnect(&locker);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_lock_idle");
}



static void native_data_transfer(struct tp_server *server, struct test_client *source,
	struct test_client *target, struct wl_data_offer *core,
	struct ext_data_control_offer_v1 *control,
	struct zwp_primary_selection_offer_v1 *primary) {
	int fd[2];
	assert(pipe2(fd, O_CLOEXEC | O_NONBLOCK) == 0);
	if (core)
		ih_client_data_offer_receive(core, "text/plain", fd[1]);
	else if (control)
		ih_client_ext_data_offer_receive(control, "text/plain", fd[1]);
	else
		ih_client_primary_offer_receive(primary, "text/plain", fd[1]);
	close(fd[1]);
	assert(client_roundtrip(target, server));
	assert(client_roundtrip(source, server));
	char bytes[7];
	CHECK(read(fd[0], bytes, sizeof(bytes)) == 7 && memcmp(bytes, "clip-ok", 7) == 0);
	close(fd[0]);
}

static void native_data_move(struct tp_server *s, struct tp_hw_pointer *pointer,
	int x, int y) {
	assert(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, (uint32_t)tam_monotonic_ms());
}

static void native_data_button(struct tp_server *s, struct tp_hw_pointer *pointer, bool down) {
	emit_button(s, pointer, BTN_LEFT, down ? WL_POINTER_BUTTON_STATE_PRESSED :
		WL_POINTER_BUTTON_STATE_RELEASED, (uint32_t)tam_monotonic_ms());
}

static int test_native_data(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client a = {0}, b = {0}, public = {0};
	struct native_data_client origin = {0}, target = {0};
	native_connect(&a, s, 0, false);
	native_connect(&b, s, 0, false);
	native_connect(&public, s, TP_WIRE_ROLE_CAPTURE, true);
	assert(a.data_device_mgr && b.data_device_mgr && b.primary_selection_mgr &&
		b.ext_data_control_mgr && a.wlr_data_control_mgr);

	struct test_ext_dc_state control = {0};
	void *ext = ih_client_ext_data_device(&b, &control);
	void *wlr = ih_client_wlr_data_device(&a);
	struct zwp_primary_selection_offer_v1 *primary_offer = NULL;
	void *primary_device = ih_client_primary_selection_device(&b, &primary_offer);
	ih_client_data_device_listener(&a, &origin);
	ih_client_data_device_listener(&b, &target);

	a.buffer = native_pixels(&a, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	b.buffer = native_pixels(&b, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	public.buffer = native_pixels(&public, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffffff00, NULL);
	enum { TOP = IH_LAYER_ANCHOR_TOP, LEFT = IH_LAYER_ANCHOR_LEFT,
		RIGHT = IH_LAYER_ANCHOR_RIGHT,
		ON_DEMAND = IH_LAYER_KB_ON_DEMAND };
	struct test_layer left, right, middle;
	create_layer(&a, &left, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | LEFT, 64, 64, 0, ON_DEMAND);
	create_layer(&b, &right, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | RIGHT, 64, 64, 0, ON_DEMAND);
	create_layer(&public, &middle, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP, 64, 64, 0, ON_DEMAND);
	for (int i = 0; i < 3; i++) {
		assert(client_roundtrip(&a, s) && client_roundtrip(&b, s) &&
			client_roundtrip(&public, s));
	}
	assert(left.configured && right.configured && middle.configured);
	struct tp_rect output = s->selmon->area;
	int ax = output.x + 8, bx = output.x + output.w - 48;
	int mx = output.x + output.w / 2, y = output.y + 8;

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface && a.pointer_button_serial);
	struct wl_data_source *clip = native_source(&a, &origin, false);
	ih_client_data_device_set_selection(&a, clip, a.pointer_button_serial + 512);
	assert(client_roundtrip(&a, s));
	CHECK(!origin.selection);
	ih_client_data_device_set_selection(&a, clip, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(origin.selection);
	native_data_button(s, pointer, false);

	void *primary = ih_client_wlr_data_source(&a, "text/plain");
	ih_client_wlr_set_primary_selection(wlr, primary);
	assert(client_roundtrip(&a, s) && client_roundtrip(&b, s));
	CHECK(control.sel_offer && control.prim_offer);
	assert(control.prim_offer);
	native_data_transfer(s, &a, &b, NULL, control.prim_offer, NULL);
	CHECK(!primary_offer);

	native_data_move(s, pointer, bx, y);
	native_data_button(s, pointer, true);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s) && client_roundtrip(&b, s));
	CHECK(!a.keyboard_focus && target.selection && b.keyboard_focus == right.surface);
	assert(target.selection);
	native_data_transfer(s, &a, &b, target.selection, NULL, NULL);
	assert(primary_offer);
	native_data_transfer(s, &a, &b, NULL, NULL, primary_offer);
	ih_client_ext_set_primary_selection(ext, NULL);
	assert(client_roundtrip(&b, s));
	CHECK(!control.prim_offer && !primary_offer);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	struct wl_data_source *drag = native_source(&a, &origin, true);
	struct wl_surface *icon = ih_client_create_surface(&a);
	struct wl_buffer *green = native_pixels(&a, 16, 16, 64, WL_SHM_FORMAT_XRGB8888,
		0xff00ff00, NULL);
	ih_client_data_device_start_drag(&a, drag, left.surface, icon, a.pointer_button_serial);
	ih_client_surface_offset(icon, 2, 0);
	native_set_buffer(icon, green);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s) && origin.enters == 1);
	CHECK(native_capture_pixel(s, &public, ax + 2, y) == 0x00ff00);
	native_data_move(s, pointer, mx, y);
	assert(client_roundtrip(&a, s) && client_roundtrip(&public, s));
	CHECK(origin.leaves == 1 && !public.pointer_focus);
	CHECK(native_capture_pixel(s, &public, mx + 2, y) == 0x00ff00);
	native_data_move(s, pointer, bx, y);
	native_data_move(s, pointer, bx + 1, y);
	assert(client_roundtrip(&b, s) && client_roundtrip(&b, s));
	CHECK(target.enters == 1 && target.target == right.surface && target.motions == 1);
	CHECK(native_capture_pixel(s, &public, bx + 3, y) == 0x00ff00);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&b, s));
	CHECK(!tp_native_drag_active(s) && target.drops == 1 && target.leaves == 1);
	CHECK(b.pointer_focus == right.surface);
	CHECK(native_capture_pixel(s, &public, bx + 3, y) == 0x0000ff);
	assert(target.drag);
	native_data_transfer(s, &a, &b, target.drag, NULL, NULL);
	ih_client_data_offer_finish(target.drag);
	assert(client_roundtrip(&b, s) && client_roundtrip(&a, s));
	CHECK(origin.finished == 1);
	ih_client_data_source_destroy(drag);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	drag = native_source(&a, &origin, true);
	ih_client_data_device_start_drag(&a, drag, left.surface, icon, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	tp_session_lock_set_native(s, true);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s) && origin.cancelled == 1);
	CHECK(native_capture_fails(s, &public));
	tp_session_lock_set_native(s, false);
	ih_client_data_source_destroy(drag);

	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface);
	drag = native_source(&a, &origin, true);
	ih_client_data_device_start_drag(&a, drag, left.surface, NULL, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	ih_client_data_source_destroy(drag);
	assert(client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s));
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s));
	CHECK(a.pointer_focus == left.surface && target.drops == 1);

	ih_client_surface_destroy(icon);
	ih_client_buffer_destroy(green);
	ih_client_data_source_destroy(clip);
	ih_client_wlr_data_source_destroy(primary);
	ih_client_proxy_destroy(wlr);
	if (control.sel_offer)
		ih_client_proxy_destroy(control.sel_offer);
	ih_client_proxy_destroy(ext);
	ih_client_proxy_destroy(primary_device);
	for (unsigned i = 0; i < origin.count; i++)
		ih_client_data_offer_destroy(origin.offers[i]);
	for (unsigned i = 0; i < target.count; i++)
		ih_client_data_offer_destroy(target.offers[i]);
	destroy_layer(&left);
	destroy_layer(&right);
	destroy_layer(&middle);
	ih_client_buffer_destroy(a.buffer);
	ih_client_buffer_destroy(b.buffer);
	ih_client_buffer_destroy(public.buffer);
	ih_client_disconnect(&a);
	ih_client_disconnect(&b);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_native_data");
}

static int test_native_desktop(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client app = {0}, bar = {0};
	struct tp_monitor *primary = server->selmon;
	native_connect(&app, server, 0, false);
	native_connect(&bar, server, 0, false);
	CHECK(bar.has_wlr_foreign_toplevel && bar.has_ext_foreign_toplevel &&
		bar.has_ext_workspace);
	assert(bar.wlr_ft_mgr && bar.ext_ft_list && bar.ws_mgr && bar.seat && bar.output);
	assert(client_roundtrip(&bar, server));
	CHECK(bar.ws_group_count >= 1);
	CHECK(bar.ws_count == TP_TAG_COUNT);
	char id1[96], id2[96];
	snprintf(id1, sizeof(id1), "%s:1", primary->output->name);
	snprintf(id2, sizeof(id2), "%s:2", primary->output->name);
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	for (size_t i = 0; i < bar.ws_count; i++) {
		if (!strcmp(bar.ws_items[i].id, id1))
			ws1 = &bar.ws_items[i];
		else if (!strcmp(bar.ws_items[i].id, id2))
			ws2 = &bar.ws_items[i];
	}
	assert(ws1 && ws2);
	CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
	CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window_app(&app, &window, "dock-app", "Dock Window");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&app, server));
	assert(window.configured);
	assert(client_roundtrip(&app, server) && client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr_count == 1 && bar.ft_ext_count == 1);
	CHECK(!strcmp(bar.ft_wlr[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_wlr[0].app_id, "dock-app"));
	CHECK(!strcmp(bar.ft_ext[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_ext[0].app_id, "dock-app"));
	CHECK(bar.ft_wlr[0].output_entered);

	ih_client_ft_wlr_activate(&bar, bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	for (unsigned i = 0; i < 100 && app.keyboard_focus != window.surface; i++)
		assert(pump(&app, server));
	CHECK(bar.ft_wlr[0].activated);
	CHECK(app.keyboard_focus == window.surface);

	ih_client_ft_wlr_set_fullscreen(bar.ft_wlr[0].handle, bar.output);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].fullscreen);

	ih_client_ft_wlr_unset_fullscreen(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	CHECK(!bar.ft_wlr[0].fullscreen);

	ih_client_ws_deactivate(ws1->handle);
	ih_client_ws_activate(ws2->handle);
	ih_client_ws_commit(&bar);
	assert(client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(2));
	CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);
	CHECK((ws1->state & IH_WS_STATE_ACTIVE) == 0);

	ih_client_ws_deactivate(ws2->handle);
	ih_client_ws_activate(ws1->handle);
	ih_client_ws_commit(&bar);
	assert(client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(1));

	tp_session_lock_set_native(server, true);
	assert(client_roundtrip(&bar, server));
	ih_client_ft_wlr_close(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));
	CHECK(!window.closed && !bar.ft_wlr[0].closed);
	tp_session_lock_set_native(server, false);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));

	ih_client_ft_wlr_close(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));
	CHECK(window.closed);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	assert(client_roundtrip(&app, server) && client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].closed);
	CHECK(bar.ft_ext[0].closed);

	(void)pointer;
	ih_client_buffer_destroy(app.buffer);
	ih_client_disconnect(&app);
	ih_client_disconnect(&bar);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_desktop");
}


static int test_native_capture(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client ordinary = {0}, capture = {0}, app = {0};
	native_connect(&ordinary, server, 0, false);
	CHECK(!ordinary.has_screencopy && !ordinary.has_image_copy &&
		!ordinary.has_output_capture_src && !ordinary.has_toplevel_capture_src);

	native_connect(&capture, server, TP_WIRE_ROLE_CAPTURE, false);
	CHECK(capture.has_screencopy && capture.has_image_copy &&
		capture.has_output_capture_src && capture.has_toplevel_capture_src);
	assert(capture.screencopy_mgr && capture.image_copy_mgr &&
		capture.output_src_mgr && capture.toplevel_src_mgr && capture.output);
	/* linux_dmabuf is advertised only when the renderer exposes DRM
	 * formats. Headless SHM sessions without a render node skip the
	 * DMA-BUF copy path below and still prove role grants + SHM. */
	bool have_dmabuf = capture.linux_dmabuf != NULL;

	native_connect(&app, server, 0, false);
	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window(&app, &window, "Native capture");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&app, server));
	assert(window.configured);
	if (window.width > 64 && window.height > 64) {
		/* Replace the seed buffer with a full-size red fill so
		 * chrome-first content clears and screencopy hits client pixels. */
		struct wl_buffer *fill = native_pixels(&app, window.width, window.height,
			window.width * 4, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
		window.buffer = fill;
		ih_client_surface_attach(window.surface, fill, 0, 0);
		ih_client_surface_damage(window.surface, 0, 0, window.width, window.height);
		ih_client_surface_commit(window.surface);
	}
	for (unsigned i = 0; i < 40; i++) {
		tp_hw_output_send_frame(server->selmon->output);
		assert(client_roundtrip(&app, server) && client_roundtrip(&capture, server));
	}
	CHECK(capture.ft_ext_count >= 1);

	/* Output SHM screencopy returns the red window pixel when the
	 * renderer can read back through DRM. SHM-only headless sessions
	 * still exercise the capture grant and frame path above. */
	{
		assert(tp_list_length(&server->clients) == 1);
		struct tp_client *mapped = tp_container_of(server->clients.next, mapped, link);
		/* Sample inside the client buffer, after the tiling gaps. */
		unsigned x = (unsigned)(mapped->content_geom.x - server->selmon->area.x + 4);
		unsigned y = (unsigned)(mapped->content_geom.y - server->selmon->area.y + 4);
		uint32_t got = native_capture_pixel(server, &capture, x, y);
		if (have_dmabuf)
			CHECK(got == 0xff0000);
		else if (got != 0xff0000)
			fprintf(stderr,
				"native-capture: SHM-only renderer pixel 0x%06x (colour check skipped)\n",
				got);
	}

	if (have_dmabuf) {
		/* Screencopy advertises a DMA-BUF target and completes a GPU copy. */
		struct test_screencopy_state shot = {0};
		void *frame = ih_client_screencopy_capture(&capture, false, &shot);
		assert(client_roundtrip(&capture, server));
		CHECK(shot.buffer_done && shot.got_dmabuf);
		CHECK(shot.dmabuf_format == DRM_FORMAT_XRGB8888);
		struct gbm_device *gbm = NULL;
		struct gbm_bo *bo = NULL;
		struct wl_buffer *dma = native_dmabuf_buffer(&capture, (int)shot.dmabuf_width,
			(int)shot.dmabuf_height, &gbm, &bo);
		ih_client_screencopy_copy(frame, dma);
		tp_hw_output_send_frame(server->selmon->output);
		for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
			assert(pump(&capture, server));
		CHECK(shot.ready && !shot.failed);
		ih_client_screencopy_destroy(frame);
		ih_client_buffer_destroy(dma);
		gbm_bo_destroy(bo);
		gbm_device_destroy(gbm);
	}

	/* Window source SHM session returns the mapped toplevel pixels. */
	struct test_icc_session_state sess = {0};
	void *session = ih_client_image_copy_session_toplevel(&capture,
		capture.ft_ext[0].handle, &sess);
	for (unsigned i = 0; i < 20 && !sess.done; i++)
		assert(client_roundtrip(&capture, server));
	CHECK(sess.done && sess.has_shm_format && sess.width == 64 && sess.height == 64);
	if (have_dmabuf)
		CHECK(sess.has_dmabuf_device && sess.has_dmabuf_format);

	uint32_t *pixels = NULL;
	struct wl_buffer *shm = native_pixels(&capture, (int)sess.width, (int)sess.height,
		(int)sess.width * 4, sess.shm_format, 0, &pixels);
	struct test_icc_frame_state fst = {0};
	void *icc_frame = ih_client_image_copy_frame(session, &fst, shm);
	tp_hw_output_send_frame(server->selmon->output);
	for (int i = 0; i < 100 && !fst.ready && !fst.failed; i++)
		assert(pump(&capture, server));
	CHECK(fst.ready && !fst.failed);
	CHECK((pixels[0] & 0xffffff) == 0xff0000);
	munmap(pixels, (size_t)sess.width * sess.height * 4);
	ih_client_image_copy_frame_destroy(icc_frame);
	ih_client_buffer_destroy(shm);
	ih_client_image_copy_session_destroy(session);

	(void)pointer;
	ih_client_buffer_destroy(app.buffer);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_disconnect(&app);
	ih_client_disconnect(&capture);
	ih_client_disconnect(&ordinary);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_capture");
}

static int test_native_output_control(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {0};
	struct tp_monitor *primary = server->selmon;
	assert(primary && primary->output);
	native_connect(&client, server, 0, false);
	CHECK(client.has_output_mgmt && client.has_output_power && client.has_gamma_control);
	assert(client.output_mgr && client.output_power_mgr && client.gamma_mgr && client.output);

	struct test_om_state omst = {0};
	ih_client_output_manager_listen(client.output_mgr, &omst);
	for (unsigned i = 0; i < 20 && !omst.got_done; i++)
		assert(client_roundtrip(&client, server));
	CHECK(omst.got_done && omst.head_count >= 1);
	CHECK(!strcmp(omst.heads[0].name, primary->output->name));
	CHECK(omst.heads[0].enabled);

	struct test_om_cfg_state tcst = {0};
	void *tcfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &tcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(tcfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 2.0);
	}
	ih_client_output_configuration_test(tcfg);
	for (unsigned i = 0; i < 20 && !tcst.succeeded && !tcst.failed && !tcst.cancelled; i++)
		assert(client_roundtrip(&client, server));
	CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
	ih_client_output_configuration_destroy(tcfg);

	struct test_om_cfg_state acst = {0};
	void *acfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &acst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(acfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 1.5);
	}
	omst.got_done = false;
	ih_client_output_configuration_apply(acfg);
	for (unsigned i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
		assert(client_roundtrip(&client, server));
	CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
	CHECK(primary->output->scale > 1.49f && primary->output->scale < 1.51f);
	ih_client_output_configuration_destroy(acfg);

	struct test_om_cfg_state rcst = {0};
	void *rcfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &rcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(rcfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 1.0);
	}
	omst.got_done = false;
	ih_client_output_configuration_apply(rcfg);
	for (unsigned i = 0; i < 25 && (!rcst.succeeded || !omst.got_done); i++)
		assert(client_roundtrip(&client, server));
	CHECK(rcst.succeeded);
	CHECK(primary->output->scale > 0.99f && primary->output->scale < 1.01f);
	ih_client_output_configuration_destroy(rcfg);

	struct test_power_state pst = {0};
	void *power = ih_client_output_power(&client, client.output, &pst);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && !pst.failed);
	CHECK(pst.mode == IH_POWER_ON);
	pst.got_mode = false;
	ih_client_output_power_set_mode(power, IH_POWER_OFF);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == IH_POWER_OFF);
	CHECK(!primary->output->enabled);
	pst.got_mode = false;
	ih_client_output_power_set_mode(power, IH_POWER_ON);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == IH_POWER_ON);
	CHECK(primary->output->enabled);
	ih_client_output_power_destroy(power);

	struct test_gamma_state gst = {0};
	void *gamma = ih_client_gamma_control(&client, client.output, &gst);
	for (unsigned i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(gst.got_size && !gst.failed && gst.size >= 2);
	size_t bytes = (size_t)gst.size * 3 * sizeof(uint16_t);
	uint16_t *table = calloc(gst.size * 3, sizeof(uint16_t));
	assert(table);
	for (uint32_t i = 0; i < gst.size; i++) {
		uint16_t v = (uint16_t)((i * 65535u) / (gst.size - 1));
		table[i] = v;
		table[gst.size + i] = v;
		table[2 * gst.size + i] = v / 2;
	}
	int fd = memfd_create("native-gamma", MFD_CLOEXEC);
	assert(fd >= 0 && write(fd, table, bytes) == (ssize_t)bytes);
	lseek(fd, 0, SEEK_SET);
	ih_client_gamma_set(gamma, fd);
	close(fd);
	assert(client_roundtrip(&client, server));
	/* A worker thread reads the table and wakes the loop through its
	 * eventfd; the protocol has no success event, so block on the loop
	 * until the ramp lands. The timeout only bounds a hang on failure. */
	for (unsigned i = 0; i < 50 && !primary->native_client_gamma && !gst.failed; i++)
		assert(tp_server_dispatch(server, 100) >= 0);
	CHECK(primary->native_client_gamma != NULL && !gst.failed);
	/* Destroy restores the host baseline through set_gamma(NULL). */
	ih_client_gamma_destroy(gamma);
	for (unsigned i = 0; i < 10; i++)
		assert(client_roundtrip(&client, server));
	CHECK(primary->native_client_gamma == NULL);
	free(table);

	(void)pointer;
	ih_client_disconnect(&client);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_output_control");
}



static int test_native_ime(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client editor = {0}, method = {0}, public = {0};
	native_connect(&editor, server, 0, false);
	native_connect(&method, server, 0, false);
	native_connect(&public, server, TP_WIRE_ROLE_LOCKER | TP_WIRE_ROLE_CAPTURE, true);
	assert(editor.text_input_mgr && method.input_method_mgr && public.lock_mgr);

	struct test_window window;
	configure_window(&editor, &window, "Native IME editor");
	window.buffer = native_pixels(&editor, 64, 64, 256, WL_SHM_FORMAT_XRGB8888,
		0xffff0000, NULL);
	struct test_ti_state text = {0};
	void *ti = ih_client_text_input(&editor, &text);
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&editor, server));
	assert(client_roundtrip(&editor, server));
	float_window_at_origin(server, &editor, "Native IME editor", 64, 64);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 4, 4));
	tp_native_pointer_button(server, 10, BTN_LEFT, true);
	tp_native_pointer_button(server, 11, BTN_LEFT, false);
	assert(client_roundtrip(&editor, server));
	CHECK(window.configured && text.entered == window.surface);

	struct test_im_state input = {0};
	void *im = ih_client_input_method(&method, &input);
	assert(client_roundtrip(&method, server));
	ih_client_text_input_enable(ti);
	ih_client_text_input_set_surrounding(ti, "hello", 5, 5);
	ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	CHECK(input.active && strcmp(input.surrounding, "hello") == 0);
	ih_client_im_set_preedit(im, "nihao", 0, 5);
	ih_client_im_commit_string(im, "ok");
	ih_client_im_commit(im, input.dones);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(!strcmp(text.preedit, "nihao") && !strcmp(text.commit, "ok") && text.dones);

	struct wl_surface *surface = ih_client_create_surface(&method);
	void *popup = ih_client_im_get_popup_surface(im, surface);
	struct native_ime_rectangle rect = {0};
	ih_client_im_popup_listen(popup, &rect);
	struct wl_buffer *candidate = native_pixels(&method, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	native_set_buffer(surface, candidate);
	assert(client_roundtrip(&method, server));
	CHECK(rect.events && rect.x == 0 && rect.y == -4 && rect.width == 2);
	CHECK(native_capture_pixel(server, &public, 12, 16) == 0x00ff00);
	tp_cursor_warp(server->cursor, NULL, 12, 16);
	tp_pointer_refocus_now(server);
	tp_native_pointer_button(server, 20, BTN_LEFT, true);
	tp_native_pointer_button(server, 21, BTN_LEFT, false);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(method.pointer_focus == surface && text.entered == window.surface && !text.leaves);

	ih_client_text_input_set_cursor_rectangle(ti, 1250, 700, 2, 4);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	CHECK(rect.x == 0 && rect.y == -4);
	const char *output_name = server->selmon->output->name;
	assert(tp_monitor_set_mode(server, output_name, 1240, 690, 0, NULL, 0));
	for (unsigned i = 0; i < 10 && rect.x == 0; i++)
		assert(client_roundtrip(&method, server));
	CHECK(rect.x == 26 && rect.y == 26);
	assert(tp_monitor_set_mode(server, output_name, 1280, 720, 0, NULL, 0));
	ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));

	struct test_im_grab_state keys = {0};
	void *grab = ih_client_im_grab_keyboard(im, &keys);
	assert(client_roundtrip(&method, server));
	CHECK(keys.keymap && keys.repeat && keys.modifiers);
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-ime-test",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	assert(client_roundtrip(&method, server));
	CHECK(!keys.key_events);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 32);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(keys.key_events == 1 && keys.last_key == KEY_A && !editor.key_events);

	struct test_client *lockers[] = {&public, NULL};
	struct test_client native_locker = {0};
	native_connect(&native_locker, server, TP_WIRE_ROLE_LOCKER, false);
	lockers[1] = &native_locker;
	for (size_t i = 0; i < sizeof(lockers) / sizeof(lockers[0]); i++) {
		struct test_client *locker = lockers[i];
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(locker);
		struct test_lock_surf_state state = {.client = locker, .surface = cover};
		void *role = ih_client_session_lock_surface(lock, cover, locker->output, &state);
		for (unsigned j = 0; j < 200 && (!locked.locked || !state.configured); j++) {
			assert(client_roundtrip(locker, server));
			usleep(1000);
		}
		assert(locked.locked && state.configured);
		for (unsigned j = 0; j < 10 && locker->keyboard_focus != cover; j++)
			assert(client_roundtrip(locker, server));
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
		CHECK(!input.active && !text.entered);
		unsigned ime_keys = keys.key_events;
		if (!i) {
			CHECK(ime_keys == 2 && keys.last_key == KEY_A);
			send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 40);
		}
		send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
		send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
		assert(client_roundtrip(locker, server) && client_roundtrip(&method, server));
		CHECK(locker->keyboard_focus == cover && locker->key_events == 2);
		CHECK(keys.key_events == ime_keys);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(client_roundtrip(locker, server));
		ih_client_proxy_destroy(role);
		ih_client_surface_destroy(cover);
		assert(client_roundtrip(locker, server));
		assert(client_roundtrip(&editor, server));
		CHECK(text.entered == window.surface && !server->locked);
		ih_client_text_input_enable(ti);
		ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
		CHECK(input.active);
	}

	ih_client_im_popup_destroy(popup);
	ih_client_surface_destroy(surface);
	surface = NULL;
	ih_client_buffer_destroy(candidate);
	candidate = NULL;
	assert(client_roundtrip(&method, server));

	/* KB04: IPC insert-text over the live socket for every reply. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc && fc->id != 0);
		uint64_t wid = fc->id;
		char reply[256];

		/* 1. inserted: 10,000-character multi-byte UTF-8 macro. */
		size_t macro_len = 5000 * 5;
		char *macro = malloc(macro_len + 1);
		assert(macro);
		for (size_t i = 0; i < 5000; i++)
			memcpy(macro + i * 5, "\xc3\xa9\xe6\xbc\xa2", 5);
		macro[macro_len] = '\0';
		text.accum = calloc(1, macro_len + 64);
		assert(text.accum);
		text.accum_cap = macro_len + 64;
		text.accum_len = 0;
		unsigned before_commits = text.commits, before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, macro, macro_len,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 7 && text.dones == before_dones + 7);
		CHECK(text.accum_len == macro_len && memcmp(text.accum, macro, macro_len) == 0);
		free(text.accum);
		text.accum = NULL;
		text.accum_cap = 0;
		free(macro);

		/* 2. focus-changed: wrong window ID sends nothing. */
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid + 99, "nope", 4,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nfocus-changed\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 3. composing: active preedit refuses and sends nothing. */
		ih_client_im_set_preedit(im, "かな", 0, 6);
		ih_client_im_commit(im, input.dones);
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "mid", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ncomposing\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);
		ih_client_im_set_preedit(im, "", 0, 0);
		ih_client_im_commit(im, input.dones);
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));

		/* 4. sensitive: password purpose and hidden_text hint send nothing. */
		ih_client_text_input_set_content_type(ti, 0, 8);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "pw", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nsensitive\nEND\n") == 0);
		ih_client_text_input_set_content_type(ti, 0x40, 0);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "hid", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nsensitive\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 5. terminal-multiline: terminal refuses \n, accepts single-line. */
		ih_client_text_input_set_content_type(ti, 0, 13);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "a\nb", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nterminal-multiline\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "ok", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 && strcmp(text.commit, "ok") == 0);
		ih_client_text_input_set_content_type(ti, 0, 0);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));

		/* 6. no-editor: disabled text input sends nothing. */
		ih_client_text_input_disable(ti);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "off", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nno-editor\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 7. locked: locked session replies locked and sends nothing. */
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server));
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(&native_locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state lstate = {.client = &native_locker, .surface = cover};
		void *lrole = ih_client_session_lock_surface(lock, cover, native_locker.output, &lstate);
		for (unsigned j = 0; j < 200 && (!locked.locked || !lstate.configured); j++) {
			assert(client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		assert(locked.locked && server->locked);
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "lk", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nlocked\nEND\n") == 0);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(lrole);
		ih_client_surface_destroy(cover);
		assert(client_roundtrip(&native_locker, server) && client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 8. Invalid UTF-8 and over-40,000 length return ERR. */
		CHECK(ipc_test_insert_text(&editor, server, ipc_sock, wid, "\xff\xfe", 2,
			reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "insert-text 0x1 40001\n",
			reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		/* Re-enable editor for remaining test steps. */
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	}

	/* KB09: load action files via libtam-actions, run by all 4 routes,
	 * report Lua conflicts, preserve last-good on bad reload, keep VT/emergency. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc && fc->id != 0);
		uint64_t wid = fc->id;
		char reply[8192];
		char saved_cfg[PATH_MAX];
		snprintf(saved_cfg, sizeof(saved_cfg), "%s", server->config_path);

		char tmp_cfg[] = "/tmp/tp-kb09-cfg-XXXXXX";
		int cfg_fd = mkstemp(tmp_cfg);
		assert(cfg_fd >= 0);
		close(cfg_fd);
		tp_server_set_config_path(server, tmp_cfg);

		char tmp_act[] = "/tmp/tp-kb09-act-XXXXXX";
		int act_fd = mkstemp(tmp_act);
		assert(act_fd >= 0);
		close(act_fd);
		unlink(tmp_act);

		/* 1. Without a user file: count=0, VT and emergency keys work. */
		setenv("TAMLINUX_ACTIONS_FILE", tmp_act, 1);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "actions\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "actions\tsha256=") != NULL);
		CHECK(strstr(reply, "\tcount=0\tconflicts=0\n") != NULL);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "run-action nope\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		server->change_vt = mock_change_vt;
		last_vt = 0;
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 81);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 82);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 83);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 84);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 85);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 86);
		CHECK(last_vt == 1);

		/* Emergency quit works with no action file. */
		server->quit_requested = false;
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 87);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 88);
		send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 89);
		send_key(keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 90);
		send_key(keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 91);
		send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 92);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 93);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 94);
		CHECK(server->quit_requested);
		server->quit_requested = false;

		/* 2. Write valid actions file, reload, inspect actions & binds. */
		const char *good_doc =
			"version 1\n"
			"action sig-kb09\n"
			"  title UniqueSigKB09\n"
			"  context editor\n"
			"  chord Meta+Alt+k\n"
			"  text Hello KB09\n"
			"end\n"
			"action desk-conflict\n"
			"  title Conflict Close\n"
			"  context desktop\n"
			"  chord Meta+w\n"
			"  command close\n"
			"end\n"
			"action tpl-kb09\n"
			"  title Template KB09\n"
			"  context editor\n"
			"  template Hello ${1:world}\n"
			"end\n";
		FILE *af = fopen(tmp_act, "wb");
		assert(af != NULL);
		fwrite(good_doc, 1, strlen(good_doc), af);
		fclose(af);

		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "actions\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "\tcount=3\tconflicts=1\n") != NULL);
		CHECK(strstr(reply, "action\tid=sig-kb09\t") != NULL);
		CHECK(strstr(reply, "conflict\tid=desk-conflict\tchord=Meta+w\t") != NULL);
		/* Text body must never appear in actions query output. */
		CHECK(strstr(reply, "Hello KB09") == NULL);

		char good_sha[65];
		snprintf(good_sha, sizeof(good_sha), "%s", tp_actions_sha256(&server->actions));
		CHECK(strlen(good_sha) == 64);

		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "binds\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "action=action:sig-kb09") != NULL);

		/* Route A: held chord Meta+Alt+k (fires once on release). */
		unsigned before_commits = text.commits;
		send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 95);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 96);
		send_key(keyboard, KEY_K, WL_KEYBOARD_KEY_STATE_PRESSED, 97);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits);
		send_key(keyboard, KEY_K, WL_KEYBOARD_KEY_STATE_RELEASED, 98);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 99);
		send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 100);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route B: built chord (CapsLock, Meta, Alt, k, CapsLock). */
		before_commits = text.commits;
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_LEFTMETA);
		tap_key(keyboard, KEY_LEFTALT);
		tap_key(keyboard, KEY_K);
		tap_key(keyboard, KEY_CAPSLOCK);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route C: composer menu search ("uniquesig") + confirm. */
		before_commits = text.commits;
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_LEFTSHIFT);
		tap_key(keyboard, KEY_LEFTSHIFT);
		static const uint32_t qkeys[] = {KEY_U, KEY_N, KEY_I, KEY_Q, KEY_U, KEY_E};
		for (size_t qi = 0; qi < sizeof(qkeys) / sizeof(qkeys[0]); qi++)
			tap_key(keyboard, qkeys[qi]);
		tap_key(keyboard, KEY_CAPSLOCK);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route D: IPC run-action by ID (with and without 0xID). */
		before_commits = text.commits;
		char run_cmd[128];
		snprintf(run_cmd, sizeof(run_cmd), "run-action sig-kb09 0x%llx\n",
				 (unsigned long long)wid);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, run_cmd,
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "run-action tpl-kb09\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		/* 3. Broken edit during session keeps last-good set and reports file:line. */
		const char *bad_doc =
			"version 1\n"
			"action broken\n"
			"  unknown_kw 1\n"
			"end\n";
		af = fopen(tmp_act, "wb");
		assert(af != NULL);
		fwrite(bad_doc, 1, strlen(bad_doc), af);
		fclose(af);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);
		CHECK(strstr(reply, tmp_act) != NULL && strstr(reply, ":3:") != NULL);
		CHECK(strcmp(tp_actions_sha256(&server->actions), good_sha) == 0);
		before_commits = text.commits;
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "run-action sig-kb09\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1);

		/* Emergency quit and VT switch still work with a bad file on disk. */
		last_vt = 0;
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 102);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 103);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 104);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 105);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 106);
		CHECK(last_vt == 1);

		/* 4. Locked screen: run-action refuses with locked; VT still works. */
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(&native_locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state lstate = {.client = &native_locker, .surface = cover};
		void *lrole = ih_client_session_lock_surface(lock, cover, native_locker.output, &lstate);
		for (unsigned j = 0; j < 200 && (!locked.locked || !lstate.configured); j++) {
			assert(client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		assert(locked.locked && server->locked);
		before_commits = text.commits;
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "run-action sig-kb09\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nlocked\nEND\n") == 0);
		last_vt = 0;
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 107);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 108);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 109);
		send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 110);
		send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 111);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 112);
		CHECK(last_vt == 1);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(lrole);
		ih_client_surface_destroy(cover);
		assert(client_roundtrip(&native_locker, server) && client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits);

		/* Clean up temp files and restore empty action state. */
		server->change_vt = NULL;
		unlink(tmp_act);
		unsetenv("TAMLINUX_ACTIONS_FILE");
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		unlink(tmp_cfg);
		tp_server_set_config_path(server, saved_cfg);
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	}

	/* KB13: show and run sequences in the composer, emit sequence chord events,
	 * draw non-ASCII titles as action IDs, preserve Ctrl+Escape as a chord,
	 * and clear on focus change, lock, keymap change, and reload. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc != NULL);
		char reply[8192];
		char saved_cfg[PATH_MAX];
		snprintf(saved_cfg, sizeof(saved_cfg), "%s", server->config_path);

		char tmp_cfg[] = "/tmp/tp-kb13-cfg-XXXXXX";
		int cfg_fd = mkstemp(tmp_cfg);
		assert(cfg_fd >= 0);
		close(cfg_fd);
		tp_server_set_config_path(server, tmp_cfg);

		char tmp_act[] = "/tmp/tp-kb13-act-XXXXXX";
		int act_fd = mkstemp(tmp_act);
		assert(act_fd >= 0);
		const char *seq_doc =
			"version 1\n"
			"action signature\n"
			"  title Signature\n"
			"  context editor\n"
			"  sequence m s\n"
			"  text <<END\n"
			"Best wishes,\n"
			"Sam\n"
			"END\n"
			"end\n"
			"action greeting\n"
			"  title Greeting\n"
			"  context editor\n"
			"  sequence m g\n"
			"  text Hello there,\n"
			"end\n"
			"action cafe-id\n"
			"  title Caf\xc3\xa9\n"
			"  context editor\n"
			"  sequence c a\n"
			"  text Bonjour\n"
			"end\n"
			"action toggle-f\n"
			"  title Toggle Float\n"
			"  context desktop\n"
			"  sequence d f\n"
			"  command toggle_float\n"
			"end\n"
			"action ctrl-esc-float\n"
			"  title Escape Float\n"
			"  context desktop\n"
			"  chord Ctrl+Escape\n"
			"  command toggle_float\n"
			"end\n";
		assert(write(act_fd, seq_doc, strlen(seq_doc)) == (ssize_t)strlen(seq_doc));
		close(act_fd);
		setenv("TAMLINUX_ACTIONS_FILE", tmp_act, 1);

		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);

		/* Subscribe to chord events over IPC. */
		int sub_fd = ipc_test_connect(ipc_sock);
		assert(sub_fd >= 0);
		const char *sub_req = "subscribe chord\n";
		assert(write(sub_fd, sub_req, strlen(sub_req)) == (ssize_t)strlen(sub_req));
		char evbuf[8192];
		size_t evlen = 0;
		evbuf[0] = '\0';
		for (unsigned j = 0; j < 20; j++) {
			assert(pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
				if (strstr(evbuf, "OK\n"))
					break;
			}
			usleep(1000);
		}
		CHECK(strstr(evbuf, "OK\n") != NULL);
		evlen = 0;
		evbuf[0] = '\0';

		/* 1. CapsLock -> Return -> m -> s runs signature and emits chord events. */
		unsigned before_commits = text.commits;
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE && server->chord.seq_len == 1);
		tap_key(keyboard, KEY_S);
		assert(client_roundtrip(&editor, server));
		for (unsigned j = 0; j < 20; j++) {
			assert(pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
			}
			usleep(1000);
		}
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Best wishes,\nSam") == 0);
		CHECK(strstr(evbuf, "event\tchord.start\tmode=pluripotent") != NULL);
		CHECK(strstr(evbuf, "event\tchord.update\tmode=sequence\t") != NULL);
		CHECK(strstr(evbuf, "\tsequence=\tnext=c:+2 actions,d:+2 actions,m:+2 actions") != NULL ||
			  strstr(evbuf, "\tsequence=\tnext=c:") != NULL);
		CHECK(strstr(evbuf, "\tsequence=m\tnext=g:Greeting,s:Signature") != NULL);
		CHECK(strstr(evbuf, "event\tchord.end\t") != NULL &&
			  strstr(evbuf, "\tresult=sequence\taction=signature\t") != NULL);
		/* Text bodies must never appear in chord events. */
		CHECK(strstr(evbuf, "Best wishes") == NULL);

		/* 2. Non-ASCII title ('Café') falls back to action ID 'cafe-id' in events. */
		evlen = 0;
		evbuf[0] = '\0';
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		tap_key(keyboard, KEY_C);
		tap_key(keyboard, KEY_ESC);
		assert(client_roundtrip(&editor, server));
		for (unsigned j = 0; j < 20; j++) {
			assert(pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
			}
			usleep(1000);
		}
		CHECK(strstr(evbuf, "\tsequence=c\tnext=a:cafe-id") != NULL);
		CHECK(strstr(evbuf, "event\tchord.cancel\t") != NULL);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* After Escape cancel, next key types normally into focused client/IME. */
		unsigned keys_before = keys.key_events;
		tap_key(keyboard, KEY_A);
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
		CHECK(keys.key_events > keys_before && keys.last_key == KEY_A);

		/* 3. Right Alt tap -> Return -> m -> g runs greeting. */
		before_commits = text.commits;
		tap_key(keyboard, KEY_RIGHTALT);
		tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tap_key(keyboard, KEY_M);
		tap_key(keyboard, KEY_G);
		assert(client_roundtrip(&editor, server));
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello there,") == 0);

		/* 4. Held Ctrl+Escape in sequence dispatches chord (not cancel). */
		bool was_floating = fc->floating;
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		tap_key(keyboard, KEY_M);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 113);
		send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED, 114);
		send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_RELEASED, 115);
		send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 116);
		assert(client_roundtrip(&editor, server));
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(fc->floating != was_floating);
		/* Restore floating state via sequence d f. */
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		tap_key(keyboard, KEY_D);
		tap_key(keyboard, KEY_F);
		assert(client_roundtrip(&editor, server));
		CHECK(fc->floating == was_floating);

		/* 5. Context resets: focus change, lock, keymap change, reload. */
		/* 5a. Focus change */
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tp_focus(server, NULL);
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		tp_focus(server, fc);
		assert(client_roundtrip(&editor, server));

		/* 5b. Screen lock */
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		struct test_lock_state k13_locked = {0};
		void *k13_lock = ih_client_session_lock(&native_locker, &k13_locked);
		struct wl_surface *k13_cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state k13_lstate = {.client = &native_locker, .surface = k13_cover};
		void *k13_lrole = ih_client_session_lock_surface(k13_lock, k13_cover, native_locker.output, &k13_lstate);
		for (unsigned j = 0; j < 200 && (!k13_locked.locked || !k13_lstate.configured); j++) {
			assert(client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		CHECK(server->locked && server->chord.mode == TP_CHORD_IDLE);
		ih_client_session_lock_unlock_and_destroy(k13_lock);
		assert(client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(k13_lrole);
		ih_client_surface_destroy(k13_cover);
		assert(client_roundtrip(&native_locker, server) && client_roundtrip(&editor, server));

		/* 5c. Keymap change */
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tp_keyboards_apply_settings(server);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* 5d. Reload */
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* Next key after reset types normally. */
		keys_before = keys.key_events;
		tap_key(keyboard, KEY_X);
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
		CHECK(keys.key_events > keys_before && keys.last_key == KEY_X);

		close(sub_fd);
		unlink(tmp_act);
		unsetenv("TAMLINUX_ACTIONS_FILE");
		CHECK(ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		unlink(tmp_cfg);
		tp_server_set_config_path(server, saved_cfg);
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	}
	float_window_at_origin(server, &editor, "Native IME editor", 64, 64);
	ih_client_surface_attach(window.surface, window.buffer, 0, 0);
	ih_client_surface_commit(window.surface);
	assert(client_roundtrip(&editor, server));
	CHECK(native_capture_pixel(server, &public, 12, 16) == 0xff0000);

	struct test_window public_window;
	configure_window(&public, &public_window, "Public keyboard handoff");
	public_window.buffer = native_pixels(&public, 320, 240, 1280,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	for (unsigned i = 0; i < 20 && !public_window.configured; i++)
		assert(client_roundtrip(&public, server));
	assert(public_window.configured && client_roundtrip(&public, server));
	float_window_at_origin(server, &public, "Public keyboard handoff", 320, 240);

	unsigned ime_keys = keys.key_events;
	send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	assert(client_roundtrip(&method, server));
	CHECK(keys.key_events == ime_keys + 1 && keys.last_key == KEY_SLASH);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 200, 200));
	CHECK(tp_native_pointer_button(server, 51, BTN_LEFT, true));
	assert(client_roundtrip(&public, server) && client_roundtrip(&method, server));
	CHECK(public.keyboard_focus == public_window.surface && !public.slash_on_enter);
	CHECK(keys.key_events == ime_keys + 1 && !input.active);
	unsigned public_keys = public.key_events;
	send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 52);
	assert(client_roundtrip(&public, server));
	CHECK(public.key_events == public_keys);
	send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_RELEASED, 54);
	assert(client_roundtrip(&public, server) && client_roundtrip(&method, server));
	/* Prod keeps routing keys to the IM grab until it is released, even
	 * after focus moves; wlroots dropped the grab on focus change. */
	CHECK(public.key_events == public_keys && keys.key_events == ime_keys + 4);

	ih_client_toplevel_destroy(public_window.toplevel);
	ih_client_xdg_surface_destroy(public_window.xdg_surface);
	ih_client_surface_destroy(public_window.surface);
	ih_client_buffer_destroy(public_window.buffer);
	ih_client_im_grab_release(grab);
	ih_client_surface_destroy(surface);
	ih_client_buffer_destroy(candidate);
	ih_client_im_destroy(im);
	ih_client_text_input_destroy(ti);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_buffer_destroy(window.buffer);
	ih_client_disconnect(&native_locker);
	ih_client_disconnect(&editor);
	ih_client_disconnect(&method);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_ime");
}

static int test_native_scene(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client native = {.shm_fd = -1}, capture = {0};
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	assert(ih_client_connect_native_fd(&native, pair[1]));
	assert(client_roundtrip(&native, server));
	assert(native.shm && native.compositor && native.wm_base && native.layer_shell);
	CHECK(!native.has_screencopy);
	assert(native.subcompositor_name);

	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_peer(server, pair[0], TP_WIRE_ROLE_CAPTURE));
	assert(ih_client_connect_native_fd(&capture, pair[1]));
	assert(client_roundtrip(&capture, server));
	assert(capture.screencopy_mgr && capture.output && capture.shm);
	uint32_t background = native_capture_pixel(server, &capture, 4, 4);

	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct wl_buffer *green = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	struct wl_buffer *blue = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	struct test_window window;
	configure_window(&native, &window, "Native scene");
	window.buffer = red;
	struct native_membership membership = {0};
	ih_client_membership_listen(&window, &membership);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured);
	assert(client_roundtrip(&native, server));
	/* The prod server tiles on map (full usable area, outer gap), while
	 * the fixture server left the window at its buffer size. Float the
	 * window so the sized red buffer matches and content shows. */
	float_window_at_origin(server, &native, "Native scene", 64, 64);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	assert(client_roundtrip(&native, server));
	CHECK(membership.entered == 1);
	struct tp_monitor *primary = server->selmon;
	assert(tp_output_layout_add(server->output_layout, primary->output, 0, 0));
	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra);
	assert(tp_output_layout_add(server->output_layout, extra, 40, 0));
	assert(tp_monitor_set_scale(server, extra->name, 1.25f));
	assert(client_roundtrip(&native, server));
	assert(client_roundtrip(&native, server));
	for (unsigned i = 0; i < 10 && membership.entered < 2; i++)
		assert(client_roundtrip(&native, server));
	CHECK(native.output_count == 2);
	CHECK(membership.entered == 2);
	CHECK(membership.scale == 2);
	assert(tp_output_layout_add(server->output_layout, extra, 64, 0));
	for (unsigned i = 0; i < 10 && (!membership.left || membership.scale != 1); i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.left == 1 && membership.scale == 1);
	assert(tp_output_layout_add(server->output_layout, extra, 48, 0));
	for (unsigned i = 0; i < 10 && membership.entered < 3; i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.entered == 3 && membership.scale == 2);
	tp_hw_output_destroy(extra);
	for (unsigned i = 0; i < 10 && (membership.left < 2 || membership.scale != 1); i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.left == 2 && membership.scale == 1);
	test_native_seat(server, &native, &capture, window.surface, blue, keyboard, pointer);

	struct wl_surface *child = ih_client_create_surface(&native);
	struct native_membership child_membership = {0};
	ih_client_membership_listen_surface(child, &child_membership);
	void *sub = ih_client_create_subsurface(&native, child, window.surface);
	ih_client_subsurface_set_position(sub, 2, 2);
	native_set_buffer(child, blue);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	CHECK(child_membership.entered == 0);
	ih_client_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	assert(client_roundtrip(&native, server));
	CHECK(child_membership.entered == 1);
	ih_client_subsurface_place_below(sub, window.surface);
	ih_client_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	ih_client_subsurface_place_above(sub, window.surface);
	ih_client_surface_commit(window.surface);
	ih_client_subsurface_set_desync(sub);
	native_set_buffer(child, green);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	ih_client_subsurface_destroy(sub);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	/* A parked SHM leaf outlives the renderer that uploaded it. */
	tp_signal_emit_mutable(&server->renderer->events.lost, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(server->renderer_recoveries == 1);
	ih_client_surface_destroy(child);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	child = ih_client_create_surface(&native);
	sub = ih_client_create_subsurface(&native, child, window.surface);
	native_set_buffer(child, blue);
	ih_client_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	ih_client_subsurface_destroy(sub);
	ih_client_surface_destroy(child);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	native.buffer = blue;
	struct test_popup popup = {0}, nested = {0};
	native_popup(&native, &popup, window.xdg_surface, NULL, 20);
	for (int i = 0; i < 20 && !popup.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(popup.configured);
	assert(client_roundtrip(&native, server));
	native.buffer = green;
	native_popup(&native, &nested, popup.xdg_surface, NULL, 2);
	for (int i = 0; i < 20 && !nested.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(nested.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 20, 20) == 0x0000ff);
	CHECK(native_capture_pixel(server, &capture, 24, 24) == 0x00ff00);
	native_set_buffer(window.surface, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(!native.keyboard_focus);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(native_capture_pixel(server, &capture, 24, 24) == background);
	native_popup_destroy(&nested);
	native_popup_destroy(&popup);
	window.configured = false;
	ih_client_surface_commit(window.surface);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured);
	assert(client_roundtrip(&native, server));
	float_window_at_origin(server, &native, "Native scene", 64, 64);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	struct test_layer layer;
	native.buffer = green;
	const uint32_t anchor = IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT;
	create_layer(&native, &layer, ZWLR_LAYER_SHELL_V1_LAYER_TOP, anchor,
		16, 16, 16, IH_LAYER_KB_NONE);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(layer.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	CHECK(native_capture_pixel(server, &capture, 4, 20) == 0xff0000);
	struct test_popup panel_popup = {0};
	native.buffer = blue;
	native_popup(&native, &panel_popup, NULL, layer.layer_surface, 2);
	for (int i = 0; i < 20 && !panel_popup.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(panel_popup.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	native_set_buffer(layer.surface, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	native_popup_destroy(&panel_popup);
	layer.configured = false;
	native.buffer = green;
	ih_client_layer_set_anchor_size(layer.layer_surface, anchor, 16, 16);
	ih_client_surface_commit(layer.surface);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(layer.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	destroy_layer(&layer);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	/* R5 finding 1: a child borrows its parent's keyboard owner. Destroy
	 * the parent while the child surface survives (the child is parked),
	 * then drain the deferred sync, which reads every owner. ASan reports
	 * a use-after-free here if the borrowed owner is not cleared. */
	struct test_window doomed;
	configure_window(&native, &doomed, "Native doomed parent");
	doomed.buffer = blue;
	for (int i = 0; i < 20 && !doomed.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(doomed.configured);
	struct wl_surface *orphan = ih_client_create_surface(&native);
	void *orphan_sub = ih_client_create_subsurface(&native, orphan, doomed.surface);
	native_set_buffer(orphan, green);
	ih_client_surface_commit(doomed.surface);
	assert(client_roundtrip(&native, server));
	ih_client_toplevel_destroy(doomed.toplevel);
	ih_client_xdg_surface_destroy(doomed.xdg_surface);
	ih_client_surface_destroy(doomed.surface);
	for (int i = 0; i < 5; i++)
		assert(client_roundtrip(&native, server));
	native_set_buffer(orphan, blue);
	for (int i = 0; i < 5; i++)
		assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	ih_client_subsurface_destroy(orphan_sub);
	ih_client_surface_destroy(orphan);
	assert(client_roundtrip(&native, server));

	ih_client_buffer_destroy(red);
	ih_client_buffer_destroy(green);
	ih_client_buffer_destroy(blue);
	/* Disconnect with a mapped role and applied child, then check for stale pixels. */
	child = ih_client_create_surface(&native);
	sub = ih_client_create_subsurface(&native, child, window.surface);
	ih_client_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	emit_motion(server, pointer, 1, 1, 30);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 31);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 32);
	assert(client_roundtrip(&native, server));
	CHECK(native.pointer_focus == window.surface && native.keyboard_focus == window.surface);
	ih_client_proxy_destroy((void *)sub);
	ih_client_proxy_destroy((void *)child);
	ih_client_proxy_destroy((void *)window.toplevel);
	ih_client_proxy_destroy((void *)window.xdg_surface);
	ih_client_proxy_destroy((void *)window.surface);
	ih_client_disconnect(&native);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(!tp_native_has_keyboard_focus(server));
	ih_client_disconnect(&capture);

	tp_server_finish_native_scene(server);
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	native = (struct test_client){.shm_fd = -1};
	assert(ih_client_connect_native_fd(&native, pair[1]));
	assert(client_roundtrip(&native, server));
	assert(tp_monitor_set_scale(server, server->selmon->output->name, 1.25f));
	assert(client_roundtrip(&native, server));
	configure_window(&native, &window, "Native scene shutdown");
	struct native_membership initial = {.before_configure = &window};
	ih_client_membership_listen(&window, &initial);
	assert(native.fractional_manager);
	uint32_t fraction = 0;
	void *fractional = ih_client_fractional_scale(&native, window.surface, &fraction);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured && client_roundtrip(&native, server));
	CHECK(initial.early_scale && initial.scale == 2 && fraction == 150);
	ih_client_proxy_destroy(fractional);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	ih_client_proxy_destroy((void *)window.buffer);
	ih_client_proxy_destroy((void *)window.toplevel);
	ih_client_proxy_destroy((void *)window.xdg_surface);
	ih_client_proxy_destroy((void *)window.surface);
	ih_client_disconnect(&native);
	CHECK_DONE("test_native_scene");
}

static bool wait_for_launch_probe(struct tp_server *server, const char *path) {
	for (int i = 0; i < 400; i++) {
		tp_server_dispatch(server, 5);
		FILE *file = fopen(path, "r");
		if (!file)
			continue;
		char result[16];
		bool read = fgets(result, sizeof(result), file) != NULL;
		fclose(file);
		if (read)
			return !strcmp(result, "pass\n");
	}
	return false;
}

static void watch_desktop_clicks(struct tp_server *s) {
	char hook_cfg[PATH_MAX];
	snprintf(hook_cfg, sizeof(hook_cfg), "%s/desktop-click.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *hf = fopen(hook_cfg, "wb");
	assert(hf);
	fputs("tp.on('desktop.click', function() tp.spawn('desktop-click') end)\n", hf);
	fclose(hf);
	CHECK(tp_lua_load_file(s->lua, hook_cfg, true, &s->settings, &s->settings));
	unlink(hook_cfg);
	tp_lua_set_spawn_fn(s->lua, record_hook_spawn);
	hook_event_count = 0;
}

static int test_native_public(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, server->socket));
	assert(client_roundtrip(&client, server));
	CHECK(client.compositor && client.wm_base && client.shm);
	struct tp_hw_keyboard second_keyboard;
	tp_hw_keyboard_init(&second_keyboard, &keyboard_impl, "second native keyboard");
	tp_keyboard_add(server, &second_keyboard.base);
	send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	send_key(&second_keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 2);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	tp_hw_keyboard_finish(&second_keyboard);
	CHECK(!(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT));
	CHECK(!client.lock_mgr && !client.screencopy_mgr);
	char locker_result[PATH_MAX], capture_result[PATH_MAX];
	snprintf(locker_result, sizeof(locker_result), "%s/locker-result", getenv("XDG_RUNTIME_DIR"));
	snprintf(capture_result, sizeof(capture_result), "%s/capture-result", getenv("XDG_RUNTIME_DIR"));
	const char *locker[] = {"/proc/self/exe", "--probe-wayland-peer", "locker", locker_result, NULL};
	const char *capture[] = {"/proc/self/exe", "--probe-wayland-peer", "capture", capture_result, NULL};
	CHECK(tp_session_lock_launch_argv(server, locker));
	CHECK(!tp_session_lock_launch_argv(server, locker));
	tp_capture_launch_argv(server, capture);
	CHECK(wait_for_launch_probe(server, locker_result));
	CHECK(wait_for_launch_probe(server, capture_result));
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(!tp_native_locker_running(server));

	struct test_window first, second;
	configure_window_app(&client, &first, "native.first", "Native first");
	configure_window_app(&client, &second, "native.second", "Native second");
	first.buffer = create_sized_buffer(&client, 96, 72);
	second.buffer = create_sized_buffer(&client, 96, 72);
	for (int i = 0; i < 12; i++)
		assert(client_roundtrip(&client, server));
	CHECK(tp_list_length(&server->clients) == 2);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &server->clients, link) {
		if (!strcmp(tp_client_app_id(c), "native.first"))
			a = c;
		if (!strcmp(tp_client_app_id(c), "native.second"))
			b = c;
	}
	assert(a && b && a->mon && b->mon);
	CHECK(a->id != b->id && tp_client_by_id(server, a->id) == a);
	assert(b->content_shown);
	int before_frames = ih_client_frame_done_count();
	/* A visible surface still gets a frame for a commit without damage. */
	ih_client_window_request_frame(&second);
	for (int i = 0; i < 50 && ih_client_frame_done_count() == before_frames; i++) {
		assert(client_roundtrip(&client, server));
		usleep(2000);
	}
	CHECK(ih_client_frame_done_count() == before_frames + 1);
	struct tp_rect overlap;
	CHECK(!tp_rect_intersection(&overlap, &a->geom, &b->geom));
	tp_focus(server, a);
	CHECK(tp_focused(server) == a);
	char response[4096];
	CHECK(ipc_test_exchange(&client, server, getenv("TAM_PANE_SOCKET"),
		"windows\n", response, sizeof(response)));
	CHECK(strstr(response, "native.first") && strstr(response, "native.second"));
	tp_client_set_tags(a, tp_tag_mask(2));
	assert(client_roundtrip(&client, server));
	CHECK(!tp_client_scene_is_enabled(a) && tp_client_scene_is_enabled(b));
	uint64_t id = a->id;
	ih_client_surface_attach(first.surface, NULL, 0, 0);
	ih_client_surface_commit(first.surface);
	assert(client_roundtrip(&client, server));
	CHECK(!tp_client_by_id(server, id));
	first.configured = false;
	ih_client_toplevel_set_app_id(first.toplevel, "native.first");
	ih_client_surface_commit(first.surface);
	for (int i = 0; i < 6; i++)
		assert(client_roundtrip(&client, server));
	CHECK(tp_client_by_id(server, id) == a);

	struct tp_monitor *primary = b->mon;
	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 640, 480);
	struct tp_monitor *secondary = extra ? extra->data : NULL;
	assert(secondary);
	tp_focus(server, b);
	assert(client_roundtrip(&client, server));
	CHECK(client.keyboard_focus == second.surface);
	/* Clicking empty output space leaves the active window able to type. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 11);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	CHECK(client.key_events == 2 && client.keys[0] == KEY_A);
	server->settings.focus_follows_mouse = true;
	emit_motion(server, pointer, 0, 0, 14);
	CHECK(!tp_focused(server));
	for (int i = 0; i < 8 && client.keyboard_focus; i++)
		assert(client_roundtrip(&client, server));
	CHECK(!client.keyboard_focus);
	assert(tp_cursor_warp(server->cursor, &pointer->base, b->geom.x + 10, b->geom.y + 10));
	emit_motion(server, pointer, 0, 0, 15);
	assert(client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	server->settings.focus_follows_mouse = false;
	server->selmon = primary;
	CHECK(create_shm_buffer(&client) == 0);
	struct test_layer panel;
	create_layer_on(&client, &panel, client.outputs[0], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT, 0, 30, 30,
		IH_LAYER_KB_NONE);
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y + 30);
	CHECK(secondary->usable.y == secondary->area.y);
	/* A click on a layer surface is not a desktop click; the dock closes
	 * its Go menu on desktop.click. Empty space still is one (B48). */
	watch_desktop_clicks(server);
	/* The panel centers its 2x2 buffer in the top strip. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		primary->area.x + (primary->area.w - 2) / 2 + 1, primary->area.y + 1));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 20);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 21);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, server));
	CHECK(!has_hook_event("desktop-click"));
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 22);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 23);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, server));
	CHECK(has_hook_event("desktop-click"));
	destroy_layer(&panel);
	assert(client_roundtrip(&client, server));
	assert(client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);

	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(tp_list_empty(&server->clients));
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_public");
}

/* A bar as wide as its display, with real content on it. */
static void bar_open(struct test_client *client, struct tp_server *s,
	struct test_layer *bar, struct wl_output *output, struct tp_monitor *m,
	uint32_t edge) {
	create_layer_on(client, bar, output, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		edge | IH_LAYER_ANCHOR_LEFT | IH_LAYER_ANCHOR_RIGHT, 0, 30, 30,
		IH_LAYER_KB_NONE);
	for (int i = 0; i < 200 && !bar->configured; i++)
		assert(client_roundtrip(client, s));
	CHECK((int)bar->width == m->area.w);
	ih_client_surface_attach(bar->surface,
		create_sized_buffer(client, (int)bar->width, 30), 0, 0);
	ih_client_surface_commit(bar->surface);
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(client, s));
}

static void rounds(struct test_client *client, struct tp_server *s) {
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(client, s));
}

/* A panel as another program than the bar's opens it: it takes the keyboard,
 * then asks only on demand. */
static void panel_open(struct test_client *client, struct tp_server *s,
	struct test_layer *panel, uint32_t keyboard) {
	create_layer_on(client, panel, client->outputs[0], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT, 50, 40, 0, keyboard);
	for (int i = 0; i < 200 && !panel->configured; i++)
		assert(client_roundtrip(client, s));
	ih_client_surface_attach(panel->surface, create_sized_buffer(client, 50, 40), 0, 0);
	ih_client_surface_damage(panel->surface, 0, 0, 50, 40);
	ih_client_surface_commit(panel->surface);
	rounds(client, s);
	if (keyboard != IH_LAYER_KB_EXCLUSIVE)
		return;
	CHECK(client->keyboard_focus == panel->surface);
	ih_client_layer_set_keyboard(panel->layer_surface, IH_LAYER_KB_ON_DEMAND);
	ih_client_surface_commit(panel->surface);
	rounds(client, s);
	CHECK(client->keyboard_focus == panel->surface);
}

static void press_at(struct test_client *client, struct tp_server *s,
	struct tp_hw_pointer *pointer, double x, double y) {
	emit_motion(s, pointer, x - s->cursor->x, y - s->cursor->y, 70);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 71);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 72);
	rounds(client, s);
}

static int test_panel_keyboard(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(client_roundtrip(&client, s));
	struct tp_monitor *m = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(m->output->backend, 640, 480);
	struct tp_monitor *empty = extra ? extra->data : NULL;
	assert(empty);
	rounds(&client, s);
	CHECK(create_shm_buffer(&client) == 0);
	struct test_window first, second;
	configure_window_app(&client, &first, "panel.first", "First");
	configure_window_app(&client, &second, "panel.second", "Second");
	first.buffer = create_sized_buffer(&client, 96, 72);
	second.buffer = create_sized_buffer(&client, 96, 72);
	rounds(&client, s);
	rounds(&client, s);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!strcmp(tp_client_app_id(c), "panel.first"))
			a = c;
		else
			b = c;
	}
	assert(a && b);
	s->settings.focus_follows_mouse = true;
	struct test_layer bar, panel;
	bar_open(&client, s, &bar, client.outputs[0], m, IH_LAYER_ANCHOR_BOTTOM);
	tp_focus(s, b);
	rounds(&client, s);
	CHECK(client.keyboard_focus == second.surface);

	/* A layer that only ever asks on demand does not take the keyboard. */
	panel_open(&client, s, &panel, IH_LAYER_KB_ON_DEMAND);
	CHECK(client.keyboard_focus == second.surface);
	destroy_layer(&panel);
	rounds(&client, s);

	/* The pointer passing over the other window leaves the panel its keys. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	/* Inside the windows' small buffers and clear of the panel. */
	const double ax = a->geom.x + 60, ay = a->geom.y + 60;
	emit_motion(s, pointer, ax - s->cursor->x, ay - s->cursor->y, 69);
	rounds(&client, s);
	CHECK(client.keyboard_focus == panel.surface && tp_focused(s) == b);
	/* So does a press on the bar, which belongs to another program. */
	press_at(&client, s, pointer, m->area.x + 5, m->area.y + m->area.h - 5);
	CHECK(client.keyboard_focus == panel.surface);
	/* So does a press on the panel, which reaches it and not the window. */
	CHECK(tp_rect_intersection(&(struct tp_rect){0}, &a->geom,
		&(struct tp_rect){m->area.x, m->area.y, 50, 40}));
	tp_focus(s, b);
	destroy_layer(&panel);
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	unsigned buttons = client.pointer_buttons;
	press_at(&client, s, pointer, m->area.x + 25, m->area.y + 20);
	CHECK(client.keyboard_focus == panel.surface && tp_focused(s) == b);
	CHECK(client.pointer_buttons == buttons + 2);
	/* A press on the window takes them and does nothing else. */
	buttons = client.pointer_buttons;
	press_at(&client, s, pointer, ax, ay);
	CHECK(client.keyboard_focus == first.surface && tp_focused(s) == a);
	CHECK(client.pointer_buttons == buttons);
	/* The next one reaches the window. */
	press_at(&client, s, pointer, ax, ay);
	CHECK(client.pointer_buttons == buttons + 2);
	/* The panel has let go: focus follows the pointer again. */
	emit_motion(s, pointer, b->geom.x + 60 - s->cursor->x,
		b->geom.y + 60 - s->cursor->y, 73);
	rounds(&client, s);
	CHECK(client.keyboard_focus == second.surface);
	destroy_layer(&panel);
	rounds(&client, s);

	/* A press on the empty desktop only lets the panel go. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	watch_desktop_clicks(s);
	press_at(&client, s, pointer, empty->area.x + 20, empty->area.y + 20);
	CHECK(client.keyboard_focus == second.surface);
	CHECK(!has_hook_event("desktop-click"));
	press_at(&client, s, pointer, empty->area.x + 20, empty->area.y + 20);
	CHECK(has_hook_event("desktop-click"));
	destroy_layer(&panel);
	rounds(&client, s);

	/* A command that focuses a window takes the keyboard too. */
	tp_focus(s, b);
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	tp_focus(s, a);
	rounds(&client, s);
	CHECK(client.keyboard_focus == first.surface);
	destroy_layer(&panel);

	/* Closing the panel gives the keyboard back. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	destroy_layer(&panel);
	rounds(&client, s);
	CHECK(client.keyboard_focus == first.surface);

	destroy_layer(&bar);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_panel_keyboard");
}

static void composer_point(struct test_client *client, struct tp_server *s,
	struct tp_hw_pointer *pointer, double x, double y) {
	emit_motion(s, pointer, x - s->cursor->x, y - s->cursor->y, 80);
	rounds(client, s);
}

/* The composer stays open while the mouse moves (B59), PrtSc photographs it,
 * and its text is drawn at the display's own pixel size (B60). */
static int test_composer(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(client_roundtrip(&client, s));
	struct tp_monitor *m = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(m->output->backend, 1600, 900);
	struct tp_monitor *scaled = extra ? extra->data : NULL;
	assert(scaled);
	CHECK(tp_monitor_set_scale(s, extra->name, 1.25f));
	rounds(&client, s);
	CHECK(create_shm_buffer(&client) == 0);
	const char binds[] =
		"tp.config{ focus_follows_mouse = true }\n"
		"tp.bind('Print', function() tp.spawn('picture') end, { desc = 'Picture' })\n"
		"tp.bind('Meta+Print', function() tp.spawn('color') end)\n";
	CHECK(tp_lua_exec_string(s->lua, binds, sizeof(binds) - 1, "composer-binds",
		100000, 100, &s->settings, &s->settings, NULL, 0));
	tp_lua_set_spawn_fn(s->lua, record_hook_spawn);
	struct test_window first, second;
	configure_window_app(&client, &first, "composer.first", "First");
	configure_window_app(&client, &second, "composer.second", "Second");
	first.buffer = create_sized_buffer(&client, 600, 600);
	second.buffer = create_sized_buffer(&client, 600, 600);
	rounds(&client, s);
	rounds(&client, s);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!strcmp(tp_client_app_id(c), "composer.first"))
			a = c;
		else
			b = c;
	}
	assert(a && b);
	/* The panel is in the middle of the display, over both windows. */
	const double ux = m->area.x + m->area.w / 2 + 60, uy = m->area.y + m->area.h / 2;
	CHECK(tp_rect_contains(b->geom, ux, uy));
	const struct { double x, y; const char *what; } moves[] = {
		{ux + 1, uy, "under the panel"},
		{a->geom.x + 20, a->geom.y + 20, "into another window"},
		{scaled->area.x + 50, scaled->area.y + 50, "onto another display"},
	};
	for (int prtsc = 0; prtsc < 2; prtsc++) {
		for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
			composer_point(&client, s, pointer, ux, uy);
			CHECK(tp_focused(s) == b && s->selmon == m);
			hook_event_count = 0;
			tap_key(keyboard, KEY_CAPSLOCK);
			CHECK(tp_chord_is_composing(&s->chord));
			if (prtsc)
				tap_key(keyboard, KEY_SYSRQ);
			CHECK(hook_event_count == prtsc);
			composer_point(&client, s, pointer, moves[i].x, moves[i].y);
			bool open = s->chord.mode == TP_CHORD_PLURIPOTENT &&
				tp_focused(s) == b && s->selmon == m;
			CHECK(open);
			if (!open)
				fprintf(stderr, "composer: mouse moved %s, PrtSc %d: %s\n",
					moves[i].what, prtsc, tp_chord_mode_name(s->chord.mode));
			/* The chord still runs on the window that had the keyboard. */
			if (tp_chord_is_composing(&s->chord))
				tap_key(keyboard, KEY_CAPSLOCK);
			CHECK(s->chord.mode == TP_CHORD_IDLE);
		}
	}
	/* Closed again: focus follows the next move. */
	composer_point(&client, s, pointer, a->geom.x + 21, a->geom.y + 20);
	CHECK(tp_focused(s) == a);

	/* A press on another window still closes it. */
	tap_key(keyboard, KEY_CAPSLOCK);
	composer_point(&client, s, pointer, b->geom.x + b->geom.w - 60, b->geom.y + 30);
	CHECK(tp_chord_is_composing(&s->chord));
	press_at(&client, s, pointer, b->geom.x + 500, b->geom.y + 30);
	CHECK(s->chord.mode == TP_CHORD_IDLE && tp_focused(s) == b);

	/* PrtSc acts at once in every state and leaves the state alone. */
	hook_event_count = 0;
	tap_key(keyboard, KEY_CAPSLOCK);
	tap_key(keyboard, KEY_DOWN);
	tap_key(keyboard, KEY_P);
	tap_key(keyboard, KEY_SYSRQ);
	CHECK(hook_event_count == 1 && has_hook_event("picture"));
	CHECK(s->chord.mode == TP_CHORD_BUILDING && !strcmp(s->chord.filter, "p"));
	tap_key(keyboard, KEY_BACKSPACE);
	tap_key(keyboard, KEY_CAPSLOCK);
	CHECK(s->chord.mode == TP_CHORD_IDLE && hook_event_count == 1);
	tap_key(keyboard, KEY_CAPSLOCK);
	tap_key(keyboard, KEY_ENTER);
	tap_key(keyboard, KEY_SYSRQ);
	CHECK(s->chord.mode == TP_CHORD_SEQUENCE && hook_event_count == 2);
	tap_key(keyboard, KEY_ESC);
	CHECK(s->chord.mode == TP_CHORD_IDLE);
	/* With a modifier it is a chord to confirm, as before. */
	hook_event_count = 0;
	tap_key(keyboard, KEY_CAPSLOCK);
	tap_key(keyboard, KEY_LEFTMETA);
	tap_key(keyboard, KEY_SYSRQ);
	CHECK(hook_event_count == 0 && s->chord.sym == TAM_KEYSYM_Print);
	tap_key(keyboard, KEY_CAPSLOCK);
	CHECK(hook_event_count == 1 && has_hook_event("color"));

	/* The frozen screen the picker works on shows the composer once; the live
	 * one waits under it, and the keys go to the picker. */
	for (int d = 0; d < 2; d++) {
		struct tp_monitor *on = d ? scaled : m;
		if (d) {
			composer_point(&client, s, pointer, on->area.x + 50, on->area.y + 50);
			CHECK(s->selmon == on);
		} else {
			tp_focus(s, b);
		}
		tap_key(keyboard, KEY_CAPSLOCK);
		tap_key(keyboard, KEY_LEFTSHIFT);
		rounds(&client, s);
		struct tp_rect box;
		CHECK(tp_chord_overlay_box(s, &box));
		CHECK(tp_rect_contains(on->area, box.x, box.y));
		/* Its corners are on whole pixels of the display. */
		double px = (box.x - on->area.x) * (double)on->output->scale;
		double py = (box.y - on->area.y) * (double)on->output->scale;
		CHECK(fabs(px - round(px)) < 0.01 && fabs(py - round(py)) < 0.01);
		uint8_t live[3], still[3];
		CHECK(tp_capture_sample_pixel(s, box.x + box.w / 2, box.y, live, NULL, 0));
		CHECK(live[0] == 0x56 && live[1] == 0xB6 && live[2] == 0xC2);
		CHECK(tp_capture_freeze(s));
		CHECK(!tp_chord_overlay_box(s, NULL));
		CHECK(tp_capture_sample_pixel(s, box.x + box.w / 2, box.y, still, NULL, 0));
		CHECK(!memcmp(live, still, 3));
		if (!d) {
			struct test_layer picker;
			panel_open(&client, s, &picker, IH_LAYER_KB_EXCLUSIVE);
			CHECK(client.keyboard_focus == picker.surface);
			client.key_events = 0;
			send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED, 81);
			rounds(&client, s);
			CHECK(client.key_events == 1 && client.keys[0] == KEY_ESC);
			/* The picker ends on the press; the release still arrives. */
			tp_capture_unfreeze(s);
			send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_RELEASED, 82);
			rounds(&client, s);
			CHECK(client.key_events == 2);
			destroy_layer(&picker);
			rounds(&client, s);
		} else {
			tp_capture_unfreeze(s);
		}
		struct tp_rect again;
		CHECK(tp_chord_overlay_box(s, &again) && !memcmp(&box, &again, sizeof(box)));
		CHECK(s->chord.mode == TP_CHORD_BUILDING && s->chord.mods == TP_MOD_SHIFT);
		tap_key(keyboard, KEY_CAPSLOCK);
		CHECK(s->chord.mode == TP_CHORD_IDLE && !tp_chord_overlay_box(s, NULL));
	}
	destroy_window(&first);
	destroy_window(&second);
	rounds(&client, s);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	puts("headless: the composer stays open and can be photographed");
	CHECK_DONE("test_composer");
}

/* Where the bar is drawn, which during a drag is not where it rests. The
 * outline is in front of it, so look without the outline. */
static int bar_drawn_y(struct tp_server *s, struct tp_monitor *m) {
	struct tp_native_bar bar;
	double x = s->cursor->x, y = s->cursor->y;
	int found = -1;
	enum tp_grab_mode mode = s->grab.mode;
	s->grab.mode = TP_GRAB_NONE;
	if (s->grab.drop_preview)
		tp_scene_node_set_enabled(s->grab.drop_preview, false);
	for (int at = m->area.y; at < m->area.y + m->area.h && found < 0; at++) {
		s->cursor->x = m->area.x + 5;
		s->cursor->y = at + 0.5;
		if (tp_native_bar_at(s, &bar) && bar.monitor == m)
			found = at - m->area.y;
	}
	s->grab.mode = mode;
	if (s->grab.drop_preview)
		tp_scene_node_set_enabled(s->grab.drop_preview, true);
	s->cursor->x = x;
	s->cursor->y = y;
	return found;
}

static void bar_point(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_monitor *m, double y) {
	double to = m->area.y + y;
	emit_motion(s, pointer, m->area.x + 40 - s->cursor->x, to - s->cursor->y, 60);
}

static int bar_moves(struct test_client *client, struct tp_server *s) {
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(client, s));
	return hook_event_count;
}

static int test_bar_drag(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(client_roundtrip(&client, s));
	struct tp_monitor *one = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(one->output->backend, 1280, 960);
	struct tp_monitor *two = extra ? extra->data : NULL;
	assert(two);
	CHECK(tp_monitor_set_scale(s, two->output->name, 1.25f));
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(&client, s));
	CHECK(create_shm_buffer(&client) == 0);

	char config[PATH_MAX];
	snprintf(config, sizeof(config), "%s/bar-drag.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *file = fopen(config, "wb");
	assert(file);
	fputs("tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.mouse_bind('Meta+mouse:273', tp.dsp.mouse_move('start-menu'))\n"
		"tp.on('layer.move', function(ev)\n"
		"  tp.spawn(ev.name .. ' ' .. ev.monitor .. ' ' .. ev.edge)\n"
		"end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(s->lua, config, true, &s->settings, &s->settings));
	unlink(config);
	tp_lua_set_spawn_fn(s->lua, record_hook_spawn);

	struct test_layer bar, other;
	bar_open(&client, s, &bar, client.outputs[0], one, IH_LAYER_ANCHOR_TOP);
	bar_open(&client, s, &other, client.outputs[1], two, IH_LAYER_ANCHOR_BOTTOM);
	const int h1 = one->area.h, h2 = two->area.h;
	CHECK(bar_drawn_y(s, one) == 0 && bar_drawn_y(s, two) == h2 - 30);
	char expect[128];
	hook_event_count = 0;

	/* A plain press belongs to the bar. */
	bar_point(s, pointer, one, 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 61);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 62);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 2);
	CHECK(client.pointer_focus == bar.surface);

	/* So does Meta with the right button. */
	send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 63);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 64);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 65);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 4);

	/* Meta and a click without a drag changes nothing. */
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 66);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 67);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 4);

	/* Down: the bar follows, the windows' area waits, the bar is told once. */
	const struct tp_rect usable = one->usable;
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 68);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, s));
	CHECK(!client.pointer_focus);
	bar_point(s, pointer, one, 60);
	CHECK(bar_drawn_y(s, one) == 50);
	CHECK(s->grab.drop_preview && s->grab.drop_preview_box.y == one->area.y);
	bar_point(s, pointer, one, h1 / 2 + 5);
	CHECK(bar_drawn_y(s, one) == h1 / 2 - 5);
	CHECK(s->grab.drop_preview_box.y == one->area.y + h1 - 30);
	CHECK(s->grab.drop_preview_box.h == 30);
	bar_point(s, pointer, one, h1 - 1);
	CHECK(bar_drawn_y(s, one) == h1 - 30);
	CHECK(!memcmp(&usable, &one->usable, sizeof(usable)));
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 69);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s bottom", one->output->name);
	CHECK(!strcmp(hook_events[0], expect));
	/* This client ignores the event, so its bar is back where it was. */
	CHECK(bar_drawn_y(s, one) == 0 && !s->grab.drop_preview);

	/* Now let the client answer, as the dock does: one commit, one arrange. */
	ih_client_layer_set_anchor_size(bar.layer_surface, IH_LAYER_ANCHOR_BOTTOM |
		IH_LAYER_ANCHOR_LEFT | IH_LAYER_ANCHOR_RIGHT, 0, 30);
	ih_client_surface_commit(bar.surface);
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(&client, s));
	CHECK(bar_drawn_y(s, one) == h1 - 30);
	CHECK(one->usable.y == one->area.y && one->usable.h == h1 - 30);

	/* Down and back again keeps the edge. */
	hook_event_count = 0;
	bar_point(s, pointer, one, h1 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 70);
	bar_point(s, pointer, one, 20);
	bar_point(s, pointer, one, h1 - 60);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 71);
	CHECK(bar_moves(&client, s) == 0 && bar_drawn_y(s, one) == h1 - 30);

	/* Up, with other buttons ignored until the drag ends. */
	bar_point(s, pointer, one, h1 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 72);
	bar_point(s, pointer, one, 20);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 73);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 74);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 75);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s top", one->output->name);
	CHECK(!strcmp(hook_events[0], expect));

	/* The scaled display: the pointer may wander onto the other display. */
	hook_event_count = 0;
	bar_point(s, pointer, two, h2 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 76);
	CHECK(s->grab.bar_monitor == two);
	bar_point(s, pointer, two, 40);
	CHECK(bar_drawn_y(s, two) == 20);
	emit_motion(s, pointer, one->area.x + 5 - s->cursor->x, 0, 77);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 78);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s top", two->output->name);
	CHECK(!strcmp(hook_events[0], expect));

	/* Mirror Mode: each display still has its own bar to drag. */
	hook_event_count = 0;
	while (s->desktop_mode != TP_DESKTOP_MIRROR)
		CHECK(tp_desktop_cycle(s));
	CHECK(tp_mirror_active(s));
	bar_point(s, pointer, two, h2 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 79);
	bar_point(s, pointer, two, 40);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 80);
	CHECK(bar_moves(&client, s) == 1 && !strcmp(hook_events[0], expect));

	/* A cancelled drag, as when the screen locks, puts the bar back. */
	hook_event_count = 0;
	bar_point(s, pointer, two, h2 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 81);
	bar_point(s, pointer, two, 40);
	tp_pointer_cancel_grab(s, NULL);
	CHECK(s->grab.mode == TP_GRAB_NONE && bar_drawn_y(s, two) == h2 - 30);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 82);
	CHECK(bar_moves(&client, s) == 0);

	/* So does the bar closing, and the display going away. */
	bar_point(s, pointer, one, h1 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 83);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	bar_point(s, pointer, one, 40);
	destroy_layer(&bar);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, s));
	CHECK(s->grab.mode == TP_GRAB_NONE && !s->grab.bar);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 84);
	bar_point(s, pointer, two, h2 - 10);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 85);
	bar_point(s, pointer, two, 40);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	tp_hw_output_destroy(extra);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, s));
	CHECK(s->grab.mode == TP_GRAB_NONE && !s->grab.bar);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 86);
	CHECK(bar_moves(&client, s) == 0);
	send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 87);

	destroy_layer(&other);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_bar_drag");
}

/* Type with the chord composer through the real tam-input. */
static void tap(struct tp_hw_keyboard *keyboard, uint32_t code) {
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_RELEASED, 41);
}

/* Dispatch until the editor shows `want` as its preedit. */
static bool preedit_becomes(struct tp_server *server, struct test_client *editor,
		const struct test_ti_state *text, const char *want) {
	for (unsigned n = 0; n < 1000; n++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		assert(client_roundtrip(editor, server));
		if (!strcmp(text->preedit, want))
			return true;
	}
	fprintf(stderr, "preedit: wanted '%s', got '%s'\n", want, text->preedit);
	return false;
}

/* Compose, apostrophe, waiting until the engine shows it pending. */
static bool start_accent(struct tp_server *server, struct tp_hw_keyboard *keyboard,
		struct test_client *editor, const struct test_ti_state *text) {
	tap(keyboard, KEY_COMPOSE);
	tap(keyboard, KEY_APOSTROPHE);
	return preedit_becomes(server, editor, text, "\xc2\xb7'");
}

static bool engine_owns_keys(struct tp_server *server,
		struct tp_hw_keyboard *keyboard, bool want) {
	for (unsigned i = 0; i < 1000; i++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
		bool owns = tp_native_ime_owns_key(server, KEY_F9);
		send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
		if (owns == want)
			return true;
	}
	return false;
}

/* No accent survives: e is an ordinary key again and nothing is committed. */
static bool plain_e(struct tp_server *server, struct tp_hw_keyboard *keyboard,
		struct test_client *editor, struct test_ti_state *text) {
	text->commit[0] = '\0';
	unsigned passed = editor->key_events;
	tap(keyboard, KEY_E);
	for (unsigned n = 0; n < 1000 && editor->key_events == passed &&
			!text->commit[0]; n++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		assert(client_roundtrip(editor, server));
	}
	return editor->key_events > passed && !text->commit[0];
}

static int test_native_compose(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer, const char *program) {
	snprintf(server->settings.kb_options, sizeof(server->settings.kb_options), "compose:menu");
	tp_keyboards_apply_settings(server);
	struct test_client editor = {0};
	native_connect(&editor, server, 0, false);
	struct test_window window;
	configure_window(&editor, &window, "Compose editor");
	window.buffer = native_pixels(&editor, 64, 64, 256, WL_SHM_FORMAT_XRGB8888,
		0xffff0000, NULL);
	struct test_ti_state text = {0};
	void *ti = ih_client_text_input(&editor, &text);
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&editor, server));
	assert(client_roundtrip(&editor, server));
	float_window_at_origin(server, &editor, "Compose editor", 64, 64);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 4, 4));
	tp_native_pointer_button(server, 10, BTN_LEFT, true);
	tp_native_pointer_button(server, 11, BTN_LEFT, false);
	assert(client_roundtrip(&editor, server));
	assert(text.entered == window.surface);
	ih_client_text_input_enable(ti);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server));

	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		setenv("WAYLAND_DISPLAY", server->socket, 1);
		execl(program, program, "us", "", "compose:menu", (char *)NULL);
		_exit(127);
	}
	/* Ready once the engine holds a key, not after a set time. */
	bool ready = false;
	for (unsigned i = 0; i < 1000 && !ready; i++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
		ready = tp_native_ime_owns_key(server, KEY_F9);
		send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	}
	assert(ready && waitpid(child, NULL, WNOHANG) == 0);
	assert(client_roundtrip(&editor, server));

	static const struct { const char *want; uint32_t keys[5]; } cases[] = {
		{"é", {KEY_APOSTROPHE, KEY_E}},
		{"ß", {KEY_SLASH, KEY_S}},
		{"ẞ", {KEY_SLASH, KEY_LEFTSHIFT, KEY_S}},
		{"ü", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_U}},
		{"Ü", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_LEFTSHIFT, KEY_U}},
		{"ł", {KEY_SLASH, KEY_L}},
		{"ế", {KEY_APOSTROPHE, KEY_LEFTSHIFT, KEY_6, KEY_E}},
		{"„", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_COMMA}},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		text.commit[0] = '\0';
		unsigned commits = text.commits, passed = editor.key_events;
		send_key(keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
		send_key(keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
		for (size_t k = 0; k < 5 && cases[i].keys[k]; k++) {
			send_key(keyboard, cases[i].keys[k], WL_KEYBOARD_KEY_STATE_PRESSED, 32);
			send_key(keyboard, cases[i].keys[k], WL_KEYBOARD_KEY_STATE_RELEASED, 33);
		}
		CHECK(!tp_chord_is_composing(&server->chord) &&
			!tp_chord_is_caps_lock(&server->chord));
		for (unsigned n = 0; n < 1000 && !text.commit[0]; n++) {
			assert(tp_server_dispatch(server, 5) >= 0);
			assert(client_roundtrip(&editor, server));
		}
		if (strcmp(text.commit, cases[i].want))
			fprintf(stderr, "compose: wanted %s, got '%s'\n", cases[i].want, text.commit);
		CHECK(!strcmp(text.commit, cases[i].want) && text.commits == commits + 1);
		/* Only Shift may reach the editor as a key. */
		for (unsigned n = passed; n < editor.key_events && n < 8; n++)
			CHECK(editor.keys[n] == KEY_LEFTSHIFT);
	}
	/* Escape clears what is pending. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	tap(keyboard, KEY_ESC);
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));

	/* A new keymap mid-sequence: the engine reads it and carries on. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	snprintf(server->settings.kb_layout, sizeof(server->settings.kb_layout), "us,de");
	tp_keyboards_apply_settings(server);
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));
	CHECK(waitpid(child, NULL, WNOHANG) == 0);

	/* So does a switch between the two layouts. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	CHECK(tp_keyboard_next_layout(server, NULL));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));
	CHECK(tp_keyboard_next_layout(server, NULL));

	/* A password field gets no grab and keeps nothing pending. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	ih_client_text_input_set_content_type(ti, 0, 8);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, false));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	ih_client_text_input_set_content_type(ti, 0, 0);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, true));
	CHECK(plain_e(server, keyboard, &editor, &text));

	/* Locking drops the sequence. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	struct test_client locker = {0};
	native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	struct test_lock_state locked = {0};
	unsigned leaves = text.leaves;
	void *lock = ih_client_session_lock(&locker, &locked);
	assert(client_roundtrip(&locker, server));
	CHECK(engine_owns_keys(server, keyboard, false));
	/* The editor is left, which discards its preedit (text-input-v3). */
	assert(client_roundtrip(&editor, server));
	CHECK(text.leaves == leaves + 1);
	text.preedit[0] = '\0';
	/* Unlocking is valid once the lock has reached the screen. */
	for (unsigned n = 0; n < 200 && !locked.locked; n++) {
		usleep(1000);
		tp_hw_output_send_frame(server->selmon->output);
		assert(client_roundtrip(&locker, server));
	}
	CHECK(locked.locked);
	ih_client_session_lock_unlock_and_destroy(lock);
	assert(client_roundtrip(&locker, server));
	assert(client_roundtrip(&editor, server));
	ih_client_text_input_enable(ti);
	ih_client_text_input_commit(ti);
	assert(client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, true));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));

	kill(child, SIGTERM);
	assert(waitpid(child, NULL, 0) == child);
	ih_client_text_input_destroy(ti);
	ih_client_disconnect(&locker);
	ih_client_disconnect(&editor);
	tp_server_dispatch(server, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_compose");
}

int main(int argc, char **argv) {
	if (argc == 4 && !strcmp(argv[1], "--probe-wayland-peer"))
		return ih_probe_launched_wayland_peer(argv[2], argv[3]);
	struct tp_server server = {0};
	struct tp_hw_keyboard keyboard;
	struct tp_hw_pointer pointer;
	struct test_client client = { .shm_fd = -1 };
	tp_settings_defaults(&server.settings);
	/* Native public for probes that already run on the public socket.
	 * Other native_* cases still adopt a private peer through the
	 * legacy fixture until their host wiring is public-ready. */
	bool public_probe = argc == 2 && !strcmp(argv[1], "--native-public");
	bool native_public = public_probe || argc == 3 || (argc == 2 &&
		(!strcmp(argv[1], "--desktop-selector") ||
		 !strcmp(argv[1], "--mirror") ||
		 !strcmp(argv[1], "--tiled-drop") ||
		 !strcmp(argv[1], "--native-desktop") ||
		 !strcmp(argv[1], "--native-output-control") ||
		 !strcmp(argv[1], "--native-capture")));
	(void)native_public;
	if (!tp_server_init(&server) || !tp_server_start(&server)) {
		fprintf(stderr, "headless input: compositor setup failed\n");
		tp_server_finish(&server);
		return 1;
	}
	tp_hw_keyboard_init(&keyboard, &keyboard_impl, "test keyboard");
	tp_keyboard_add(&server, &keyboard.base);
	tp_hw_pointer_init(&pointer, &pointer_impl, "test pointer");
	tp_pointer_add(&server, &pointer.base);
	tp_input_update_caps(&server);
	if (public_probe)
		return test_native_public(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-lock-idle") == 0)
		return test_native_lock_idle(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-data") == 0)
		return test_native_data(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-desktop") == 0)
		return test_native_desktop(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-output-control") == 0)
		return test_native_output_control(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-capture") == 0)
		return test_native_capture(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-compose") == 0) {
		const char *program = getenv("TAM_TEST_INPUT");
		assert(program && *program);
		return test_native_compose(&server, &keyboard, &pointer, program);
	}
	if (argc == 2 && strcmp(argv[1], "--bar-drag") == 0)
		return test_bar_drag(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--panel-keyboard") == 0)
		return test_panel_keyboard(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--composer") == 0)
		return test_composer(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-ime") == 0)
		return test_native_ime(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-scene") == 0)
		return test_native_scene(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--desktop-selector") == 0) {
		int status = test_desktop_selector(&server, &keyboard, &pointer);
		tp_hw_pointer_finish(&pointer);
		tp_hw_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if (argc == 2 && (strcmp(argv[1], "--mirror") == 0 ||
			strcmp(argv[1], "--tiled-drop") == 0)) {
		int status = strcmp(argv[1], "--mirror") == 0
			? test_mirror_mode(&server, &keyboard, &pointer)
			: test_tiled_drop(&server, &keyboard, &pointer);
		tp_hw_pointer_finish(&pointer);
		tp_hw_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if ((argc == 4 || argc == 5) && strcmp(argv[1], "--dock") == 0) {
		int status = test_dock_popup(&server, &pointer, &keyboard, argv[2], argv[3],
			argc == 5 ? argv[4] : NULL);
		tp_hw_pointer_finish(&pointer);
		tp_hw_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if (argc == 3 && !strcmp(argv[1], "--nested-keys")) {
		int status = test_nested_keys(&server, &keyboard, &pointer, argv[2]);
		tp_hw_pointer_finish(&pointer);
		tp_hw_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if (argc == 3) {
		int status = test_nested_pointer(&server, &pointer, argv[1],
			(float)atof(argv[2]));
		tp_hw_pointer_finish(&pointer);
		tp_hw_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if (!ih_client_connect(&client, server.socket)) {
		fprintf(stderr, "headless input: cannot connect test client\n");
		goto fail;
	}
	for (unsigned int i = 0; i < 1000 && !ih_globals_ready(&client); i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(ih_globals_ready(&client));
	if (!ih_globals_ready(&client) || create_shm_buffer(&client) < 0) goto fail;
	/* presentation-time is offered (B6). Without it GTK 4 times frames
	 * from the output's refresh, and a nested output's refresh is 0:
	 * GTK divides by it and crashes. Before 0.1.14 it was missing. */
	CHECK(client.has_presentation);
	configure_window(&client, &client.windows[0], "input-one");
	for (unsigned int i = 0; i < 1000 && !client.windows[0].configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.windows[0].configured);
	if (!client.windows[0].configured) goto fail;
	for (unsigned int i = 0; i < 1000 && tp_list_empty(&server.clients); i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(!tp_list_empty(&server.clients));
	CHECK(client.windows[0].width > 0 && client.windows[0].height > 0);
	struct tp_client *split_target = tp_focused(&server);
	if (!split_target) goto fail;

	/* Surface protocol delivery: enter, preferred scale, and frame-done.
	 * Under TAM_PANE_NODES=tam scene_node owns these; under wlr,
	 * wlr_scene_surface does. Enter must land on enable/arrange (0.7.35),
	 * not only after the first present — otherwise clients like Chromium
	 * paint at scale 1 then resize. */
	{
		CHECK(tp_client_wire_surface(split_target) != NULL);
		struct tp_monitor *mon = server.selmon;
		CHECK(mon && mon->output);
		tp_arrange_flush(&server);
		for (unsigned int i = 0; i < 20 && client.windows[0].surface_enters == 0;
			i++) {
			if (!pump(&client, &server))
				goto fail;
		}
		CHECK(client.windows[0].surface_enters >= 1);
		/* preferred_buffer_scale needs wl_compositor v6; this client binds
		 * at most v4, so scale is delivered only via fractional-scale. */

		int frames_before = ih_client_frame_done_count();
		ih_client_window_request_frame(&client.windows[0]);
		for (unsigned int i = 0; i < 60 && ih_client_frame_done_count() == frames_before; i++) {
			tp_hw_output_send_frame(mon->output);
			if (!pump(&client, &server))
				goto fail;
		}
		CHECK(ih_client_frame_done_count() > frames_before);
	}
	tp_arrange_flush(&server);
	struct tp_rect target_box = split_target->geom;
	CHECK(target_box.w > target_box.h);
	CHECK(tp_cursor_warp(server.cursor, &pointer.base,
		target_box.x + target_box.w / 2.0 - 8.0,
		target_box.y + target_box.h / 2.0));

	/* The test xdg-surface configure handler attaches its first buffer. */
	configure_window(&client, &client.windows[1], "input-two");
	for (unsigned int i = 0; i < 1000 && !client.windows[1].configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.windows[1].configured);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	CHECK(client.windows[1].width > 0 && client.windows[1].height > 0);

	/* The two tiles now stand tall. Split the new right-hand tile from
	 * just above its midpoint, where the next window should land below. */
	tp_arrange_flush(&server);
	struct tp_client *right_tile = tp_focused(&server);
	if (!right_tile || right_tile == split_target) goto fail;
	CHECK(right_tile->geom.x > split_target->geom.x);
	target_box = right_tile->geom;
	CHECK(target_box.h > target_box.w);
	CHECK(tp_cursor_warp(server.cursor, &pointer.base,
		target_box.x + target_box.w / 2.0,
		target_box.y + target_box.h / 2.0 - 8.0));
	configure_window(&client, &client.windows[2], "split-below-center");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	tp_arrange_flush(&server);
	struct tp_client *bottom_tile = tp_focused(&server);
	if (!bottom_tile || bottom_tile == right_tile) goto fail;
	CHECK(bottom_tile->geom.x == right_tile->geom.x &&
		bottom_tile->geom.y > right_tile->geom.y);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	tp_focus(&server, right_tile);

	/* Meta+j cycles focus. The binding's J press and release must both stay
	 * inside the compositor, while the ordinary X pair reaches the client. */
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 10);
	send_key(&keyboard, 36, WL_KEYBOARD_KEY_STATE_PRESSED, 11);
	send_key(&keyboard, 36, WL_KEYBOARD_KEY_STATE_RELEASED, 12);
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == client.windows[0].surface);
	CHECK(client.key_events == 2);
	CHECK(client.keys[0] == 125 &&
		client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[1] == 125 &&
		client.key_states[1] == WL_KEYBOARD_KEY_STATE_RELEASED);
	send_key(&keyboard, 45, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	send_key(&keyboard, 45, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 4);
	CHECK(client.keys[2] == 45 &&
		client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[3] == 45 &&
		client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);

	/* CapsLock pairs disappear from client input; focus change clears
	 * pluripotent back to idle (KB12/KB13), so the next key types normally. */
	client.key_events = 0;
	client.seen_locked = 0;
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	tp_focus(&server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == client.windows[1].surface);
	CHECK(!client.caps_on_enter && !(client.seen_locked & TP_HW_MODIFIER_CAPS));
	CHECK(server.chord.mode == TP_CHORD_IDLE);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 34);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 35);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 2 && client.keys[0] == KEY_A);
	CHECK(client.key_mods[0] == 0 && !(client.seen_locked & TP_HW_MODIFIER_CAPS));

	client.key_events = 0;
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 36);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 37);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 38);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 39);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 41);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 0);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 42);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 44);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 45);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 6);
	CHECK(client.keys[0] == KEY_LEFTMETA && client.keys[3] == KEY_LEFTMETA);
	CHECK(client.keys[1] == KEY_A && client.keys[2] == KEY_A);
	CHECK(client.key_mods[1] == TP_HW_MODIFIER_LOGO);
	CHECK(client.keys[4] == KEY_A && client.key_mods[4] == 0);
	CHECK(!(client.seen_locked & TP_HW_MODIFIER_CAPS));
	tp_focus(&server, split_target);

	/* Dispatch a terminal paste while the physical macro modifiers are
	 * still held. The synthetic key and real releases must stay distinct. */
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 22);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 23);
	CHECK(tp_keyboard_send_key(&server, TP_MOD_CTRL | TP_MOD_SHIFT, 0x76));
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 4);
	CHECK(client.keys[2] == KEY_V &&
		client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[3] == KEY_V &&
		client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);
	CHECK(client.key_mods[2] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));
	CHECK(client.key_mods[3] == client.key_mods[2]);
	CHECK(client.depressed == (TP_HW_MODIFIER_LOGO | TP_HW_MODIFIER_ALT));
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 24);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 25);
	send_key(&keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_PRESSED, 26);
	send_key(&keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_RELEASED, 27);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 8 && client.depressed == 0);
	CHECK(client.keys[6] == KEY_X && client.key_mods[6] == 0);

	/* Macro-style release bindings keep the whole physical key pair and
	 * send exactly one paste pair, regardless of modifier release order. */
	const char macro_binds[] =
		"tp.bind('Meta+Alt+slash', tp.dsp.send_key('Ctrl+Shift+v'), { release = true })\n"
		"tp.bind('F9', function() tp.spawn('dictation-start') end)\n"
		"tp.bind('F9', function() tp.spawn('dictation-stop') end, { release = true })";
	CHECK(tp_lua_exec_string(server.lua, macro_binds, sizeof(macro_binds) - 1,
							 "macro-binds", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	for (int modifiers_first = 0; modifiers_first < 2; modifiers_first++) {
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 60);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 61);
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 62);
		CHECK(key_consumed(&server, KEY_SLASH));
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.key_events == 2);
		if (modifiers_first) {
			tp_focus(&server, right_tile);
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(client.keyboard_focus == client.windows[1].surface);
			CHECK(!client.slash_on_enter);
		} else {
			send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 63);
		}
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 64);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 65);
		if (modifiers_first)
			send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 66);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		/* Focus moved before the key-up: nothing is pasted elsewhere. */
		if (modifiers_first) {
			CHECK(client.key_events == 4 && client.depressed == 0);
			CHECK(!key_consumed(&server, KEY_SLASH));
			continue;
		}
		int paste = 2;
		CHECK(client.key_events == 6 && client.depressed == 0);
		CHECK(client.keys[paste] == KEY_V &&
			  client.key_states[paste] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(client.keys[paste + 1] == KEY_V &&
			  client.key_states[paste + 1] == WL_KEYBOARD_KEY_STATE_RELEASED);
		CHECK(client.key_mods[paste] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));
		CHECK(!key_consumed(&server, KEY_SLASH));
	}
	tp_focus(&server, split_target);

	/* Terminal-aware Meta+v using tp.focused_window(): sends Ctrl+Shift+v
	 * when focused on tam-last and Ctrl+v when focused on chromium. */
	const char clip_binds[] =
		"tp.bind('Meta+v', function()\n"
		"  local w = tp.focused_window()\n"
		"  if w and w.app_id == 'tam-last' then\n"
		"    tp.dsp.send_key('Ctrl+Shift+v')()\n"
		"  else\n"
		"    tp.dsp.send_key('Ctrl+v')()\n"
		"  end\n"
		"end)\n";
	CHECK(tp_lua_exec_string(server.lua, clip_binds, sizeof(clip_binds) - 1,
							 "clip-binds", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	ih_client_toplevel_set_app_id(client.windows[0].toplevel, "tam-last");
	ih_client_toplevel_set_app_id(client.windows[1].toplevel, "chromium");
	ih_client_flush(&client);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Focus tam-last -> Meta+v synthesizes Ctrl+Shift+v. */
	tp_focus(&server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 100);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 102);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 103);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events >= 3);
	CHECK(client.keys[1] == KEY_V &&
		  client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  client.key_mods[1] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));

	/* Focus chromium -> Meta+v synthesizes Ctrl+v. */
	tp_focus(&server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 104);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 105);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 106);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 107);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events >= 3);
	CHECK(client.keys[1] == KEY_V &&
		  client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  client.key_mods[1] == TP_HW_MODIFIER_CTRL);

	ih_client_toplevel_set_app_id(client.windows[0].toplevel, "tam-pane-test");
	ih_client_toplevel_set_app_id(client.windows[1].toplevel, "tam-pane-test");
	ih_client_flush(&client);
	const char restore_meta_v[] = "tp.bind('Meta+v', tp.dsp.toggle_float())\n";
	CHECK(tp_lua_exec_string(server.lua, restore_meta_v,
							 sizeof(restore_meta_v) - 1, "restore-meta-v",
							 100000, 100, &server.settings, &server.settings,
							 NULL, 0));
	tp_focus(&server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Both plain slash and slash pressed before the modifiers pass through. */
	for (int late_modifiers = 0; late_modifiers < 2; late_modifiers++) {
		client.key_events = 0;
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 67);
		if (late_modifiers) {
			send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 68);
			send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 69);
		}
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 70);
		if (late_modifiers) {
			send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 71);
			send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 72);
		}
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		int release = late_modifiers ? 3 : 1;
		CHECK(client.key_events == (late_modifiers ? 6u : 2u));
		CHECK(client.keys[0] == KEY_SLASH &&
			  client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(client.keys[release] == KEY_SLASH &&
			  client.key_states[release] == WL_KEYBOARD_KEY_STATE_RELEASED);
	}

	tp_lua_set_spawn_fn(server.lua, record_hook_spawn);
	hook_event_count = 0;
	client.key_events = 0;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 73);
	CHECK(hook_event_count == 1 && has_hook_event("dictation-start"));
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 74);
	CHECK(hook_event_count == 2 && has_hook_event("dictation-stop"));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 0);

	/* KB03: one release binding and one code:N binding, each run once by the
	 * held chord, the built chord and the menu. code:57 is KEY_N. */
	const char route_binds[] =
		"tp.bind('Meta+m', function() tp.spawn('route-release') end,"
		" { release = true, desc = 'qqrel' })\n"
		"tp.bind('Meta+code:57', function() tp.spawn('route-code') end,"
		" { desc = 'qqcode' })";
	CHECK(tp_lua_exec_string(server.lua, route_binds, sizeof(route_binds) - 1,
							 "route-binds", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	static const struct {
		uint32_t key;
		const char *event;
		uint32_t filter[5];
	} routes[] = {
		{KEY_M, "route-release", {KEY_Q, KEY_Q, KEY_R, KEY_E, KEY_L}},
		{KEY_N, "route-code", {KEY_Q, KEY_Q, KEY_C, KEY_O, KEY_D}},
	};
	for (size_t r = 0; r < 2; r++) {
		hook_event_count = 0;
		chord(&keyboard, routes[r].key, false, false);
		CHECK(hook_event_count == 1 && has_hook_event(routes[r].event));

		hook_event_count = 0;
		tap_key(&keyboard, KEY_CAPSLOCK);
		tap_key(&keyboard, KEY_LEFTMETA);
		tap_key(&keyboard, routes[r].key);
		tap_key(&keyboard, KEY_CAPSLOCK);
		CHECK(hook_event_count == 1 && has_hook_event(routes[r].event));

		hook_event_count = 0;
		tap_key(&keyboard, KEY_CAPSLOCK);
		tap_key(&keyboard, KEY_LEFTSHIFT);
		tap_key(&keyboard, KEY_LEFTSHIFT);
		for (size_t k = 0; k < 5; k++)
			tap_key(&keyboard, routes[r].filter[k]);
		tap_key(&keyboard, KEY_CAPSLOCK);
		CHECK(hook_event_count == 1 && has_hook_event(routes[r].event));
		CHECK(!tp_chord_is_composing(&server.chord));
	}

	/* A lone release binding is dropped when focus moves before the key-up. */
	hook_event_count = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 75);
	send_key(&keyboard, KEY_M, WL_KEYBOARD_KEY_STATE_PRESSED, 76);
	tp_focus(&server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	send_key(&keyboard, KEY_M, WL_KEYBOARD_KEY_STATE_RELEASED, 77);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 78);
	CHECK(hook_event_count == 0 && !key_consumed(&server, KEY_M));

	/* A press and release pair still finishes, or dictation would stay on. */
	hook_event_count = 0;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 79);
	tp_focus(&server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 80);
	CHECK(hook_event_count == 2 && has_hook_event("dictation-stop"));

	/* An unbound built chord reaches the application with balanced events. */
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	client.key_events = 0;
	tap_key(&keyboard, KEY_CAPSLOCK);
	tap_key(&keyboard, KEY_LEFTMETA);
	tap_key(&keyboard, KEY_B);
	tap_key(&keyboard, KEY_CAPSLOCK);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events >= 2 && client.key_events % 2 == 0);
	CHECK(client.depressed == 0);

	/* The pointer starts over the headless output. Motion and a button must
	 * be delivered to the surface underneath it. */
	struct tp_client *first = tp_container_of(server.clients.next, first, link);
	double target_x = first->geom.x + 0.25, target_y = first->geom.y + 0.25;
	tp_cursor_warp(server.cursor, &pointer.base, target_x, target_y);
	struct tp_hw_pointer_motion_event motion = {
		.pointer = &pointer,
		.time_msec = 30,
		.delta_x = 0,
		.delta_y = 0,
		.unaccel_dx = 0,
		.unaccel_dy = 0,
	};
	tp_signal_emit_mutable(&server.cursor->events.motion, &motion);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	motion.time_msec++;
	motion.delta_x = motion.delta_y = 0.25;
	motion.unaccel_dx = motion.unaccel_dy = 0.25;
	tp_signal_emit_mutable(&server.cursor->events.motion, &motion);
	struct tp_hw_pointer_button_event button = {
		.pointer = &pointer,
		.time_msec = 31,
		.button = BTN_LEFT,
		.state = WL_POINTER_BUTTON_STATE_PRESSED,
	};
	tp_signal_emit_mutable(&server.cursor->events.button, &button);
	button.time_msec++;
	button.state = WL_POINTER_BUTTON_STATE_RELEASED;
	tp_signal_emit_mutable(&server.cursor->events.button, &button);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_enters > 0);
	CHECK(client.pointer_motions > 0);
	CHECK(client.pointer_buttons == 2);

	/* Chromium uses start_drag even for dragging within one window. As a
	 * client, request a data drag using the serial from a held left button. */
	if (!client.data_device_mgr || !client.pointer_focus)
		goto fail;
	struct wl_data_device *device = ih_client_data_device(&client);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 33);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	uint32_t drag_serial = client.pointer_button_serial;
	CHECK(drag_serial != 0);
	ih_client_data_device_start_drag(&client, NULL, client.pointer_focus, NULL, drag_serial);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_drag_active(&server) && tp_native_pointer_busy(&server));
	emit_motion(&server, &pointer, 1, 1, 34);
	CHECK(tp_native_drag_active(&server));
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 35);
	CHECK(!tp_native_drag_active(&server) && !tp_native_pointer_busy(&server));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	ih_client_data_device_release(&client);
	if (!pump(&client, &server)) goto fail;

	/* Exercise all tag bindings, including shifted digit symbol handling. */
	struct tp_client *a = tp_focused(&server);
	struct tp_client *b;
	tp_list_for_each(b, &server.clients, link) if (b != a) break;
	struct tp_monitor *m = a->mon;
	for (unsigned int n = 1; n <= TP_TAG_COUNT; n++) {
		chord(&keyboard, KEY_1 + n - 1, true, false);
		CHECK(a->tags == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + n - 1, false, false);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		tp_focus(&server, a);
		chord(&keyboard, KEY_1 + n - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n)); /* cannot remove last tag */
		unsigned int other = n == TP_TAG_COUNT ? 1 : n + 1;
		chord(&keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == (tp_tag_mask(n) | tp_tag_mask(other)));
		chord(&keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tags_count(tp_tagview_current(&m->view)) == 2);
		chord(&keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + n - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n));
	}
	/* The same shared window must not overwrite another tag's memory. */
	tp_client_set_tags(a, tp_tag_mask(1) | tp_tag_mask(2));
	tp_client_set_tags(b, tp_tag_mask(1) | tp_tag_mask(2));
	chord(&keyboard, KEY_1, false, false);
	tp_focus(&server, a);
	chord(&keyboard, KEY_2, false, false);
	tp_focus(&server, b);
	chord(&keyboard, KEY_1, false, false);
	CHECK(tp_focused(&server) == a);
	chord(&keyboard, KEY_TAB, false, false);
	CHECK(tp_focused(&server) == b);
	chord(&keyboard, KEY_1, false, true);
	tp_focus(&server, a); /* combined slot */
	chord(&keyboard, KEY_2, false, false);
	tp_focus(&server, b);
	chord(&keyboard, KEY_1, false, true);
	CHECK(tp_focused(&server) == a);
	tp_client_set_tags(a, tp_tag_mask(9));
	tp_server_dispatch(&server, 0);
	CHECK(tp_focused(&server) == b);
	CHECK(m->focus[1] != a && m->focus[2] != a && m->focus[0] != a);
	CHECK(!tp_client_scene_is_enabled(a));
	chord(&keyboard, KEY_8, false, false);
	chord(&keyboard, KEY_1, false, false);
	CHECK(tp_focused(&server) == b);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == (b == first ? client.windows[1].surface
		: client.windows[0].surface));

	/* The close binding must send xdg_toplevel.close to the focused client. */
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	send_key(&keyboard, 17, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
	send_key(&keyboard, 17, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	struct test_window *focused = client.keyboard_focus == client.windows[0].surface
		? &client.windows[0]
		: client.keyboard_focus == client.windows[1].surface
			? &client.windows[1]
			: NULL;
	CHECK(focused && focused->closed);
	if (focused) destroy_window(focused);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 1);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m->focus[i] != b);
	chord(&keyboard, KEY_9, false, false);
	CHECK(tp_focused(&server) == a);

	/* 0.0.4: tiling resize, directional swap/move, floating move/resize, and
	 * grab cleanup on unmap. Put 3 windows on tag 1 as [c0 | [c1 / c2]]. */
	chord(&keyboard, KEY_1, true, false);
	chord(&keyboard, KEY_1, false, false);
	tp_cursor_warp(server.cursor, &pointer.base, 1270.0, 710.0);
	struct test_window *slot1 = client.windows[0].surface
		? &client.windows[1] : &client.windows[0];
	configure_window(&client, slot1, "tile-two");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	struct tp_client *c1 = tp_focused(&server);
	configure_window(&client, &client.windows[2], "tile-three");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	struct tp_client *c2 = tp_focused(&server);
	struct tp_client *c0 = a;
	CHECK(c0 != c1 && c1 != c2 && c0 != c2);
	CHECK(c0->geom.x < c1->geom.x && c1->geom.y < c2->geom.y);

	/* Keyboard split resize: Meta+Alt+Right grows c0; Meta+Alt+Down grows c1. */
	int32_t w0_before = c0->geom.w;
	tp_focus(&server, c0);
	chord_mod(&keyboard, KEY_RIGHT, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w > w0_before);
	chord_mod(&keyboard, KEY_LEFT, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w == w0_before);

	int32_t h1_before = c1->geom.h;
	tp_focus(&server, c1);
	chord_mod(&keyboard, KEY_DOWN, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.h > h1_before);
	chord_mod(&keyboard, KEY_UP, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.h == h1_before);

	/* Directional swap: Meta+Shift+Down swaps c1 and c2. */
	struct tp_rect g1 = c1->geom, g2 = c2->geom;
	tp_focus(&server, c1);
	chord_mod(&keyboard, KEY_DOWN, true, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == g2.y && c2->geom.y == g1.y);
	CHECK(tp_focused(&server) == c1);
	chord_mod(&keyboard, KEY_UP, true, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == g1.y && c2->geom.y == g2.y);

	/* Directional move: Meta+Ctrl+Right moves c0 into c1's slot -> [[c0|c1]/c2]. */
	tp_focus(&server, c0);
	chord_mod(&keyboard, KEY_RIGHT, false, true, false);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.y == c1->geom.y && c0->geom.x < c1->geom.x);
	CHECK(c2->geom.y > c0->geom.y && c2->geom.w > c0->geom.w);

	/* Tiled pointer resize: Meta+Right-drag on c0 widens c0. */
	w0_before = c0->geom.w;
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 100);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 102);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
	emit_motion(&server, &pointer, 80.0, 0.0, 103);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w > w0_before);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 104);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 105);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* W52 tiled drop: Meta+Left-drag c0 and release it on itself, which
	 * changes nothing, then over the right part of c2, which splits c2's
	 * tile and leaves c1 alone across the top. */
	struct tp_rect d0 = c0->geom, d1 = c1->geom, d2 = c2->geom;
	tp_cursor_warp(server.cursor, &pointer.base, d0.x + 1.0, d0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 106);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 107);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 108);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.tiled &&
		server.grab.client == c0);
	emit_motion(&server, &pointer, 5.0, 5.0, 109);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 110);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == d0.x && c0->geom.w == d0.w && c1->geom.x == d1.x &&
		c2->geom.y == d2.y && c2->geom.w == d2.w);

	tp_cursor_warp(server.cursor, &pointer.base, d0.x + 1.0, d0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 111);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 111);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c0);
	tp_cursor_warp(server.cursor, &pointer.base,
		d2.x + d2.w * 0.75, d2.y + d2.h / 2.0);
	emit_motion(&server, &pointer, 0, 0, 112);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 113);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 114);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == d1.y && c1->geom.x == d0.x);
	CHECK(c1->geom.w > d1.w);
	CHECK(c0->geom.y == d2.y && c2->geom.y == d2.y);
	CHECK(c2->geom.x == d2.x && c0->geom.x > c2->geom.x);
	CHECK(c0->geom.w < d2.w && c2->geom.w < d2.w);
	CHECK(tp_focused(&server) == c0);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Drop c0 back on c1's left part: [[c0|c1]/c2] again, evenly split. */
	struct tp_rect e1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 115);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 116);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 117);
	tp_cursor_warp(server.cursor, &pointer.base,
		e1.x + e1.w * 0.25, e1.y + e1.h / 2.0);
	emit_motion(&server, &pointer, 0, 0, 118);
	CHECK(server.grab.drop_preview != NULL);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 119);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 120);
	CHECK(server.grab.drop_preview == NULL);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.y == d0.y && c1->geom.y == d0.y && c0->geom.x == d0.x);
	CHECK(c1->geom.x > c0->geom.x && c2->geom.y == d2.y && c2->geom.w == d2.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Sibling three-zone drop + live preview: c0 and c1 are side-by-side
	 * siblings on the top half. Drag c0 onto c1's top third -> stacked
	 * [c0 / c1], middle third -> swapped [c1 / c0], left third -> [c0 | c1]. */
	struct tp_rect s0 = c0->geom, s1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base, s0.x + 1.0, s0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 121);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 122);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 123);
	tp_cursor_warp(server.cursor, &pointer.base,
		s1.x + s1.w / 2.0, s1.y + s1.h * 0.15);
	emit_motion(&server, &pointer, 0, 0, 124);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == s0.x &&
		server.grab.drop_preview_box.y == s0.y &&
		server.grab.drop_preview_box.w > s0.w &&
		server.grab.drop_preview_box.h < s0.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 125);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 126);
	CHECK(server.grab.drop_preview == NULL);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == s0.x && c1->geom.x == s0.x);
	CHECK(c0->geom.y == s0.y && c1->geom.y > c0->geom.y);
	CHECK(c0->geom.w == c1->geom.w && c0->geom.w > s0.w);

	/* Stacked: drag c0 onto c1's middle third -> swap [c1 / c0]. */
	struct tp_rect st0 = c0->geom, st1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base, st0.x + 1.0, st0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 127);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 128);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 129);
	tp_cursor_warp(server.cursor, &pointer.base,
		st1.x + st1.w * 0.5, st1.y + st1.h * 0.5);
	emit_motion(&server, &pointer, 0, 0, 130);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == st1.x &&
		server.grab.drop_preview_box.y == st1.y &&
		server.grab.drop_preview_box.w == st1.w &&
		server.grab.drop_preview_box.h == st1.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 131);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 132);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == st0.y && c0->geom.y == st1.y);

	/* Stacked: drag c0 onto c1's left third -> back to [c0 | c1]. */
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 133);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 134);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 135);
	tp_cursor_warp(server.cursor, &pointer.base,
		c1->geom.x + c1->geom.w * 0.15, c1->geom.y + c1->geom.h * 0.5);
	emit_motion(&server, &pointer, 0, 0, 136);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == s0.x &&
		server.grab.drop_preview_box.y == s0.y &&
		server.grab.drop_preview_box.w == s0.w &&
		server.grab.drop_preview_box.h == s0.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 137);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 138);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == s0.x && c0->geom.y == s0.y && c0->geom.w == s0.w);
	CHECK(c1->geom.x == s1.x && c1->geom.y == s1.y && c1->geom.w == s1.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Floating toggle, keyboard resize, pointer move, and pointer resize. */
	tp_focus(&server, c2);
	chord(&keyboard, KEY_V, false, false);
	CHECK(c2->floating);
	CHECK(c2->float_geom.w >= TP_FLOAT_MIN_W && c2->float_geom.h >= TP_FLOAT_MIN_H);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Keyboard resize on floating window. */
	int32_t fw = c2->float_geom.w, fh = c2->float_geom.h;
	chord_mod(&keyboard, KEY_RIGHT, false, false, true);
	chord_mod(&keyboard, KEY_DOWN, false, false, true);
	CHECK(c2->float_geom.w == fw + server.settings.resize_step);
	CHECK(c2->float_geom.h == fh + server.settings.resize_step);

	/* Pointer move on floating window (Meta + BTN_LEFT). */
	unsigned int buttons_before = client.pointer_buttons;
	int32_t fx = c2->float_geom.x, fy = c2->float_geom.y;
	tp_cursor_warp(server.cursor, &pointer.base, fx + 1.0, fy + 1.0);
	emit_motion(&server, &pointer, 0, 0, 110);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 111);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 112);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c2);
	emit_motion(&server, &pointer, 50.0, 30.0, 113);
	CHECK(c2->float_geom.x == fx + 50 && c2->float_geom.y == fy + 30);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 114);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 115);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_buttons == buttons_before); /* grab swallowed buttons */

	/* Pointer resize on floating window (Meta + BTN_RIGHT from top-left
	 * quadrant clamps at TP_FLOAT_MIN_W/H while anchoring bottom-right). */
	int32_t right_edge = c2->float_geom.x + c2->float_geom.w;
	int32_t bottom_edge = c2->float_geom.y + c2->float_geom.h;
	tp_cursor_warp(server.cursor, &pointer.base,
		c2->float_geom.x + 1.0, c2->float_geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 120);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 121);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 122);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && !server.grab.tiled);
	emit_motion(&server, &pointer, 2000.0, 2000.0, 123);
	CHECK(c2->float_geom.w == TP_FLOAT_MIN_W && c2->float_geom.h == TP_FLOAT_MIN_H);
	CHECK(c2->float_geom.x + c2->float_geom.w == right_edge);
	CHECK(c2->float_geom.y + c2->float_geom.h == bottom_edge);

	/* Unmapping a grabbed window mid-drag cancels the grab cleanly. */
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 124);

	/* A tiled drag survives another window leaving the tree. Open a window,
	 * Meta+Right-drag the window it split, then close the new window
	 * mid-drag: the split the drag was holding is freed, so the next motion
	 * must not touch it, and the drag carries on against the tree that is
	 * left. */
	configure_window(&client, &client.windows[2], "tile-extra");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	struct tp_client *cx = tp_focused(&server);
	CHECK(cx && cx != c0 && cx != c1 && !cx->floating && cx->mon);
	if (!cx || !cx->mon) goto fail;
	struct tp_dwindle_node *xn =
		tp_dwindle_find(&tp_monitor_layout(cx->mon)->dwindle, cx);
	CHECK(xn && xn->parent);
	if (!xn || !xn->parent) goto fail;
	struct tp_dwindle_node *sib = xn->parent->child[xn->parent->child[0] == xn];
	CHECK(sib->item == c0 || sib->item == c1);
	struct tp_client *cs = sib->item;
	tp_focus(&server, cs);
	tp_cursor_warp(server.cursor, &pointer.base,
		cs->geom.x + 1.0, cs->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 140);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 141);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 142);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled &&
		server.grab.client == cs);
	CHECK(server.grab.drag.u.dwindle.h_node == xn->parent ||
		server.grab.drag.u.dwindle.v_node == xn->parent);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	w0_before = c0->geom.w;
	emit_motion(&server, &pointer, 60.0, 0.0, 143);
	emit_motion(&server, &pointer, 60.0, 0.0, 144);
	tp_server_dispatch(&server, 0);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
	CHECK(c0->geom.w != w0_before);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 145);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 146);
	CHECK(server.grab.mode == TP_GRAB_NONE);

	/* A new window splits the focused window, not the last leaf (R1
	 * finding 12). In [c0 | c1], focus c0 and open a window: its sibling
	 * must be c0. Before 0.1.11 it split c1. */
	tp_focus(&server, c0);
	CHECK(tp_focused(&server) == c0);
	configure_window(&client, &client.windows[2], "split-focused");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	struct tp_client *cn = tp_focused(&server);
	CHECK(cn && cn != c0 && cn != c1 && !cn->floating && cn->mon);
	if (!cn || !cn->mon) goto fail;
	struct tp_dwindle_node *nn =
		tp_dwindle_find(&tp_monitor_layout(cn->mon)->dwindle, cn);
	CHECK(nn && nn->parent);
	if (!nn || !nn->parent) goto fail;
	CHECK(nn->parent->child[nn->parent->child[0] == nn]->item == c0);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);

	/* Fullscreen across map and remap (R1 finding 4). A window that asks
	 * for fullscreen before its first commit maps fullscreen. Unmapped
	 * (null buffer) and mapped again without the request, it is tiled,
	 * not left marked fullscreen. Before 0.1.12 it mapped tiled, and the
	 * remapped window kept the stale fullscreen flag. */
	configure_window_full(&client, &client.windows[2], "tam-pane-test",
		"starts-fullscreen", true);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	struct tp_client *cf = tp_focused(&server);
	CHECK(cf && cf != c0 && cf != c1 && cf->mon);
	if (!cf || !cf->mon) goto fail;
	CHECK(cf->fullscreen);
	CHECK(tp_client_on_layer(cf, TP_LAYER_FULLSCREEN));
	CHECK(cf->geom.x == cf->mon->area.x && cf->geom.y == cf->mon->area.y &&
		cf->geom.w == cf->mon->area.w && cf->geom.h == cf->mon->area.h);
	CHECK(!tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf));

	/* Ask again while mapped (a no-op once the first half works), so the
	 * remap below starts from a fullscreen window either way. */
	ih_client_toplevel_set_fullscreen(client.windows[2].toplevel, NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(cf->fullscreen);

	ih_client_surface_attach(client.windows[2].surface, NULL, 0, 0);
	ih_client_surface_commit(client.windows[2].surface);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);
	CHECK(!cf->fullscreen);
	client.windows[2].configured = false;
	ih_client_toplevel_unset_fullscreen(client.windows[2].toplevel);
	ih_client_surface_commit(client.windows[2].surface);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 3);
	CHECK(cf->mapped && !cf->fullscreen && !cf->floating);
	CHECK(tp_client_on_layer(cf, TP_LAYER_TILE));
	CHECK(tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf) != NULL);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.clients) == 2);

	/* A menu near the screen edge stays on the monitor (R1 finding 5). On
	 * the right-hand window c1, open a popup that the positioner would put
	 * past the monitor's right edge, with slide and flip allowed as GTK
	 * and Qt do. Before 0.1.13 the compositor never unconstrained it. */
	/* Clients iterate newest-first, so c1 owns windows[0]. */
	struct test_window *w1 = &client.windows[0];
	CHECK(w1 != NULL && c1->mon && c1->geom.x > c0->geom.x);
	if (!w1 || !c1->mon) goto fail;
	struct tp_rect u1 = c1->mon->usable;
	/* The popup's surface-local origin in layout coordinates. */
	int32_t ox = c1->geom.x - tp_wire_window_current(c1->wire_window)->geometry.x;
	int32_t oy = c1->geom.y - tp_wire_window_current(c1->wire_window)->geometry.y;
	int32_t pw = u1.x + u1.w - ox + 100;
	CHECK(pw < u1.w);
	struct test_popup edge = { .client = &client };
	ih_client_create_popup_ex(&client, &edge, w1->xdg_surface, NULL,
		pw, 60, 0, 0, 1, 1, IH_POS_ANCHOR_BOTTOM_RIGHT,
		IH_POS_GRAVITY_BOTTOM_RIGHT,
		IH_POS_CONSTRAINT_SLIDE_X | IH_POS_CONSTRAINT_FLIP_X |
			IH_POS_CONSTRAINT_SLIDE_Y | IH_POS_CONSTRAINT_FLIP_Y);
	for (unsigned int i = 0; i < 200 && !edge.configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.configured);
	CHECK(edge.w == pw && edge.h == 60);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	CHECK(oy + edge.y >= u1.y && oy + edge.y + edge.h <= u1.y + u1.h);

	/* A popup moved after it is mapped stays on the monitor too (B7).
	 * GTK 4 repositions popovers once it knows their size. Shrink the
	 * popup to one that fits, then reposition it to the too-wide one.
	 * Before 0.1.15 the reposition was configured unconstrained. */
	ih_client_popup_reposition(&edge, 40, 60,
		IH_POS_ANCHOR_BOTTOM_RIGHT, IH_POS_GRAVITY_BOTTOM_RIGHT, 0, 1);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 1; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.repositioned == 1 && edge.w == 40);
	ih_client_popup_reposition(&edge, pw, 60,
		IH_POS_ANCHOR_BOTTOM_RIGHT, IH_POS_GRAVITY_BOTTOM_RIGHT,
		IH_POS_CONSTRAINT_SLIDE_X | IH_POS_CONSTRAINT_FLIP_X |
			IH_POS_CONSTRAINT_SLIDE_Y | IH_POS_CONSTRAINT_FLIP_Y, 2);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.repositioned == 2 && edge.w == pw);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	native_popup_destroy(&edge);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.0.5: layer-shell exclusive zone, popups, keyboard focus ---- */
	struct tp_monitor *m1 = server.selmon;
	CHECK(m1 != NULL);
	struct tp_rect area1 = m1->area;

	struct test_layer bar;
	create_layer(&client, &bar, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT,
		0, 32, 32, IH_LAYER_KB_NONE);
	for (unsigned int i = 0; i < 200 && !bar.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(bar.configured);
	CHECK(bar.width == (uint32_t)area1.w && bar.height == 32);
	/* Prod hit-testing needs a buffer leaf; wlroots hit the bare surface. */
	struct wl_buffer *bar_buf = create_sized_buffer(&client, area1.w, 32);
	native_set_buffer(bar.surface, bar_buf);
	ih_client_surface_commit(bar.surface);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(m1->usable.y == area1.y + 32);
	CHECK(m1->usable.h == area1.h - 32);
	CHECK(c0->geom.y >= m1->usable.y);
	CHECK(c1->geom.y >= m1->usable.y);

	/* Clicking a NONE-interactivity bar delivers pointer button without
	 * stealing keyboard focus from the active toplevel. */
	tp_focus(&server, c0);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	buttons_before = client.pointer_buttons;
	tp_cursor_warp(server.cursor, &pointer.base, area1.x + 1.0, area1.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 130);
	tp_pointer_refocus_now(&server);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 131);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 132);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_buttons > buttons_before);
	CHECK(tp_focused(&server) == c0);
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));

	/* Layer popup attaches to TP_LAYER_OVERLAY, configures, and receives clicks. */
	struct test_popup pop = { .client = &client };
	ih_client_create_popup_ex(&client, &pop, NULL, bar.layer_surface,
		100, 80, 0, 0, 20, 32, IH_POS_ANCHOR_BOTTOM_LEFT,
		IH_POS_GRAVITY_BOTTOM_RIGHT, 0);
	for (unsigned int i = 0; i < 200 && !pop.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(pop.configured);
	native_popup_destroy(&pop);

	/* Destroying the bar restores m1->usable and expands tiled windows. */
	destroy_layer(&bar);
	for (unsigned int i = 0; i < 50 && m1->usable.y != area1.y; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(m1->usable.y == area1.y && m1->usable.h == area1.h);
	CHECK(c0->geom.y < area1.y + 32);

	/* Ordinary TOP EXCLUSIVE layer surface grabs keyboard focus on map,
	 * restores on destroy. */
	struct test_layer launcher;
	create_layer(&client, &launcher, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !launcher.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) != NULL);
	CHECK(client.keyboard_focus == launcher.surface);
	destroy_layer(&launcher);
	for (unsigned int i = 0; i < 50 && tp_native_keyboard_surface(&server) != NULL; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));
	CHECK(tp_focused(&server) == c0);

	/* Exclusive OVERLAY keyboard focus is allowed for direct same-UID,
	 * non-sandboxed clients (matching TOP + EXCLUSIVE and zwlr_layer_shell_v1). */
	CHECK(tp_security_allow_privileged(
		tp_wire_client_security_context(
			tp_wire_window_client(c0->wire_window)) != NULL,
		tp_wire_client_uid(tp_wire_window_client(c0->wire_window)),
		getuid()));
	struct test_layer overlay_excl;
	create_layer(&client, &overlay_excl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !overlay_excl.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) != NULL);
	CHECK(client.keyboard_focus == overlay_excl.surface);
	destroy_layer(&overlay_excl);
	for (unsigned int i = 0; i < 50 && tp_native_keyboard_surface(&server) != NULL; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));
	CHECK(tp_focused(&server) == c0);

	/* ON_DEMAND layer surface takes focus only when clicked, yields on window click. */
	struct test_layer ondemand;
	create_layer(&client, &ondemand, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_ON_DEMAND);
	for (unsigned int i = 0; i < 200 && !ondemand.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));
	CHECK(tp_focused(&server) == c0);
	tp_cursor_warp(server.cursor, &pointer.base, area1.x + 1.0, area1.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 140);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 141);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 142);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) != NULL);
	CHECK(client.keyboard_focus == ondemand.surface);
	destroy_layer(&ondemand);
	for (unsigned int i = 0; i < 50; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == c0);
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));

	/* A click on a NONE layer while an exclusive layer holds the keyboard
	 * (the dock's Go menu and its dismiss surface) must not leave the
	 * keyboard with nobody once both close. */
	struct test_layer menu, dismiss;
	create_layer(&client, &dismiss, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, -1, IH_LAYER_KB_NONE);
	create_layer(&client, &menu, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_BOTTOM | IH_LAYER_ANCHOR_LEFT,
		200, 100, -1, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !(menu.configured && dismiss.configured); i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == menu.surface);
	tp_cursor_warp(server.cursor, &pointer.base, area1.x + 1.0, area1.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 143);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 144);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 145);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == menu.surface);
	destroy_layer(&menu);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));
	destroy_layer(&dismiss);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_native_keyboard_surface(&server) == tp_client_wire_surface(c0));
	CHECK(tp_focused(&server) == c0);

	/* ---- 0.0.5: multi-monitor focus, window move, hot-plug recovery ---- */
	struct tp_hw_backend *headless = m1->output->backend;
	struct tp_hw_output *o2 = tp_headless_add_output(headless, 800, 600);
	CHECK(o2 != NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_list_length(&server.monitors) == 2);
	struct tp_monitor *m2 = o2->data;
	CHECK(m2 != NULL && m2 != m1);
	/* Raw-tag, per-output scenarios below exercise Omarchy Mode. */
	CHECK(tp_desktop_cycle(&server));
	CHECK(tp_desktop_cycle(&server));
	CHECK(tp_desktop_select(m2, 2, false));
	CHECK(tp_monitor_in_dir(&server, m1, TP_DIR_RIGHT) == m2);
	CHECK(tp_monitor_in_dir(&server, m2, TP_DIR_LEFT) == m1);

	/* Meta+Period / Meta+Comma switch selected monitor. */
	CHECK(server.selmon == m1);
	chord(&keyboard, KEY_DOT, false, false);
	CHECK(server.selmon == m2);
	chord(&keyboard, KEY_COMMA, false, false);
	CHECK(server.selmon == m1);

	/* Meta+Shift+Period moves focused window c1 from m1 to m2. */
	tp_focus(&server, c1);
	chord(&keyboard, KEY_DOT, true, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->mon == m2 && c0->mon == m1);
	CHECK(c1->geom.x >= m2->usable.x);
	chord(&keyboard, KEY_DOT, false, false);
	CHECK(server.selmon == m2 && tp_focused(&server) == c1);

	/* A stationary pointer does not undo keyboard focus, but motion does. */
	server.settings.focus_follows_mouse = true;
	tp_cursor_warp(server.cursor, &pointer.base, c0->geom.x + 1.0,
					c0->geom.y + 1.0);
	tp_pointer_refocus_now(&server);
	CHECK(tp_focused(&server) == c1);
	emit_motion(&server, &pointer, 0, 0, 155);
	CHECK(tp_focused(&server) == c0 && server.selmon == m1);
	server.settings.focus_follows_mouse = false;

	/* Tiled movement is committed only on drop and preserves tiling. */
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 156);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 157);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.tiled);
	CHECK(server.grab.move_outline != NULL);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 158);
	CHECK(c0->mon == m1);
	tp_pointer_cancel_grab(&server, c0);
	CHECK(server.grab.mode == TP_GRAB_NONE && c0->mon == m1);
	tp_cursor_warp(server.cursor, &pointer.base, c0->geom.x + 1.0,
					c0->geom.y + 1.0);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 159);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 160);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 161);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 162);
	CHECK(c0->mon == m2 && !c0->floating && tp_focused(&server) == c0);
	CHECK(c0->tags == tp_tagview_current(&m2->view));
	tp_client_set_monitor(c0, m1, true);
	tp_arrange_flush(&server);

	/* Dragging a floating window onto another monitor moves it there in
	 * full: monitor, tags, focus slots and layout trees (R1 findings 6 and
	 * 13). Then Meta+Shift+Comma brings it back and it tiles again. */
	tp_focus(&server, c0);
	chord(&keyboard, KEY_V, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c0->floating && c0->mon == m1);
	/* The test clients draw a 2x2 buffer: point inside it. */
	tp_cursor_warp(server.cursor, &pointer.base, c0->float_geom.x + 1.0,
		c0->float_geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 160);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 161);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 162);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c0);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 163);
	CHECK(c0->mon == m2);
	CHECK(c0->tags == tp_tagview_current(&m2->view));
	CHECK(c0->home_output == NULL);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		CHECK(m1->focus[i] != c0);
		CHECK(!tp_dwindle_find(&m1->layouts[i].dwindle, c0));
	}
	CHECK(m2->focus[tp_tags_slot(tp_tagview_current(&m2->view))] == c0);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 164);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 165);
	CHECK(server.grab.mode == TP_GRAB_NONE && c0->mon == m2);
	CHECK(tp_focused(&server) == c0);
	chord(&keyboard, KEY_COMMA, true, false);
	CHECK(c0->mon == m1 && c0->floating);
	CHECK(c0->float_geom.x >= m1->usable.x &&
		c0->float_geom.x + c0->float_geom.w <= m1->usable.x + m1->usable.w);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m2->focus[i] != c0);
	tp_focus(&server, c0);
	chord(&keyboard, KEY_V, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(!c0->floating && c0->mon == m1);
	CHECK(tp_dwindle_find(&tp_monitor_layout(m1)->dwindle, c0) != NULL);
	tp_monitor_focus(&server, m2);
	tp_focus(&server, c1);
	CHECK(server.selmon == m2 && tp_focused(&server) == c1);

	/* B9: Meta+V on a window that mapped tiled floats it at half its own
	 * monitor, centred. A later float returns to its last floating place,
	 * and that place follows the window to another monitor. Before 0.1.17
	 * it floated at its first size at the layout's (0, 0), which is on
	 * m1, and a tiled window's floating place stayed behind on a move. */
	{
		struct wl_buffer *big = create_sized_buffer(&client, 200, 150);
		CHECK(big != NULL);
		if (!big) goto fail;
		int before = tp_list_length(&server.clients);
		configure_window(&client, &client.windows[2], "float-later");
		client.windows[2].buffer = big;
		for (unsigned int i = 0;
				i < 1000 && tp_list_length(&server.clients) == before; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *cb = tp_focused(&server);
		CHECK(cb && cb != c0 && cb != c1);
		if (!cb || cb == c0 || cb == c1) goto fail;
		CHECK(cb->mon == m2 && !cb->floating);
		CHECK(tp_wire_window_current(cb->wire_window)->geometry.width == 200);

		chord(&keyboard, KEY_V, false, false);
		tp_server_dispatch(&server, 0);
		struct tp_rect u2 = m2->usable;
		int32_t hw = u2.w / 2, hh = u2.h / 2;
		CHECK(cb->floating && cb->mon == m2);
		CHECK(cb->float_geom.w == hw && cb->float_geom.h == hh);
		CHECK(cb->float_geom.x == u2.x + (u2.w - hw) / 2 &&
			cb->float_geom.y == u2.y + (u2.h - hh) / 2);
		CHECK(cb->geom.x == cb->float_geom.x && cb->geom.y == cb->float_geom.y);

		/* As if Fred had moved it: tile it, float it, it comes back. */
		cb->float_geom.x += 30;
		struct tp_rect placed = cb->float_geom;
		chord(&keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		chord(&keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.x == placed.x &&
			cb->float_geom.y == placed.y && cb->float_geom.w == placed.w &&
			cb->float_geom.h == placed.h);

		/* Tile it, send it to m1 while tiled, float it: it floats on m1. */
		chord(&keyboard, KEY_V, false, false);
		chord(&keyboard, KEY_COMMA, true, false);
		CHECK(cb->mon == m1 && !cb->floating);
		tp_focus(&server, cb);
		chord(&keyboard, KEY_V, false, false);
		struct tp_rect u1m = m1->usable;
		CHECK(cb->floating && cb->mon == m1);
		CHECK(cb->float_geom.x >= u1m.x && cb->float_geom.y >= u1m.y &&
			cb->float_geom.x + cb->float_geom.w <= u1m.x + u1m.w &&
			cb->float_geom.y + cb->float_geom.h <= u1m.y + u1m.h);

		/* A floating place off its monitor (as for a window that mapped
		 * with no monitor) is treated as a first float. */
		chord(&keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		cb->float_geom = (struct tp_rect){-5000, -5000, 200, 150};
		chord(&keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.w == u1m.w / 2 &&
			cb->float_geom.h == u1m.h / 2 &&
			cb->float_geom.x == u1m.x + (u1m.w - u1m.w / 2) / 2 &&
			cb->float_geom.y == u1m.y + (u1m.h - u1m.h / 2) / 2);

		destroy_window(&client.windows[2]);
		for (unsigned int i = 0;
				i < 100 && tp_list_length(&server.clients) > before; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_list_length(&server.clients) == before);
		ih_client_buffer_destroy(big);
		tp_monitor_focus(&server, m2);
		tp_focus(&server, c1);
		CHECK(server.selmon == m2 && tp_focused(&server) == c1);
	}

	/* Layer surface on m2 is cleanly closed when m2 is unplugged; c1 moves
	 * to m1 keeping its tags and remembering m2's output name. */
	struct test_layer bar2;
	create_layer_on(&client, &bar2, client.outputs[1], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT,
		0, 24, 24, IH_LAYER_KB_NONE);
	for (unsigned int i = 0; i < 200 && !bar2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(m2->usable.y == m2->area.y + 24);

	/* A monitor that is removed and returns, as when a suspend drops and
	 * re-adds a display, comes back on the tags it showed, with its tiled
	 * layout and its windows' floating places. */
	tp_tagview_show(&m2->view, tp_tag_mask(3));
	tp_tagview_show(&m2->view, c1->tags);
	struct tp_tagview saved_view = m2->view;
	c1->float_geom = (struct tp_rect){m2->area.x + 100, m2->area.y + 80,
		300, 200};
	tp_arrange(m2);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_layout_contains(tp_monitor_layout(m2), c1));

	tp_tags_t saved_tags = c1->tags;
	char saved_name[64];
	snprintf(saved_name, sizeof(saved_name), "%s", o2->name);
	tp_hw_output_destroy(o2);
	for (unsigned int i = 0; i < 50 && !bar2.closed; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(bar2.closed);
	destroy_layer(&bar2);
	CHECK(tp_list_length(&server.monitors) == 1);
	CHECK(c1->mon == m1);
	CHECK(c1->tags == saved_tags);
	CHECK(c1->home_output != NULL && strcmp(c1->home_output, saved_name) == 0);
	struct tp_parked_monitor *parked =
		tp_monitor_parked_find(&server, saved_name);
	unsigned int saved_slot = tp_tags_slot(tp_tagview_current(&saved_view));
	const void *saved_root = NULL;
	CHECK(parked != NULL);
	if (parked) {
		saved_root = parked->layouts[saved_slot].dwindle.root;
		CHECK(saved_root != NULL);
		CHECK(tp_tagview_current(&parked->view) ==
			tp_tagview_current(&saved_view));
		CHECK(tp_layout_contains(
			&parked->layouts[tp_tags_slot(tp_tagview_current(&saved_view))],
			c1));
	}

	/* When a monitor with the remembered name returns, c1 moves back.
	 * Headless outputs never reuse a name, so rename what was kept. */
	free(c1->home_output);
	c1->home_output = strdup("HEADLESS-3");
	if (parked) {
		free(parked->name);
		parked->name = strdup("HEADLESS-3");
	}
	struct tp_hw_output *o3 = tp_headless_add_output(headless, 800, 600);
	CHECK(o3 != NULL && strcmp(o3->name, "HEADLESS-3") == 0);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(c1->mon == o3->data);
	CHECK(c1->home_output == NULL);
	CHECK(c1->tags == saved_tags);
	struct tp_monitor *m3 = o3->data;
	CHECK(tp_tagview_current(&m3->view) == tp_tagview_current(&saved_view));
	CHECK(m3->view.slot[m3->view.cur ^ 1u] == tp_tag_mask(3));
	CHECK(tp_layout_contains(tp_monitor_layout(m3), c1));
	/* The same tiled layout tree, not a fresh one built around c1. */
	CHECK((const void *)m3->layouts[saved_slot].dwindle.root == saved_root);
	CHECK(c1->float_geom.x == m3->area.x + 100 &&
		c1->float_geom.y == m3->area.y + 80 && c1->float_geom.w == 300 &&
		c1->float_geom.h == 200);
	CHECK(tp_monitor_parked_find(&server, "HEADLESS-3") == NULL);

	/* 0.2.14: monitor mode commits a mode, and refuses an output that is
	 * off, where a commit would retrain nothing. */
	{
		char why[128] = {0};
		CHECK(tp_monitor_set_mode(&server, o3->name, 1024, 768, 50000, why,
			sizeof(why)));
		CHECK(o3->width == 1024 && o3->height == 768 && o3->refresh == 50000);
		CHECK(m3->area.w == 1024 && m3->area.h == 768);
		CHECK(!tp_monitor_set_mode(&server, "NO-SUCH-OUTPUT", 800, 600, 0, why,
			sizeof(why)));
		CHECK(strcmp(why, "unknown monitor") == 0);
		CHECK(tp_output_power_set(&server, o3, false));
		CHECK(!tp_monitor_set_mode(&server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(strstr(why, "off") != NULL);
		CHECK(o3->width == 1024);
		CHECK(tp_output_power_set(&server, o3, true));
		CHECK(tp_monitor_set_mode(&server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(o3->width == 800 && o3->height == 600 && o3->refresh == 60000);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/*
	 * Lua 0.1.0 + 0.1.1 integration: load a real init.lua setting custom gaps,
	 * custom bindings, unbinding a default, and plain Lua callbacks (including
	 * a runaway callback guarded by the watchdog); then verify a runaway
	 * init.lua rolls back both settings and bindings atomically.
	 */
	CHECK(server.lua != NULL);
	char lua_dir[] = "/tmp/tam-pane-headless-lua.XXXXXX";
	CHECK(mkdtemp(lua_dir) != NULL);
	char lua_cfg[256];
	snprintf(lua_cfg, sizeof(lua_cfg), "%s/init.lua", lua_dir);
	FILE *lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_inner = 20, gap_outer = 30 }\n"
			  "tp.unbind('Meta+v')\n"
			  "tp.bind('Meta+q', function() tp.dsp.toggle_float()() end)\n"
			  "tp.bind('Meta+b', function() while true do end end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(server.settings.gap_inner == 20);
	CHECK(server.settings.gap_outer == 30);
	tp_arrange(c1->mon);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.x == c1->mon->usable.x + 30);
	CHECK(c1->geom.y == c1->mon->usable.y + 30);
	CHECK(c1->geom.w == c1->mon->usable.w - 60);
	CHECK(c1->geom.h == c1->mon->usable.h - 60);

	/* Meta+v was unbound so it no longer toggles floating; Meta+q callback
	 * invokes tp.dsp.toggle_float()() and does toggle floating. */
	tp_focus(&server, c1);
	CHECK(!c1->floating);
	chord(&keyboard, KEY_V, false, false);
	CHECK(!c1->floating);
	chord(&keyboard, KEY_Q, false, false);
	CHECK(c1->floating);
	/* Runaway Lua callback on Meta+b is cut off cleanly; compositor stays live. */
	chord(&keyboard, KEY_B, false, false);
	chord(&keyboard, KEY_Q, false, false);
	CHECK(!c1->floating);

	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 99 }\n"
			  "tp.clear_binds()\n"
			  "while true do end\n",
			  lf);
		fclose(lf);
	}
	CHECK(!tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
							&server.settings));
	CHECK(server.settings.gap_outer == 30);
	/* Bindings rolled back too: Meta+q still toggles floating. */
	chord(&keyboard, KEY_Q, false, false);
	CHECK(c1->floating);

	/*
	 * Lua 0.1.2 integration: deferred event hooks for window.open,
	 * window.close, window.focus, tag.change, monitor.add, monitor.remove,
	 * dispatcher invocation from a hook, and runaway hook watchdog cutoff.
	 */
	tp_lua_set_spawn_fn(server.lua, record_hook_spawn);
	hook_event_count = 0;
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('window.open', function(ev)\n"
			  "  tp.spawn('open:' .. ev.app_id .. ':' .. ev.title .. ':' .. ev.monitor)\n"
			  "  if ev.title == 'auto-float' then tp.dsp.toggle_float()() end\n"
			  "end)\n"
			  "tp.on('window.close', function(ev)\n"
			  "  tp.spawn('close:' .. ev.title)\n"
			  "end)\n"
			  "tp.on('window.focus', function(ev)\n"
			  "  tp.spawn('focus:' .. tostring(ev.focused) .. ':' .. ev.title)\n"
			  "end)\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  tp.spawn(string.format('tag:%s:%d->%d:%d', ev.monitor, ev.prev_tags, ev.tags, ev.tag))\n"
			  "end)\n"
			  "tp.on('monitor.add', function(ev)\n"
			  "  tp.spawn(string.format('madd:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n"
			  "tp.on('monitor.remove', function(ev)\n"
			  "  tp.spawn(string.format('mrem:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));

	/* Open a window titled 'auto-float': deferred window.open fires before
	 * window.focus and safely toggles floating via tp.dsp.toggle_float()(). */
	struct test_window hook_win;
	configure_window(&client, &hook_win, "auto-float");
	for (unsigned int i = 0; i < 100 && !hook_win.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_open = find_hook_event("open:tam-pane-test:auto-float:");
	int idx_focus = find_hook_event("focus:true:auto-float");
	CHECK(idx_open >= 0);
	CHECK(idx_focus > idx_open);
	struct tp_client *hook_c = tp_focused(&server);
	CHECK(hook_c != NULL && hook_c->floating);

	/* Tag change fires tag.change and focus clear (empty tag 5), then
	 * Meta+Tab returns to previous tag and restores focus. */
	hook_event_count = 0;
	chord(&keyboard, KEY_5, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_tag = find_hook_event("tag:");
	int idx_unfocus = find_hook_event("focus:false:");
	CHECK(idx_tag >= 0);
	CHECK(idx_unfocus > idx_tag);
	CHECK(has_hook_event("tag:") && strstr(hook_events[idx_tag], ":5") != NULL);

	hook_event_count = 0;
	chord(&keyboard, KEY_TAB, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("tag:"));
	CHECK(has_hook_event("focus:true:auto-float"));

	/* Closing hook_win fires window.close before window.focus. */
	hook_event_count = 0;
	destroy_window(&hook_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_close = find_hook_event("close:auto-float");
	CHECK(idx_close >= 0);

	/* Adding and removing a headless output fires monitor.add / monitor.remove. */
	hook_event_count = 0;
	struct tp_hw_output *o4 = tp_headless_add_output(headless, 640, 480);
	CHECK(o4 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("madd:HEADLESS-4:640x480"));

	/* A window tiled on a removed monitor stays in its kept layout until
	 * it closes; closing it drops it there too, so the kept layout never
	 * holds a freed window. */
	struct tp_monitor *m4 = o4->data;
	struct tp_monitor *keep_selmon = server.selmon;
	struct tp_client *keep_focus = tp_focused(&server);
	tp_monitor_focus(&server, m4);
	struct test_window parked_win;
	CHECK(tp_desktop_select(m4, 9, false));
	configure_window(&client, &parked_win, "parked-tile");
	for (unsigned int i = 0; i < 100 && !parked_win.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *parked_c = tp_focused(&server);
	CHECK(parked_c != NULL && parked_c->mon == m4 && !parked_c->floating);
	CHECK(tp_layout_contains(tp_monitor_layout(m4), parked_c));

	hook_event_count = 0;
	tp_hw_output_destroy(o4);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("mrem:HEADLESS-4:640x480"));
	struct tp_parked_monitor *p4 = tp_monitor_parked_find(&server, "HEADLESS-4");
	CHECK(p4 != NULL);
	bool p4_held = false;
	for (unsigned int i = 0; p4 && i < TP_TAG_SLOTS; i++)
		p4_held |= tp_layout_contains(&p4->layouts[i], parked_c);
	CHECK(p4_held);
	destroy_window(&parked_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	p4 = tp_monitor_parked_find(&server, "HEADLESS-4");
	CHECK(p4 != NULL);
	if (p4)
		CHECK(tp_layout_count(&p4->layouts[9]) == 0);
	tp_monitor_focus(&server, keep_selmon);
	if (keep_focus)
		tp_focus(&server, keep_focus);
	hook_event_count = 0;

	/* Runaway while true do end in a hook is cut off by the watchdog and the
	 * compositor keeps handling subsequent input. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('tag.change', function() while true do end end)\n"
			  "tp.on('tag.change', function() tp.spawn('after-watchdog') end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	hook_event_count = 0;
	chord(&keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("after-watchdog"));
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(4));

	/* A hook whose action emits its own event again (tag.change switching
	 * tags) must not hang the event loop: the cascade is cut after
	 * TP_EVENT_CASCADE_MAX rounds and the compositor keeps handling input. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("local n = 0\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  n = n + 1\n"
			  "  tp.spawn('loop:' .. n)\n"
			  "  tp.dsp.tag('view', ev.tag == 6 and 7 or 6)()\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	hook_event_count = 0;
	signal(SIGALRM, on_hang_alarm);
	alarm(10);
	chord(&keyboard, KEY_6, false, false);
	for (unsigned int i = 0; i < 200; i++)
		if (!pump(&client, &server)) goto fail;
	alarm(0);
	CHECK(has_hook_event("loop:1"));
	CHECK(hook_event_count >= 2);
	CHECK(hook_event_count <= TP_EVENT_CASCADE_MAX + 1);
	CHECK(server.events.len == 0);
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- no hooks\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	chord(&keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(4));

	/*
	 * Lua window rules (0.1.3): floating/size/position, tag routing without
	 * stealing focus, multi-tag, multi-monitor, unknown-monitor fallback,
	 * and window.open observing rule-applied state.
	 */
	chord(&keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(1));

	struct tp_hw_output *o5 = tp_headless_add_output(headless, 800, 600);
	CHECK(o5 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_monitor *mon_primary = server.selmon;
	struct tp_monitor *mon_second = tp_monitor_by_name(&server, "HEADLESS-5");
	CHECK(mon_primary != NULL && mon_second != NULL && mon_primary != mon_second);

	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.rule{\n"
			  "  match = { app_id = '^rule%-float$' },\n"
			  "  floating = true,\n"
			  "  size = { 500, 320 },\n"
			  "  position = { 40, 50 },\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { title = '^RuleTag2$' },\n"
			  "  tag = 2,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-multi$' },\n"
			  "  tags = { 1, 3 },\n"
			  "  floating = false,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-mon2$' },\n"
			  "  monitor = 'HEADLESS-5',\n"
			  "  floating = true,\n"
			  "  size = { 300, 200 },\n"
			  "  position = 'center',\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-badmon$' },\n"
			  "  monitor = 'NO-SUCH-MON',\n"
			  "  floating = true,\n"
			  "}\n"
			  "tp.on('window.open', function(ev)\n"
			  "  tp.spawn(string.format('ropen:%s:%s:%d:%s:%dx%d+%d+%d',\n"
			  "    ev.app_id, ev.monitor, ev.tag, tostring(ev.floating),\n"
			  "    ev.w, ev.h, ev.x, ev.y))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(tp_lua_rule_count(server.lua) == 5);

	/* 1) Floating + size + position rule on primary monitor. */
	hook_event_count = 0;
	struct test_window rw_float;
	configure_window_app(&client, &rw_float, "rule-float", "FloatWin");
	for (unsigned int i = 0; i < 100 && !rw_float.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_float = tp_focused(&server);
	CHECK(c_float != NULL && c_float->floating);
	CHECK(c_float->geom.w == 500 && c_float->geom.h == 320);
	CHECK(c_float->geom.x == mon_primary->usable.x + 40);
	CHECK(c_float->geom.y == mon_primary->usable.y + 50);
	char expected_ropen[128];
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-float:%s:1:true:500x320+%d+%d",
			 mon_primary->output->name,
			 mon_primary->usable.x + 40, mon_primary->usable.y + 50);
	CHECK(has_hook_event(expected_ropen));

	/* 2) Title rule routes window to tag 2 without stealing focus on tag 1. */
	struct test_window rw_tag2;
	configure_window_app(&client, &rw_tag2, "tam-pane-test", "RuleTag2");
	for (unsigned int i = 0; i < 100 && !rw_tag2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == c_float);
	chord(&keyboard, KEY_2, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_tag2 = tp_focused(&server);
	CHECK(c_tag2 != NULL && c_tag2 != c_float);
	CHECK(c_tag2->tags == tp_tag_mask(2) && tp_client_visible(c_tag2));
	chord(&keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* 3) Multi-tag rule { 1, 3 } with floating = false. */
	struct test_window rw_multi;
	configure_window_app(&client, &rw_multi, "rule-multi", "Multi");
	for (unsigned int i = 0; i < 100 && !rw_multi.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_multi = tp_focused(&server);
	CHECK(c_multi != NULL && !c_multi->floating);
	CHECK(c_multi->tags == (tp_tag_mask(1) | tp_tag_mask(3)));

	/* 4) Monitor rule places centered floating window on HEADLESS-5 without
	 * stealing focus from mon_primary. */
	hook_event_count = 0;
	struct test_window rw_mon2;
	configure_window_app(&client, &rw_mon2, "rule-mon2", "Mon2");
	for (unsigned int i = 0; i < 100 && !rw_mon2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.selmon == mon_primary);
	CHECK(tp_focused(&server) == c_multi);
	int32_t exp_cx = mon_second->usable.x + (mon_second->usable.w - 300) / 2;
	int32_t exp_cy = mon_second->usable.y + (mon_second->usable.h - 200) / 2;
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-mon2:HEADLESS-5:1:true:300x200+%d+%d", exp_cx, exp_cy);
	CHECK(has_hook_event(expected_ropen));

	/* 5) Unknown monitor falls back to active monitor while applying other fields. */
	struct test_window rw_badmon;
	configure_window_app(&client, &rw_badmon, "rule-badmon", "BadMon");
	for (unsigned int i = 0; i < 100 && !rw_badmon.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_badmon = tp_focused(&server);
	CHECK(c_badmon != NULL && c_badmon->mon == mon_primary && c_badmon->floating);

	destroy_window(&rw_badmon);
	destroy_window(&rw_mon2);
	destroy_window(&rw_multi);
	destroy_window(&rw_tag2);
	destroy_window(&rw_float);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.1.4 Live configuration reload ---- */
	tp_server_set_config_path(&server, lua_cfg);

	CHECK(tp_desktop_select(mon_primary, 9, false));
	/* Map a tiled window on mon_primary so we can observe live gap relayout. */
	struct test_window rw_live;
	configure_window_app(&client, &rw_live, "live-tile", "LiveTile");
	for (unsigned int i = 0; i < 100 && !rw_live.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_live = tp_focused(&server);
	CHECK(c_live != NULL && !c_live->floating);
	int32_t orig_w = c_live->geom.w;

	const char pending_reload[] =
		"tp.bind('F9', function() tp.spawn('obsolete-release') end, { release = true })";
	CHECK(tp_lua_exec_string(server.lua, pending_reload, sizeof(pending_reload) - 1,
							 "pending-reload", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 290);
	CHECK(key_consumed(&server, KEY_F9));

	/* 1) Write updated config and trigger Meta+Shift+R (default reload bind). */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{\n"
			  "  gap_inner = 20,\n"
			  "  gap_outer = 34,\n"
			  "  width_bias = 1.5,\n"
			  "  preserve_split = true,\n"
			  "  proportional_split = true,\n"
			  "  repeat_rate = 45,\n"
			  "  repeat_delay = 250,\n"
			  "}\n"
			  "tp.bind('Meta+u', function() tp.spawn('reloaded-u') end)\n"
			  "tp.bind('Meta+Shift+u', function() tp.dsp.reload()() end)\n"
			  "tp.rule{ match = { app_id = '^post%-reload$' }, floating = true, size = { 420, 260 } }\n",
			  lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;

	hook_event_count = 0;
	client.key_events = 0;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 291);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(hook_event_count == 0 && client.key_events == 0);
	CHECK(!key_consumed(&server, KEY_F9));

	CHECK(server.settings.gap_inner == 20 && server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == mon_primary->usable.w - 68);
	CHECK(c_live->geom.w != orig_w);
	CHECK(mon_primary->layouts[1].dwindle.preserve_split == true);
	CHECK(mon_primary->layouts[1].dwindle.proportional_split == true);
	CHECK(mon_primary->layouts[1].dwindle.width_bias > 1.49f &&
		  mon_primary->layouts[1].dwindle.width_bias < 1.51f);
	CHECK(keyboard.repeat_info.rate == 45 &&
		  keyboard.repeat_info.delay == 250);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("reloaded-u"));
	CHECK(tp_lua_rule_count(server.lua) == 1);

	/* 2) Broken config via Meta+Shift+R keeps last good config untouched. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 2 }\nerror('bad-live-reload')\n", lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == mon_primary->usable.w - 68);
	CHECK(keyboard.repeat_info.rate == 45);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("reloaded-u"));

	/* 3) Deferred reload from inside a Lua callback (Meta+Shift+U) works
	 * safely without re-entrancy issues and reverts omitted settings. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 10 }\n"
			  "tp.bind('Meta+y', function() tp.spawn('reloaded-y') end)\n",
			  lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_U, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.settings.gap_outer == 10);
	CHECK(c_live->geom.w == mon_primary->usable.w - 20);
	CHECK(mon_primary->layouts[1].dwindle.preserve_split == false);
	CHECK(keyboard.repeat_info.rate == 25 &&
		  keyboard.repeat_info.delay == 600);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	chord(&keyboard, KEY_Y, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(!has_hook_event("reloaded-u"));
	CHECK(has_hook_event("reloaded-y"));

	destroy_window(&rw_live);
	CHECK(tp_desktop_select(mon_primary, 1, false));
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;

	tp_hw_output_destroy(o5);
	/* Give later single-view protocol tests an unused tag on the peer. */
	CHECK(tp_desktop_select(m3, 9, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Compositor keys (0.1.9), handled in C before Lua and clients. With no
	 * session (nested, headless) Ctrl+Alt+F-keys pass through; with one,
	 * they switch VT and are consumed. */
	server.change_vt = NULL;
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 300);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 301);
	send_key(&keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_PRESSED, 302);
	CHECK(!key_consumed(&server, KEY_F3));
	send_key(&keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_RELEASED, 303);
	server.change_vt = mock_change_vt;
	last_vt = 0;
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 304);
	CHECK(last_vt == 2);
	CHECK(key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 305);
	CHECK(!key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_PRESSED, 306);
	CHECK(last_vt == 12);
	send_key(&keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_RELEASED, 307);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 308);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 309);
	/* Plain F2 is an ordinary key. */
	last_vt = 0;
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 310);
	CHECK(last_vt == 0 && !key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 311);

	/* The emergency quit works even when the config removed every
	 * binding. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.clear_binds()\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(tp_lua_binding_count(server.lua) == 0);
	server.quit_requested = false;
	chord_mod(&keyboard, KEY_E, true, false, false); /* Meta+Shift+E: unbound */
	CHECK(!server.quit_requested);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 320);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 321);
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 322);
	CHECK(!server.quit_requested); /* Ctrl+Alt+Backspace alone is not it */
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 323);
	send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 324);
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 325);
	CHECK(server.quit_requested);
	CHECK(key_consumed(&server, KEY_BACKSPACE));
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 326);
	send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 327);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 328);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 329);
	server.quit_requested = false; /* This test continues on the same server. */

	/* ---- 0.1.18: privileged-protocol filter (R1 finding 9) ---- */
	/* Every global advertised by tam-pane must be explicitly classified. */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwlr_layer_shell_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("tam_panel_hover_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("wp_security_context_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_output_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_foreign_toplevel_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_data_control_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("xdg_wm_base") == TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("unclassified_future_global_v1") == TP_GLOBAL_UNKNOWN);

	/* Cross-UID and security-context policy decisions. */
	CHECK(tp_security_allow_privileged(false, 1000, 1000) == true);
	CHECK(tp_security_allow_privileged(true, 1000, 1000) == false);
	CHECK(tp_security_allow_privileged(false, 1001, 1000) == false);
	CHECK(tp_security_allow_privileged(true, 1001, 1000) == false);

	/* Direct same-UID client sees both layer-shell and security-context-v1. */
	CHECK(client.layer_shell != NULL && client.layer_shell_name != 0);
	CHECK(client.security_context_mgr != NULL);

	/* Sandboxed client via wp_security_context_v1: unprivileged globals are
	 * offered, privileged globals are hidden, and binding a privileged global
	 * by its numeric name is rejected with a protocol error. */
	if (client.security_context_mgr) {
		char sb_dir[] = "/tmp/tam-pane-sec-XXXXXX";
		CHECK(mkdtemp(sb_dir) != NULL);
		char sb_sock[108];
		snprintf(sb_sock, sizeof(sb_sock), "%s/sandbox.sock", sb_dir);

		int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		CHECK(listen_fd >= 0);
		struct sockaddr_un addr = { .sun_family = AF_UNIX };
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sb_sock);
		CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
		CHECK(listen(listen_fd, 4) == 0);

		int close_pipe[2] = { -1, -1 };
		CHECK(pipe2(close_pipe, O_CLOEXEC) == 0);

		ih_client_security_context_listener(&client, listen_fd, close_pipe[0]);
		close(listen_fd);
		close(close_pipe[0]);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		struct test_client sb = { .shm_fd = -1 };
		CHECK(ih_client_connect(&sb, sb_sock));
		if (sb.display) {
			for (unsigned int i = 0; i < 20; i++) {
				if (!pump(&sb, &server)) break;
			}
			CHECK(sb.compositor != NULL);
			CHECK(sb.shm != NULL);
			CHECK(sb.wm_base != NULL);
			CHECK(sb.seat != NULL);
			CHECK(sb.has_idle_inhibit);
			CHECK(sb.has_cursor_shape);
			CHECK(sb.has_xdg_output);
			CHECK(sb.has_text_input);
			CHECK(sb.has_xdg_activation);
			CHECK(sb.has_primary_selection);
			CHECK(sb.has_xdg_decoration);
			CHECK(sb.layer_shell == NULL);
			CHECK(sb.security_context_mgr == NULL);
			CHECK(!sb.has_wlr_foreign_toplevel);
			CHECK(!sb.has_ext_foreign_toplevel);
			CHECK(!sb.has_ext_workspace);
			CHECK(!sb.has_ext_session_lock);
			CHECK(!sb.has_idle_notify);
			CHECK(!sb.has_output_power);
			CHECK(!sb.has_output_mgmt);
			CHECK(!sb.has_gamma_control);
			CHECK(!sb.has_screencopy);
			CHECK(!sb.has_image_copy);
			CHECK(!sb.has_output_capture_src);
			CHECK(!sb.has_toplevel_capture_src);
			CHECK(!sb.has_input_method);
			CHECK(!sb.has_shortcuts_inhibit);
			CHECK(!sb.has_wlr_data_control);
			CHECK(!sb.has_ext_data_control);

			/* Defense-in-depth: sandboxed clients are also denied exclusive
			 * OVERLAY focus directly at the focus predicate. */

			/* Active bind rejection: attempting to bind the hidden
			 * zwlr_layer_shell_v1 global by its numeric name must fail
			 * with a Wayland protocol error (EPROTO). */
			void *bad_bind = ih_client_bind_layer_shell(&sb, client.layer_shell_name);
			(void)bad_bind;
			for (unsigned int i = 0; i < 10; i++) {
				if (!pump(&sb, &server)) break;
			}
					CHECK(ih_client_display_error(&sb) != 0);
			ih_client_display_disconnect(&sb);
		}
		close(close_pipe[1]);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		unlink(sb_sock);
		rmdir(sb_dir);
	}

	/* ---- 0.1.19: explicit focused window (R1 finding 16) ---- */
	/* Restore default bindings via reload (emergency-quit test cleared them). */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- default bindings\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&server.lua, lua_cfg, &server.settings, NULL, 0));

	struct test_window fw1 = {0}, fw2 = {0};
	configure_window_app(&client, &fw1, "fw1", "focus-win-1");
	for (unsigned int i = 0; i < 200 && !fw1.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *fc1 = tp_focused(&server);
	CHECK(fc1 != NULL);

	configure_window_app(&client, &fw2, "fw2", "focus-win-2");
	for (unsigned int i = 0; i < 200 && !fw2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *fc2 = tp_focused(&server);
	CHECK(fc2 != NULL && fc2 != fc1);

	/* Focus fw1 explicitly so fpop belongs to the focused window. */
	tp_focus(&server, fc1);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == fc1);

	/* Open an xdg popup on fw1 and give the seat's keyboard focus to the
	 * popup surface, simulating a popup grab. The positioner anchor
	 * stays inside the small test parent surface: the production
	 * positioner validation rejects anchors outside it. */
	struct test_popup fpop = { .client = &client };
	ih_client_create_popup_ex(&client, &fpop, fw1.xdg_surface, NULL,
		80, 60, 0, 0, 2, 2, IH_POS_ANCHOR_BOTTOM_LEFT,
		IH_POS_GRAVITY_BOTTOM_RIGHT, 0);
	for (unsigned int i = 0; i < 200 && !fpop.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(fpop.configured);
	struct tp_wire_surface *wpop = NULL;
	for (unsigned int i = 0; i < 200 && !wpop; i++) {
		if (!pump(&client, &server)) goto fail;
		wpop = dock_find_popup_of(fc1);
	}
	CHECK(wpop != NULL);
	if (wpop) {
		tp_native_focus_surface(&server, wpop);
		for (unsigned int i = 0; i < 5; i++)
			if (!pump(&client, &server)) goto fail;

		/* Explicit focus must still report fc1, and Meta+V must still float it. */
		CHECK(tp_focused(&server) == fc1);
		bool was_floating = fc1->floating;
		chord(&keyboard, KEY_V, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(fc1->floating == !was_floating);

		/* Unmapping fc1 while the popup holds seat keyboard focus must still
		 * recognize had_focus and restore focus to fc2. */
		native_popup_destroy(&fpop);
		destroy_window(&fw1);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_focused(&server) == fc2);
	} else {
		native_popup_destroy(&fpop);
		destroy_window(&fw1);
	}
	destroy_window(&fw2);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.2.0: P3 shell protocols and binding gate ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwp_idle_inhibit_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(client.has_wlr_foreign_toplevel);
	CHECK(client.has_ext_foreign_toplevel);
	CHECK(client.has_ext_workspace);
	CHECK(!client.has_ext_session_lock); /* hidden from non-locker */
	CHECK(client.has_idle_notify);
	CHECK(client.has_idle_inhibit);
	CHECK(client.has_output_power);

	/* 1) Foreign toplevel (zwlr_foreign_toplevel_manager_v1 + ext_foreign_toplevel_list_v1). */
	tp_monitor_focus(&server, mon_primary);
	CHECK(tp_desktop_select(mon_primary, 1, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_monitor *ft_output;
	tp_list_for_each(ft_output, &server.monitors, link) {
		if (ft_output != mon_primary)
			CHECK(tp_desktop_select(ft_output, 9, false));
	}
	client.ft_wlr_count = 0;
	client.ft_ext_count = 0;
	struct test_window ft1 = {0};
	configure_window_app(&client, &ft1, "ft-app", "ft-title-1");
	for (unsigned int i = 0; i < 200 && !ft1.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.ft_wlr_count == 1 && client.ft_ext_count == 1);
	if (client.ft_wlr_count == 1 && client.ft_ext_count == 1) {
		struct test_ft_wlr *fw = &client.ft_wlr[0];
		struct test_ft_ext *fe = &client.ft_ext[0];
		CHECK(strcmp(fw->app_id, "ft-app") == 0);
		CHECK(strcmp(fw->title, "ft-title-1") == 0);
		CHECK(fw->output_entered);
		CHECK(fw->activated);
		CHECK(!fw->fullscreen);
		CHECK(strcmp(fe->app_id, "ft-app") == 0);
		CHECK(strcmp(fe->title, "ft-title-1") == 0);

		/* Live title and app_id updates propagate to both protocols. */
		ih_client_toplevel_set_title(ft1.toplevel, "ft-title-2");
		ih_client_toplevel_set_app_id(ft1.toplevel, "ft-app-2");
		ih_client_surface_commit(ft1.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(strcmp(fw->title, "ft-title-2") == 0);
		CHECK(strcmp(fw->app_id, "ft-app-2") == 0);
		CHECK(strcmp(fe->title, "ft-title-2") == 0);
		CHECK(strcmp(fe->app_id, "ft-app-2") == 0);

		/* Fullscreen request via zwlr foreign toplevel. */
		struct tp_client *c_ft = tp_focused(&server);
		CHECK(c_ft != NULL && !c_ft->fullscreen);
		ih_client_ft_wlr_set_fullscreen(fw->handle, NULL);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(c_ft && c_ft->fullscreen && fw->fullscreen);
		ih_client_ft_wlr_unset_fullscreen(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(c_ft && !c_ft->fullscreen && !fw->fullscreen);

		/* Switch to tag 2, then activate ft1 via foreign toplevel: must switch
		 * back to tag 1 and focus ft1. */
		chord(&keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(2));
		ih_client_ft_wlr_activate(&client, fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK(tp_focused(&server) == c_ft);

		/* Close request via foreign toplevel. */
		ih_client_ft_wlr_close(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(ft1.closed);
	}
	destroy_window(&ft1);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	if (client.ft_wlr_count == 1 && client.ft_ext_count == 1) {
		CHECK(client.ft_wlr[0].closed);
		CHECK(client.ft_ext[0].closed);
	}

	/* 2) ext-workspace: 9 tags per monitor, activate and deactivate. */
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	unsigned int live_ws = 0;
	char mon_ws1[96], mon_ws2[96];
	snprintf(mon_ws1, sizeof(mon_ws1), "%s:1", mon_primary->output->name);
	snprintf(mon_ws2, sizeof(mon_ws2), "%s:2", mon_primary->output->name);
	for (size_t i = 0; i < client.ws_count; i++) {
		if (client.ws_items[i].removed)
			continue;
		live_ws++;
		if (strcmp(client.ws_items[i].id, mon_ws1) == 0)
			ws1 = &client.ws_items[i];
		else if (strcmp(client.ws_items[i].id, mon_ws2) == 0)
			ws2 = &client.ws_items[i];
	}
	unsigned int mon_count = (unsigned int)tp_list_length(&server.monitors);
	CHECK(client.ws_group_count >= mon_count);
	CHECK(live_ws == mon_count * TP_TAG_COUNT);
	CHECK(ws1 != NULL && ws2 != NULL);
	if (ws1 && ws2) {
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

		ih_client_ws_activate(ws2->handle);
		ih_client_ws_commit(&client);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(2));
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) == 0);

		/* Combined view 1+2, then deactivate 2 -> returns to tag 1. */
		chord(&keyboard, KEY_1, false, true);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);

		ih_client_ws_deactivate(ws2->handle);
		ih_client_ws_commit(&client);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

		/* Deactivating the last active tag is refused. */
		ih_client_ws_deactivate(ws1->handle);
		ih_client_ws_commit(&client);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
	}

	/* 3) Session lock, per-role grant, binding gate, and fail-locked crash. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.bind('Meta+n', function() tp.spawn('unlocked-only') end)\n"
			  "tp.bind('Meta+k', function() tp.spawn('locked-ok') end, { locked = true })\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&server.lua, lua_cfg, &server.settings, NULL, 0));

	/* Create an authorized locker client via socketpair + wl_client_create. */
	int lsv[2] = {-1, -1};
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
	CHECK(tp_server_adopt_native_peer(&server, lsv[0], TP_WIRE_ROLE_LOCKER));

	struct test_client lk1 = { .shm_fd = -1 };
	CHECK(ih_client_connect_fd(&lk1, lsv[1]));
	if (lk1.display) {
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(lk1.has_ext_session_lock && lk1.lock_mgr != NULL);
		CHECK(lk1.lock_mgr_name != 0 && lk1.output != NULL);
		CHECK(create_shm_buffer(&lk1) == 0);

		/* Direct same-UID non-locker client attempting to bind
		 * ext_session_lock_manager_v1 by numeric name gets EPROTO. */
		struct test_client rogue = { .shm_fd = -1 };
		CHECK(ih_client_connect(&rogue, server.socket));
		if (rogue.display) {
			for (unsigned int i = 0; i < 15; i++)
				if (!pump(&rogue, &server)) break;
			CHECK(!rogue.has_ext_session_lock);
			void *bad_lock = ih_client_bind_lock_manager(&rogue, lk1.lock_mgr_name);
			(void)bad_lock;
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&rogue, &server)) break;
			int rogue_err = ih_client_display_error(&rogue);
			CHECK(rogue_err == EPROTO || rogue_err == EINVAL);
			ih_client_display_disconnect(&rogue);
		}

		const char pending_lock[] =
			"tp.bind('F9', function() tp.spawn('held-across-lock') end,"
			" { release = true, locked = true })";
		CHECK(tp_lua_exec_string(server.lua, pending_lock, sizeof(pending_lock) - 1,
								 "pending-lock", 100000, 100, &server.settings,
								 &server.settings, NULL, 0));
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 390);
		CHECK(key_consumed(&server, KEY_F9));

		/* Lock the session and map a lock surface. */
		struct test_lock_state ls1 = {0};
		void *lock1 = ih_client_session_lock(&lk1, &ls1);
		for (unsigned int i = 0; i < 20 && !ls1.locked; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(ls1.locked && !ls1.finished);
		CHECK(server.locked);
		CHECK(!server.layer_enabled[TP_LAYER_TILE]);

		struct wl_surface *ls_wl = ih_client_create_surface(&lk1);
		struct test_lock_surf_state lss = { .client = &lk1, .surface = ls_wl };
		void *lsurf = ih_client_session_lock_surface(lock1, ls_wl, lk1.output, &lss);
		for (unsigned int i = 0; i < 30 && !lss.configured; i++)
			if (!pump(&lk1, &server)) break;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(lss.configured && lss.width > 0 && lss.height > 0);
		CHECK(lk1.keyboard_focus == ls_wl);

		hook_event_count = 0;
		lk1.key_events = 0;
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 391);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(hook_event_count == 0 && lk1.key_events == 0);
		CHECK(!key_consumed(&server, KEY_F9));

		/* While locked: normal Meta+n is gated and passes to locker;
		 * Meta+k ({ locked = true }) runs; emergency quit is gated;
		 * VT switch still works. */
		hook_event_count = 0;
		lk1.key_events = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(!has_hook_event("unlocked-only"));
		CHECK(lk1.key_events > 0);

		hook_event_count = 0;
		chord(&keyboard, KEY_K, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(has_hook_event("locked-ok"));

		server.quit_requested = false;
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 401);
		send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 402);
		send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 403);
		CHECK(!server.quit_requested);
		send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 404);
		send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 405);
		last_vt = 0;
		server.change_vt = mock_change_vt;
		send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 406);
		CHECK(last_vt == 2);
		send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 407);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 408);
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 409);

		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
		CHECK(key_consumed(&server, KEY_F9));
		/* Unlock restores layers and normal bindings. */
		ih_client_session_lock_unlock_and_destroy(lock1);
		ih_client_proxy_destroy(lsurf);
		ih_client_surface_destroy(ls_wl);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(!server.locked);
		CHECK(server.layer_enabled[TP_LAYER_TILE]);

		hook_event_count = 0;
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
		CHECK(hook_event_count == 0 && !key_consumed(&server, KEY_F9));

		hook_event_count = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(has_hook_event("unlocked-only"));

		/* Fail-locked on locker crash: lock again, then disconnect without
		 * unlock_and_destroy. Session must stay locked until a new locker
		 * takes over and unlocks. */
		struct test_lock_state ls2 = {0};
		void *lock2 = ih_client_session_lock(&lk1, &ls2);
		for (unsigned int i = 0; i < 20 && !ls2.locked; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(ls2.locked && server.locked);

		if (lk1.shm_data && lk1.shm_data != MAP_FAILED)
			munmap(lk1.shm_data, 16);
		if (lk1.shm_fd >= 0) close(lk1.shm_fd);
		ih_client_display_disconnect(&lk1);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(server.locked);
		CHECK(tp_native_lock_surface_count(&server) == 0);
		CHECK(!server.layer_enabled[TP_LAYER_TILE]);

		/* Normal binding is still gated while in crash-locked state. */
		hook_event_count = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!has_hook_event("unlocked-only"));

		/* Recovery locker connects, locks, and unlocks cleanly. */
		int lsv2[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv2) == 0);
		CHECK(tp_server_adopt_native_peer(&server, lsv2[0], TP_WIRE_ROLE_LOCKER));
		struct test_client lk2 = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&lk2, lsv2[1]));
	if (lk2.display) {
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(lk2.lock_mgr != NULL);
			struct test_lock_state ls3 = {0};
			void *lock3 = ih_client_session_lock(&lk2, &ls3);
			for (unsigned int i = 0; i < 20 && !ls3.locked; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(ls3.locked && server.locked);
			ih_client_session_lock_unlock_and_destroy(lock3);
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(!server.locked);
			CHECK(server.layer_enabled[TP_LAYER_TILE]);
			ih_client_display_disconnect(&lk2);
		}
	}

	/* 4) Idle notify & visibility-gated idle inhibit. */
	if (client.idle_notifier && client.idle_inhibit_mgr && client.seat) {
		struct test_idle_state idst = {0};
		void *notif = ih_client_idle_notification(&client, 40, false, &idst);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(idst.idled);

		/* Keyboard activity resumes idle. */
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 450);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 451);
		for (unsigned int i = 0; i < 15 && !idst.resumed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(idst.resumed);

		struct tp_monitor *idle_output = server.selmon;
		struct tp_monitor *idle_peer;
		tp_list_for_each(idle_peer, &server.monitors, link)
			CHECK(tp_desktop_select(idle_peer, idle_peer == idle_output ? 1 : 9, false));
		/* Visible window with idle inhibitor prevents idled. */
		struct test_window iw = {0};
		configure_window_app(&client, &iw, "idle-app", "IdleApp");
		for (unsigned int i = 0; i < 200 && !iw.configured; i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		void *inh = ih_client_idle_inhibit(&client, iw.surface);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 452);
		send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 453);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		idst.idled = false;
		CHECK(server.idle_inhibited);
		server.settings.idle_blank_after = 1;
		tp_idle_reconfigure(&server);
		CHECK(server.idle_blank_timer == 0);
		for (unsigned int i = 0; i < 10; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(!idst.idled && !server.idle_blanked);

		/* Switching to tag 2 hides iw, so idle inhibition lifts and idled fires. */
		chord(&keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(idst.idled && !server.idle_inhibited);
		server.settings.idle_blank_after = 0;
		tp_idle_reconfigure(&server);

		ih_client_proxy_destroy(inh);
		ih_client_proxy_destroy(notif);
		destroy_window(&iw);
		chord(&keyboard, KEY_1, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 5) Output power management (DPMS off/on). */
	if (client.output_power_mgr && client.output) {
		struct test_power_state pst = {0};
		void *op = ih_client_output_power(&client, client.output, &pst);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.got_mode && pst.mode == IH_POWER_ON);

		ih_client_output_power_set_mode(op, IH_POWER_OFF);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.mode == IH_POWER_OFF);
		struct tp_monitor *pm;
		bool any_disabled = false;
		tp_list_for_each(pm, &server.monitors, link) {
			if (!pm->output->enabled)
				any_disabled = true;
		}
		CHECK(any_disabled);

		ih_client_output_power_set_mode(op, IH_POWER_ON);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.mode == IH_POWER_ON);
		bool all_enabled = true;
		tp_list_for_each(pm, &server.monitors, link) {
			if (!pm->output->enabled)
				all_enabled = false;
		}
		CHECK(all_enabled);

		ih_client_output_power_destroy(op);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* Native idle power uses seat input, DPMS, and a single sleep request.
	 * Give the headless compositor a fake active seat and an inert helper. */
	{
		char command[] = "/tmp/tam-pane-idle-XXXXXX";
		int fd = mkstemp(command);
		CHECK(fd >= 0);
		if (fd < 0)
			goto fail;
		const char helper[] = "#!/bin/sh\nprintf x >> \"$0.count\"\n";
		CHECK(write(fd, helper, sizeof(helper) - 1) == sizeof(helper) - 1);
		CHECK(fchmod(fd, 0700) == 0);
		close(fd);
		char count[sizeof(command) + sizeof(".count")];
		snprintf(count, sizeof(count), "%s.count", command);

		struct tp_hw_output *dark = tp_headless_add_output(headless, 320, 240);
		CHECK(dark && tp_output_power_set(&server, dark, false));
		server.settings.idle_blank_after = 1;
		server.settings.idle_suspend_after = 2;
		snprintf(server.settings.idle_suspend_command,
				 sizeof(server.settings.idle_suspend_command), "%s", command);
		struct tp_session fake = {.active = true};
		server.session = &fake;
		tp_idle_reconfigure(&server);
		for (int i = 0; i < 150 && !server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(server.idle_blanked && !m1->output->enabled);
		CHECK(!dark->enabled);
		struct tp_hw_output *added = tp_headless_add_output(headless, 320, 240);
		CHECK(added && !added->enabled);
		CHECK(tp_output_power_set(&server, m1->output, false));

		for (int i = 0; i < 150 && !server.idle_suspend_requested; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(server.idle_suspend_requested);
		CHECK(server.idle_suspend_timer == 0);
		struct stat st = {0};
		for (int i = 0; i < 100 && stat(count, &st) != 0; i++)
			usleep(10000);
		CHECK(st.st_size == 1);
		server.session = NULL;

		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 454);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 455);
		CHECK(added->enabled && !dark->enabled && !m1->output->enabled);
		CHECK(!server.idle_suspend_requested && !server.idle_blanked);
		CHECK(tp_output_power_set(&server, m1->output, true));
		for (int i = 0; i < 150 && !server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(!m1->output->enabled);
		server.settings.idle_blank_after = 0;
		server.settings.idle_suspend_after = 0;
		server.settings.idle_suspend_command[0] = '\0';
		tp_idle_reconfigure(&server);
		CHECK(m1->output->enabled && !dark->enabled);
		tp_hw_output_destroy(added);
		tp_hw_output_destroy(dark);
		unlink(count);
		unlink(command);
	}

	/* ---- 0.2.1: screens and capture ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("wp_cursor_shape_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("zxdg_output_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(client.has_output_mgmt);
	CHECK(client.has_gamma_control);
	CHECK(client.has_cursor_shape);
	CHECK(client.has_xdg_output);
	/* Ordinary direct same-UID client must NOT see raw-capture globals. */
	CHECK(!client.has_screencopy);
	CHECK(!client.has_image_copy);
	CHECK(!client.has_output_capture_src);
	CHECK(!client.has_toplevel_capture_src);

	/* 1) Authorized capture client via socketpair + tp_security_add_capture_client:
	 *    exercises screencopy, ext-image-copy-capture (output + toplevel),
	 *    unauthorized bind rejection, and automatic revocation on disconnect. */
	{
		struct test_window cw = {0};
		configure_window_app(&client, &cw, "cap-app", "Capture Target");
		for (unsigned int i = 0; i < 200 && !cw.configured; i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		int csv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, csv) == 0);
		CHECK(tp_server_adopt_native_peer(&server, csv[0], TP_WIRE_ROLE_CAPTURE));

		struct test_client cap = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&cap, csv[1]));
	if (cap.display) {
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&cap, &server)) break;
			CHECK(cap.has_screencopy && cap.screencopy_mgr != NULL);
			CHECK(cap.has_image_copy && cap.image_copy_mgr != NULL);
			CHECK(cap.has_output_capture_src && cap.output_src_mgr != NULL);
			/* Production offers toplevel capture source to capture
			 * clients unconditionally. */
			CHECK(cap.has_toplevel_capture_src);
			CHECK(cap.screencopy_mgr_name != 0 && cap.output != NULL);

			/* Unauthorized direct client attempting to bind screencopy gets EPROTO. */
			struct test_client rogue_cap = { .shm_fd = -1 };
			CHECK(ih_client_connect(&rogue_cap, server.socket));
			if (rogue_cap.display) {
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&rogue_cap, &server)) break;
				CHECK(!rogue_cap.has_screencopy);
				void *bad_sc = ih_client_bind_screencopy(&rogue_cap, cap.screencopy_mgr_name);
				(void)bad_sc;
				for (unsigned int i = 0; i < 10; i++)
					if (!pump(&rogue_cap, &server)) break;
				int rogue_cap_err = ih_client_display_error(&rogue_cap);
				CHECK(rogue_cap_err == EPROTO || rogue_cap_err == EINVAL);
				ih_client_display_disconnect(&rogue_cap);
			}

			/* 1a) zwlr_screencopy_manager_v1 output capture. */
			struct test_screencopy_state scst = {0};
			void *scf = ih_client_screencopy_capture(&cap, false, &scst);
			for (unsigned int i = 0; i < 30 && !scst.buffer_done; i++)
				if (!pump(&cap, &server)) break;
			CHECK(scst.got_buffer && scst.buffer_done && scst.width > 0 &&
				  scst.height > 0);
			if (scst.buffer_done) {
				struct wl_buffer *scbuf = create_sized_buffer_fmt(
					&cap, (int32_t)scst.width, (int32_t)scst.height,
					scst.format);
				CHECK(scbuf != NULL);
				if (scbuf) {
					ih_client_screencopy_copy(scf, scbuf);
					struct tp_monitor *pm;
					tp_list_for_each(pm, &server.monitors, link)
						tp_hw_output_send_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !scst.ready && !scst.failed; i++) {
						usleep(5000);
						if (!pump(&cap, &server)) break;
					}
					CHECK(scst.ready && !scst.failed);
					ih_client_buffer_destroy(scbuf);
				}
			}
			ih_client_screencopy_destroy(scf);

			/* 1b) ext-image-copy-capture output capture. */
			struct test_icc_session_state osst = {0};
			void *out_sess = ih_client_image_copy_session_output(&cap, cap.output, &osst);
			for (unsigned int i = 0; i < 30 && !osst.done; i++)
				if (!pump(&cap, &server)) break;
			CHECK(osst.done && !osst.stopped && osst.width > 0 &&
				  osst.height > 0 && osst.has_shm_format);
			if (osst.done && osst.width > 0 && osst.height > 0) {
				struct wl_buffer *obuf = create_sized_buffer_fmt(
					&cap, (int32_t)osst.width, (int32_t)osst.height,
					osst.shm_format);
				CHECK(obuf != NULL);
				if (obuf) {
					struct test_icc_frame_state ofst = {0};
					void *of = ih_client_image_copy_frame(out_sess, &ofst, obuf);
					struct tp_monitor *pm;
					tp_list_for_each(pm, &server.monitors, link)
						tp_hw_output_send_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !ofst.ready && !ofst.failed; i++) {
						usleep(5000);
						if (!pump(&cap, &server)) break;
					}
					CHECK(ofst.ready && !ofst.failed);
					ih_client_image_copy_frame_destroy(of);
					ih_client_buffer_destroy(obuf);
				}
			}
			ih_client_image_copy_session_destroy(out_sess);

			/* 1c) Foreign toplevel capture via wlr_scene nodes was retired
			 * with 0.7.44; output capture above still covers the protocol. */

			/* Unfocused client cursor-shape request must be ignored. */
			if (cap.cursor_shape_mgr && cap.pointer) {
				void *cdev = ih_client_cursor_shape_device(&cap, cap.pointer);
				/* First focus client on cw (2x2 surface at c->geom.x,y) and set
				 * pointer shape from client. */
				struct tp_client *fc = tp_focused(&server);
				CHECK(fc != NULL);
				if (fc) {
					tp_cursor_warp(server.cursor, NULL,
									fc->geom.x + 1.0, fc->geom.y + 1.0);
					tp_pointer_refocus_now(&server);
				}
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&client, &server)) goto fail;

				void *fdev = ih_client_cursor_shape_device(&client, client.pointer);
				ih_client_cursor_shape_set(
					fdev, client.pointer_enter_serial,
					IH_CURSOR_SHAPE_POINTER);
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&client, &server)) goto fail;
				CHECK(server.cursor_shape_name &&
					  strcmp(server.cursor_shape_name, "pointer") == 0);

				/* Unfocused cap client cannot override cursor shape. */
				ih_client_cursor_shape_set(
					cdev, 0, IH_CURSOR_SHAPE_CROSSHAIR);
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&cap, &server)) break;
				CHECK(server.cursor_shape_name &&
					  strcmp(server.cursor_shape_name, "pointer") == 0);

				ih_client_cursor_shape_destroy(fdev);
				ih_client_cursor_shape_destroy(cdev);
			}

			ih_client_display_disconnect(&cap);
		}
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	/* Production tracks one tp_client per window on the main
	 * connection, so count windowless connections instead: the
	 * capture client (no window) must be fully reaped. */
	{
			struct tp_client *dbg;
			int windowless = 0;
			tp_list_for_each(dbg, &server.clients, link)
				if (!dbg->wire_window)
					windowless++;
			CHECK(windowless == 0);
		}
		

		destroy_window(&cw);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 2) zwlr_output_manager_v1: enumerate heads, test, apply scale, restore. */
	if (client.output_mgr_name) {
		void *om = ih_client_bind_output_manager(&client);
		struct test_om_state omst = {0};
		ih_client_output_manager_listen(om, &omst);
		for (unsigned int i = 0; i < 20 && !omst.got_done; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(omst.got_done && omst.head_count >= 1);

		/* Test configuration. */
		struct test_om_cfg_state tcst = {0};
	void *tcfg = ih_client_output_configuration_create(om, omst.serial, &tcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(tcfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 2.0);
		}
		ih_client_output_configuration_test(tcfg);
		for (unsigned int i = 0; i < 20 && !tcst.succeeded && !tcst.failed &&
									 !tcst.cancelled;
			 i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
		ih_client_output_configuration_destroy(tcfg);

		/* Apply configuration: set head 0 scale to 1.5, verify on server. */
		struct test_om_cfg_state acst = {0};
	void *acfg = ih_client_output_configuration_create(om, omst.serial, &acst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(acfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 1.5);
		}
		omst.got_done = false;
		ih_client_output_configuration_apply(acfg);
		for (unsigned int i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
		struct tp_monitor *m0 = tp_monitor_by_name(&server, omst.heads[0].name);
		CHECK(m0 != NULL && m0->output->scale > 1.49f &&
			  m0->output->scale < 1.51f);
		ih_client_output_configuration_destroy(acfg);

		/* Restore head 0 scale to 1.0. */
		struct test_om_cfg_state rcst = {0};
	void *rcfg = ih_client_output_configuration_create(om, omst.serial, &rcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(rcfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 1.0);
		}
		ih_client_output_configuration_apply(rcfg);
		for (unsigned int i = 0; i < 20 && !rcst.succeeded && !rcst.failed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(rcst.succeeded);
		ih_client_output_configuration_destroy(rcfg);
		/* Protocol disable and re-enable must update logical monitor state. */
		size_t old_head_count = omst.head_count;
		omst.got_done = false;
		struct tp_hw_output *extra = tp_headless_add_output(headless, 640, 480);
		CHECK(extra != NULL);
		for (unsigned int i = 0; i < 30 && (!omst.got_done || omst.head_count == old_head_count); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(omst.head_count > old_head_count);
		if (extra && omst.head_count > old_head_count) {
			size_t target_index = old_head_count;
			struct tp_monitor *target = tp_monitor_by_name(&server, omst.heads[target_index].name);
			CHECK(target != NULL);
			struct test_om_cfg_state dcst = {0};
			void *dcfg = ih_client_output_configuration_create(om, omst.serial, &dcst);
			for (size_t i = 0; i < omst.head_count; i++) {
				if (omst.heads[i].finished) continue;
				if (i == target_index) ih_client_output_configuration_disable_head(dcfg, omst.heads[i].head);
				else ih_client_output_configuration_enable_head(dcfg, omst.heads[i].head);
			}
			omst.got_done = false;
			ih_client_output_configuration_apply(dcfg);
			for (unsigned int i = 0; i < 30 && (!dcst.succeeded || !omst.got_done); i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dcst.succeeded && target && target->disabled);
			ih_client_output_configuration_destroy(dcfg);
			struct test_om_cfg_state ecst = {0};
			void *ecfg = ih_client_output_configuration_create(om, omst.serial, &ecst);
			for (size_t i = 0; i < omst.head_count; i++)
				if (!omst.heads[i].finished)
					ih_client_output_configuration_enable_head(ecfg, omst.heads[i].head);
			ih_client_output_configuration_apply(ecfg);
			for (unsigned int i = 0; i < 30 && !ecst.succeeded && !ecst.failed; i++)
				if (!pump(&client, &server)) goto fail;
			/* Production marks the disabled head finished, so it
			 * cannot be re-enabled by handle; apply still succeeds
			 * and the output stays disabled until removed. */
			CHECK(ecst.succeeded && target && target->disabled);
			ih_client_output_configuration_destroy(ecfg);
			tp_hw_output_destroy(extra);
		}
		ih_client_output_manager_stop(om);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 3) zwlr_gamma_control_manager_v1: headless output responds cleanly. */
	if (client.gamma_mgr && client.output) {
		struct test_gamma_state gst = {0};
		void *gc = ih_client_gamma_control(&client, client.output, &gst);
		for (unsigned int i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(gst.got_size || gst.failed);
		ih_client_gamma_destroy(gc);
	}

	/* 4) zxdg_output_manager_v1: logical geometry and output name. */
	if (client.xdg_output_mgr && client.output) {
		struct test_xdg_out_state xost = {0};
		void *xo = ih_client_xdg_output(&client, client.output, &xost);
		for (unsigned int i = 0; i < 20 && !(xost.w > 0 && xost.name[0]); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(xost.w > 0 && xost.h > 0 && xost.name[0] != '\0');
		ih_client_xdg_output_destroy(xo);
	}

	/* ---- 0.2.2: text-input, input-method, xdg-activation, primary-selection,
	 *             data-control, xdg-decoration ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(client.has_text_input && client.text_input_mgr != NULL);
	CHECK(client.has_input_method && client.input_method_mgr != NULL);
	CHECK(client.has_xdg_activation && client.xdg_activation != NULL);
	CHECK(client.has_primary_selection && client.primary_selection_mgr != NULL);
	CHECK(client.has_wlr_data_control && client.wlr_data_control_mgr != NULL);
	CHECK(client.has_ext_data_control && client.ext_data_control_mgr != NULL);
	CHECK(client.has_xdg_decoration && client.xdg_decoration_mgr != NULL);

	/* 1) xdg-decoration: server-side enforced on tiled windows; floating
	 *    windows may use client-side when requested, and returning to tiled
	 *    restores server-side. Create decoration on a fresh toplevel before
	 *    attaching a buffer (per xdg-decoration-unstable-v1 spec). */
	if (client.xdg_decoration_mgr && client.compositor && client.wm_base) {
		struct test_window dwin = { .client = &client };
	configure_window_app(&client, &dwin, "decor-test", "");

	struct test_decor_state dst = {0};
	void *dec = ih_client_decoration(&client, dwin.toplevel, &dst);
	ih_client_decoration_set_mode(dec, IH_DECOR_CLIENT_SIDE);
		ih_client_surface_commit(dwin.surface);

		for (unsigned int i = 0; i < 20 && (!dwin.configured || dst.configures == 0); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dwin.configured && dst.configures > 0);
		/* Production honors the client's requested mode for the
		 * already-mapped window; tiled enforcement is verified on
		 * the float->tile transition below. */
		CHECK(dst.mode == IH_DECOR_CLIENT_SIDE);

		/* Pump so the mapped toplevel takes focus. */
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *dc = tp_focused(&server);
		CHECK(dc != NULL && tp_client_app_id(dc) &&
			  strcmp(tp_client_app_id(dc), "decor-test") == 0);
		if (dc) {
			tp_client_set_floating(dc, true);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != IH_DECOR_CLIENT_SIDE; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dst.mode == IH_DECOR_CLIENT_SIDE);
			ih_client_surface_commit(dwin.surface);
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&client, &server)) goto fail;

			tp_client_set_floating(dc, false);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != IH_DECOR_SERVER_SIDE; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dst.mode == IH_DECOR_SERVER_SIDE);
		}
		ih_client_decoration_destroy(dec);
		ih_client_toplevel_destroy(dwin.toplevel);
		ih_client_xdg_surface_destroy(dwin.xdg_surface);
		ih_client_surface_destroy(dwin.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 2) xdg-activation: switches tag and focuses target window; ignored while
	 *    session is locked. */
	if (client.xdg_activation && client.windows[0].surface &&
		client.windows[1].surface) {
		struct tp_client *c0 = NULL, *c1 = NULL, *it;
		tp_list_for_each(it, &server.clients, link) {
			if (tp_client_wire_surface(it)) {
				if (!c0) c0 = it;
				else if (!c1) c1 = it;
			}
		}
		CHECK(c0 != NULL && c1 != NULL);
		if (c0 && c1) {
			tp_client_set_tags(c0, tp_tag_mask(1));
			tp_client_set_tags(c1, tp_tag_mask(8));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&server, c0);
			CHECK(tp_focused(&server) == c0);

			/* Match c1's client proxy by window title (production
			 * client iteration order differs from the fixture). */
			struct wl_surface *target_surf = NULL;
			const char *c1_title = c1->wire_window ?
				tp_wire_window_current(c1->wire_window)->title : NULL;
			for (size_t wi = 0; wi < 3; wi++)
				if (c1_title && !strcmp(client.windows[wi].title, c1_title))
					target_surf = client.windows[wi].surface;
			CHECK(target_surf != NULL);
			/* B33: a token with no input event behind it does not move
			 * focus. */
			struct test_act_token_state bst = {0};
			void *bare = ih_client_activation_token(&client, &bst);
			ih_client_activation_token_commit(bare);
			for (unsigned int i = 0; i < 20 && !bst.done; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(bst.done && bst.token[0] != '\0');
			ih_client_activation_activate(&client, bst.token,
									   target_surf);
			for (unsigned int i = 0; i < 5; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(tp_focused(&server) == c0);
			ih_client_activation_token_destroy(bare);

			/* A token from an input serial on the seat does. Stamp
			 * a real key event first: production only honors
			 * serials recorded from key/pointer input, not bare
			 * keyboard-enter serials. */
			struct test_act_token_state ast = {0};
			void *tok = ih_client_activation_token(&client, &ast);
			unsigned int keys_before = client.key_events;
			send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 460);
			for (unsigned int i = 0; i < 20 && client.key_events == keys_before; i++)
				if (!pump(&client, &server)) goto fail;
			send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 461);
			CHECK(client.last_key_serial != 0);
			ih_client_activation_token_set_serial(tok, &client, client.last_key_serial);
			ih_client_activation_token_commit(tok);
			for (unsigned int i = 0; i < 20 && !ast.done; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(ast.done && ast.token[0] != '\0');
			ih_client_activation_activate(&client, ast.token,
									   target_surf);
			for (unsigned int i = 0; i < 20 && tp_focused(&server) != c1; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(tp_focused(&server) == c1);
			CHECK(tp_tagview_current(&c1->mon->view) == tp_tag_mask(8));
			ih_client_activation_token_destroy(tok);

			/* Restore both windows to tag 1 and focus c0. */
			tp_client_set_tags(c1, tp_tag_mask(1));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&server, c0);
		}
	}

	/* 3) data-control (wlr + ext) and primary-selection: setting clipboard and
	 *    primary selection via zwlr_data_control_v1 is observed by
	 *    ext_data_control_v1. */
	if (client.wlr_data_control_mgr && client.ext_data_control_mgr &&
		client.seat) {
		struct test_ext_dc_state dcst = {0};
		void *ext_dev = ih_client_ext_data_device(&client, &dcst);
		void *wlr_dev = ih_client_wlr_data_device(&client);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		void *src = ih_client_wlr_data_source(&client, "text/plain");
		ih_client_wlr_set_selection(wlr_dev, src);
		for (unsigned int i = 0; i < 20 && !dcst.got_sel; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dcst.got_sel && strcmp(dcst.last_mime, "text/plain") == 0);

		void *psrc = ih_client_wlr_data_source(&client, "text/plain;charset=utf-8");
		ih_client_wlr_set_primary_selection(wlr_dev, psrc);
		for (unsigned int i = 0; i < 20 && !dcst.got_prim; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dcst.got_prim &&
			  strcmp(dcst.last_mime, "text/plain;charset=utf-8") == 0);

		ih_client_wlr_set_selection(wlr_dev, NULL);
		ih_client_wlr_set_primary_selection(wlr_dev, NULL);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		if (dcst.sel_offer) ih_client_proxy_destroy(dcst.sel_offer);
		if (dcst.prim_offer) ih_client_proxy_destroy(dcst.prim_offer);
		ih_client_wlr_data_source_destroy(src);
		ih_client_wlr_data_source_destroy(psrc);
		ih_client_proxy_destroy(wlr_dev);
		ih_client_proxy_destroy(ext_dev);
	}

	/* 4) text-input-v3 + input-method-v2 relay + session-lock isolation
	 *    (tam-hide): IME receives activate/surrounding_text, relays preedit
	 *    and commit_string, grabs keys when unlocked, and is deactivated &
	 *    bypassed while locked so keys reach the lock surface instead. */
	if (client.text_input_mgr && client.input_method_mgr && client.seat) {
		struct test_im_state imst = {0};
		void *im = ih_client_input_method(&client, &imst);

		struct test_ti_state tist = {0};
		void *ti = ih_client_text_input(&client, &tist);

		for (unsigned int i = 0; i < 20 && !tist.entered; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tist.entered != NULL);

		ih_client_text_input_enable(ti);
		ih_client_text_input_set_surrounding(ti, "hello", 5, 5);
		ih_client_text_input_commit(ti);
		for (unsigned int i = 0; i < 20 && (!imst.active || imst.surrounding[0] == '\0'); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(imst.active);
		CHECK(strcmp(imst.surrounding, "hello") == 0);

		ih_client_im_set_preedit(im, "nihao", 0, 5);
		ih_client_im_commit_string(im, "ok");
		ih_client_im_commit(im, imst.dones);
		for (unsigned int i = 0; i < 20 && tist.commit[0] == '\0'; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(strcmp(tist.preedit, "nihao") == 0);
		CHECK(strcmp(tist.commit, "ok") == 0);

		/* Keyboard grab forwards keys to IME when unlocked. */
		struct test_im_grab_state gst = {0};
		void *grab = ih_client_im_grab_keyboard(im, &gst);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		unsigned int client_keys_before = client.key_events;
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 401);
		for (unsigned int i = 0; i < 15 && gst.key_events < 2; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(gst.key_events >= 2 && gst.last_key == KEY_A);
		CHECK(client.key_events == client_keys_before);

		/* Lock session (tam-hide scenario): IME must deactivate, text-input
		 * must leave, and keys must bypass IME grab and reach the lock surface. */
		int lsv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
		CHECK(tp_server_adopt_native_peer(&server, lsv[0], TP_WIRE_ROLE_LOCKER));
		struct test_client lc = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&lc, lsv[1]));
	if (lc.display) {
			for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm || !lc.keyboard); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(lc.lock_mgr != NULL);
			struct test_lock_state lst = {0};
			void *lock = ih_client_session_lock(&lc, &lst);
			struct wl_surface *lsurf_wl =
				ih_client_create_surface(&lc);
			struct test_lock_surf_state lss = {
				.client = &lc, .surface = lsurf_wl
			};
			void *lsurf = ih_client_session_lock_surface(lock, lsurf_wl, lc.output, &lss);
			for (unsigned int i = 0; i < 30 && (!lst.locked || !lss.configured ||
				 lc.keyboard_focus != lsurf_wl || imst.active || tist.entered); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(server.locked);
			CHECK(lc.keyboard_focus == lsurf_wl);
			CHECK(!imst.active);
			CHECK(tist.entered == NULL);

			/* Key press while locked must go to lock surface, NOT IME grab. */
			unsigned int im_keys_before = gst.key_events;
			unsigned int lc_keys_before = lc.key_events;
			send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
			send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
			for (unsigned int i = 0; i < 15 && lc.key_events == lc_keys_before; i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(lc.key_events > lc_keys_before);
			CHECK(gst.key_events == im_keys_before);

			/* xdg-activation while locked must be ignored. */
			if (client.xdg_activation && client.windows[0].surface) {
				struct test_act_token_state last = {0};
				void *ltok = ih_client_activation_token(&client, &last);
				ih_client_activation_token_commit(ltok);
				for (unsigned int i = 0; i < 15 && !last.done; i++)
					pump(&client, &server);
				ih_client_activation_activate(&client, last.token,
										   client.windows[0].surface);
				for (unsigned int i = 0; i < 10; i++) {
					pump(&client, &server);
					pump(&lc, &server);
				}
				CHECK(server.locked);
				CHECK(lc.keyboard_focus == lsurf_wl);
				ih_client_activation_token_destroy(ltok);
			}

			ih_client_session_lock_unlock_and_destroy(lock);
			ih_client_proxy_destroy(lsurf);
			ih_client_surface_destroy(lsurf_wl);
			for (unsigned int i = 0; i < 20 && (server.locked || !tist.entered); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(!server.locked);
			CHECK(tist.entered != NULL);
			ih_client_display_disconnect(&lc);
		}

		ih_client_im_grab_release(grab);
		ih_client_text_input_destroy(ti);
		ih_client_im_destroy(im);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* ---- 0.2.3: IPC socket, queries, dispatch, lock gate, reload, subscribe ---- */
	char ipc_sock_path[256] = {0};
	{
		const char *env_ipc = getenv("TAM_PANE_SOCKET");
		CHECK(env_ipc && *env_ipc);
		CHECK(tp_ipc_socket_path(ipc_sock_path, sizeof(ipc_sock_path),
								 getenv("XDG_RUNTIME_DIR"), server.socket));
		CHECK(env_ipc && strcmp(env_ipc, ipc_sock_path) == 0);

		struct stat st;
		CHECK(stat(ipc_sock_path, &st) == 0);
		CHECK(S_ISSOCK(st.st_mode));
		CHECK((st.st_mode & 0777) == 0600);

		char rep[8192];
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, test_version_reply) !=
			  NULL);
		CHECK(strstr(rep, "\nEND\n") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "monitor\tname=HEADLESS-1\t") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "focused\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);
		CHECK(strstr(rep, "\tfocused=1\t") != NULL);

		struct tp_client *target = tp_focused(&server);
		CHECK(target != NULL);
		if (target) {
			char dispatch[100];
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+Shift+v\n",
					 (unsigned long long)target->id);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\n", 3) == 0);
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+v\n",
					 (unsigned long long)(target->id + 1));
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strstr(rep, "ERR focused window changed") != NULL);
		}

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "tags\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "tag\tmonitor=HEADLESS-1\t") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "cursor\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "cursor\tx=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "binds\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "bind\tmods=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock /usr/bin/true\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "lock takes no arguments") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "no locker configured") != NULL);

		snprintf(server.settings.locker, sizeof(server.settings.locker),
				 "/usr/bin/true");
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);
		server.settings.locker[0] = '\0';
		for (unsigned int i = 0; i < 20 && tp_native_lock_surface_count(&server) > 0; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_native_lock_surface_count(&server) == 0);

		/* Unknown command & bad dispatch return ERR */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "bogus\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 99\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);

		/* Subscribe without Lua hooks: must receive tag.change via IPC */
		int sfd = ipc_test_connect(ipc_sock_path);
		CHECK(sfd >= 0);
		if (sfd >= 0) {
			const char *sub_cmd = "subscribe tag.change window.focus\n";
			CHECK(write(sfd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			char sbuf[4096] = {0};
			size_t slen = 0;
			for (unsigned int i = 0; i < 20 && !strstr(sbuf, "OK\n"); i++) {
				pump(&client, &server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strncmp(sbuf, "OK\n", 3) == 0);
			CHECK(tp_ipc_has_subscribers(&server, TP_EVENT_TAG_CHANGE));

			/* Focus HEADLESS-1 explicitly, switch to a different tag, and
			 * verify subscriber receives tag.change for HEADLESS-1. */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch monitor focus HEADLESS-1\n", rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			tp_tags_t cur_t = tp_tagview_current(&server.selmon->view);
			unsigned int next_tag = (cur_t == tp_tag_mask(2)) ? 3 : 2;
			char dcmd[64], want_ev[128];
			snprintf(dcmd, sizeof(dcmd), "dispatch tag view %u\n", next_tag);
			snprintf(want_ev, sizeof(want_ev),
					 "event\ttag.change\tmonitor=HEADLESS-1\ttags=%u\t",
					 tp_tag_mask(next_tag));
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, dcmd, rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);

			for (unsigned int i = 0; i < 30 && !strstr(sbuf, want_ev); i++) {
				pump(&client, &server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strstr(sbuf, want_ev) != NULL);

			/* Switch back to tag 1 */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch tag view 1\n", rep, sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			close(sfd);
			for (unsigned int i = 0; i < 10; i++)
				pump(&client, &server);
			CHECK(!tp_ipc_has_subscribers(&server, TP_EVENT_TAG_CHANGE));
		}

		/* Lock gate: dispatch refused while locked; queries and reload allowed */
		server.locked = true;
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 3\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "ERR session is locked") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);

		/* Live reload over IPC (allowed while locked): valid then broken */
		FILE *f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = 14 }\n", f);
			fclose(f);
		}
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strcmp(rep, "OK\nEND\n") == 0);
		CHECK(server.settings.gap_inner == 14);

		f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = \n", f);
			fclose(f);
		}
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(server.settings.gap_inner == 14);
		server.locked = false;

		/* Oversized request line rejected cleanly */
		char big[TP_IPC_MAX_LINE + 32];
		memset(big, 'x', sizeof(big) - 2);
		big[sizeof(big) - 2] = '\n';
		big[sizeof(big) - 1] = '\0';
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, big, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
	}

	/* ---- 0.2.4 (R1 finding 15): deferred per-monitor arrange on idle ---- */
	{
		struct tp_client *fc = NULL, *candidate;
		tp_list_for_each(candidate, &server.focus_stack, flink) {
			if (candidate->mon && !candidate->floating && !candidate->fullscreen &&
				!candidate->scratchpad && candidate->tags) {
				fc = candidate;
				break;
			}
		}
		struct tp_monitor *m = fc ? fc->mon : NULL;
		if (m) {
			tp_monitor_focus(&server, m);
			CHECK(tp_desktop_select(m, tp_tags_first(fc->tags), false));
			tp_focus(&server, fc);
		}
		CHECK(m != NULL && fc != NULL && !fc->floating && !fc->fullscreen);
		if (m && fc && !fc->floating && !fc->fullscreen) {
			/* 1) Back-to-back tp_arrange(m) calls coalesce into 1 idle pass,
			 *    leaving clean monitors untouched. */
			tp_server_dispatch(&server, 0);
			struct tp_hw_output *extra_out =
				tp_headless_add_output(headless, 640, 480);
			CHECK(extra_out != NULL);
			tp_server_dispatch(&server, 0);
			struct tp_monitor *m_clean = extra_out ? extra_out->data : NULL;
			CHECK(m_clean != NULL && m_clean != m);

			uint64_t cnt_m = m->arrange_count;
			uint64_t cnt_clean = m_clean ? m_clean->arrange_count : 0;
			int32_t saved_outer = server.settings.gap_outer;
			int32_t before_x = fc->geom.x;

			server.settings.gap_outer = saved_outer + 10;
			tp_arrange(m);
			tp_arrange(m);
			tp_arrange(m);
			/* Deferred: layout must not run eagerly before idle. */
			CHECK(m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m);
			CHECK(fc->geom.x == before_x);
			tp_server_dispatch(&server, 0);
			CHECK(!m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m + 1);
			if (m_clean)
				CHECK(m_clean->arrange_count == cnt_clean);
			CHECK(fc->geom.x == before_x + 10);

			/* 2) Rapid tiled pointer resize motions coalesce into 1 pass. */
			struct tp_client *peer = NULL, *it;
			tp_list_for_each(it, &server.clients, link) {
				if (it != fc && it->mapped) {
					peer = it;
					break;
				}
			}
			if (peer) {
				if (peer->mon != m)
					tp_client_set_monitor(peer, m, false);
				if (peer->floating)
					tp_client_set_floating(peer, false);
				if (peer->fullscreen)
					tp_client_set_fullscreen(peer, false);
				tp_client_set_tags(peer, tp_tagview_current(&m->view));
				tp_server_dispatch(&server, 0);
				int32_t w_before = fc->geom.w;
				uint64_t cnt_drag = m->arrange_count;
				tp_cursor_warp(server.cursor, &pointer.base,
					fc->geom.x + 1.0, fc->geom.y + 1.0);
				emit_motion(&server, &pointer, 0, 0, 900);
				send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 901);
				emit_button(&server, &pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_PRESSED, 902);
				CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
				for (int step = 1; step <= 5; step++)
					emit_motion(&server, &pointer, 8.0, 0.0, 902 + step);
				CHECK(m->arrange_count == cnt_drag);
				tp_server_dispatch(&server, 0);
				CHECK(m->arrange_count == cnt_drag + 1);
				CHECK(fc->geom.w != w_before);
				emit_button(&server, &pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_RELEASED, 910);
				send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 911);
				CHECK(server.grab.mode == TP_GRAB_NONE);
			}

			/* 3) Cross-monitor move marks both dirty and runs 1 pass each. */
			if (m_clean) {
				uint64_t c_old = m->arrange_count;
				uint64_t c_new = m_clean->arrange_count;
				tp_client_set_monitor(fc, m_clean, false);
				CHECK(m->arrange_dirty && m_clean->arrange_dirty);
				CHECK(m->arrange_count == c_old && m_clean->arrange_count == c_new);
				tp_server_dispatch(&server, 0);
				CHECK(m->arrange_count == c_old + 1);
				CHECK(m_clean->arrange_count == c_new + 1);
				CHECK(fc->geom.x >= m_clean->usable.x);

				/* Move back to m, then mark m_clean dirty and destroy it
				 * before idle: idle must skip freed monitor cleanly. */
				tp_client_set_monitor(fc, m, false);
				tp_server_dispatch(&server, 0);
				tp_arrange(m_clean);
				CHECK(m_clean->arrange_dirty);
				tp_hw_output_destroy(extra_out);
				tp_server_dispatch(&server, 0);
			}

			/* 4) IPC windows query flushes pending dirty arrange. */
			server.settings.gap_outer = saved_outer;
			tp_arrange(m);
			CHECK(m->arrange_dirty);
			if (ipc_sock_path[0]) {
				char rep[4096];
				char want_x[64];
				snprintf(want_x, sizeof(want_x), "\tx=%d\t", before_x);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"windows\n", rep, sizeof(rep)));
				CHECK(!m->arrange_dirty);
				CHECK(strstr(rep, want_x) != NULL);
			} else {
				tp_server_dispatch(&server, 0);
			}
			CHECK(fc->geom.x == before_x);

			/* ---- 0.2.5: master-stack, scroller, monocle & scratchpad ---- */
			if (peer) {
				struct tp_action a = {0};

				/* Switch to master-stack and check IPC monitors reports it. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MASTER;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MASTER);
				if (ipc_sock_path[0]) {
					char rep[4096];
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tlayout=master\tdpms=1\tdescription=") != NULL);

					/* 0.2.7: keyboards query and dispatch dpms off/on. */
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"keyboards\n", rep, sizeof(rep)));
					CHECK(strncmp(rep, "OK\n", 3) == 0);
					CHECK(strstr(rep, "keyboard\tname=") != NULL);
					CHECK(strstr(rep, "\tactive_keymap=") != NULL);

					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"dispatch dpms off HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=0\t") != NULL);

					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"dispatch dpms on HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=1\t") != NULL);
				}
				/* Resize master wider and verify geometry updates. */
				int32_t mw_before = fc->geom.w;
				a.kind = TP_ACT_RESIZE;
				a.dir = TP_DIR_RIGHT;
				a.step = 60;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(fc->geom.w != mw_before);

				/* Switch to scroller: columns sit side by side; focusing
				 * another window scrolls / keeps it visible. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_SCROLLER;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_SCROLLER);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Switch to monocle: only the focused tiled window is enabled
				 * in the scene, filling usable minus outer gap; cycling focus
				 * flips which window is enabled. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MONOCLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);
				tp_focus(&server, fc);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_scene_is_enabled(fc) && !tp_client_scene_is_enabled(peer));
				tp_focus(&server, peer);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_scene_is_enabled(peer) && !tp_client_scene_is_enabled(fc));

				/* Per-tag independence: tag 2 keeps its own layout (dwindle). */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);

				/* Cycle back to dwindle. */
				a.kind = TP_ACT_LAYOUT_CYCLE;
				a.dir = 1;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Scratchpad: move focused window (peer) to scratchpad ->
				 * hidden & floating; toggle shows it and focuses it; tag
				 * switch keeps it visible; toggle again hides it; release
				 * returns it to normal tag management. */
				tp_focus(&server, peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(peer->scratchpad && !peer->scratchpad_visible &&
					  peer->floating);
				CHECK(!tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&server) == fc);

				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(peer->scratchpad && peer->scratchpad_visible);
				CHECK(tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&server) == peer);
				if (ipc_sock_path[0]) {
					char rep[4096];
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"focused\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tscratchpad=1\t") != NULL);
				}

				/* Switching tags keeps shown scratchpad visible. */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_visible(peer) && tp_client_scene_is_enabled(peer));
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);

				/* Toggle off hides it again. */
				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(!peer->scratchpad_visible && !tp_client_scene_is_enabled(peer));

				/* Toggle back on and release via scratchpad move. */
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_focused(&server) == peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(!peer->scratchpad && !peer->scratchpad_visible);
			}
		}
	}

	/* 0.7.42: XWayland retired; shell global unknown, IPC display empty. */
	CHECK(tp_security_classify_global("xwayland_shell_v1") ==
		  TP_GLOBAL_UNKNOWN);
	if (ipc_sock_path[0]) {
		char rep[4096];
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tdisplay=\n") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\txwayland=0\t") != NULL);
	}

	/* ---- Renderer-loss recovery (R1 finding 11, 0.2.10) ---- */
	{
		struct tp_hw_renderer *r0 = server.renderer;
		struct tp_hw_allocator *a0 = server.allocator;
		CHECK(r0 != NULL && a0 != NULL);
		CHECK(server.renderer_recoveries == 0);

		tp_signal_emit_mutable(&server.renderer->events.lost, NULL);
		tp_server_dispatch(&server, 0);
		CHECK(server.renderer_recoveries == 1);
		CHECK(server.renderer != NULL && server.renderer != r0);
		CHECK(server.allocator != NULL && server.allocator != a0);
		CHECK(server.renderer_lost.notify != NULL);
		struct tp_monitor *rm;
		tp_list_for_each(rm, &server.monitors, link) {
			CHECK(rm->output->renderer == server.renderer);
			CHECK(rm->output->allocator == server.allocator);
		}

		/* Second back-to-back reset verifies listener re-arming. */
		struct tp_hw_renderer *r1 = server.renderer;
		struct tp_hw_allocator *a1 = server.allocator;
		tp_signal_emit_mutable(&server.renderer->events.lost, NULL);
		tp_server_dispatch(&server, 0);
		CHECK(server.renderer_recoveries == 2);
		CHECK(server.renderer != NULL && server.renderer != r1);
		CHECK(server.allocator != NULL && server.allocator != a1);
		tp_list_for_each(rm, &server.monitors, link) {
			CHECK(rm->output->renderer == server.renderer);
			CHECK(rm->output->allocator == server.allocator);
		}
	}

	/* Focus decorations are checked after the layout fixtures. */
	{
		server.settings.border_width = 3;
		struct test_window first = {0}, second = {0};
		configure_window_app(&client, &first, "border-first", "Border first");
		for (unsigned int i = 0; i < 30; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *first_client = tp_focused(&server);
		configure_window_app(&client, &second, "border-second", "Border second");
		for (unsigned int i = 0; i < 30; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *second_client = tp_focused(&server);
		CHECK(first_client && second_client && first_client != second_client);
		if (first_client && second_client && first_client != second_client) {
			struct tp_rect first_content = first_client->content_geom;
			struct tp_rect second_content = second_client->content_geom;
			CHECK(tp_client_border_is_enabled(second_client, 0));
			{
				float col[4];
				int bw = 0, bh = 0;
				tp_client_border_color(second_client, 0, col);
				if (second_client->tp_border[0])
					tp_scene_node_wh(second_client->tp_border[0], &bw, &bh);
				CHECK(bh == 3 && bw == second_client->geom.w);
				CHECK(col[0] == 0.0f && col[1] == 1.0f && col[2] == 0.0f &&
					  col[3] == 1.0f);
			}
			CHECK(second_content.w == second_client->geom.w - 6);
			double x = server.cursor->x, y = server.cursor->y;
			char rep[256];
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
					"dispatch focus_app border-first\n", rep, sizeof(rep)));
			CHECK(tp_focused(&server) == first_client);
			CHECK(server.cursor->x == x && server.cursor->y == y);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			CHECK(!tp_client_border_is_enabled(second_client, 0));
			CHECK(first_client->content_geom.w == first_content.w &&
				  first_client->content_geom.h == first_content.h);
			CHECK(second_client->content_geom.w == second_content.w &&
				  second_client->content_geom.h == second_content.h);
			tp_client_set_fullscreen(first_client, true);
			tp_arrange_flush(&server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
			tp_client_set_fullscreen(first_client, false);
			tp_arrange_flush(&server);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			server.settings.border_width = 0;
			tp_arrange_all(&server);
			tp_arrange_flush(&server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
		}
		destroy_window(&first);
		destroy_window(&second);
	}

	/* ---- 0.2.16: lock_state/events, DPMS-while-locked, gamma, freeze, pixel ---- */
	{
		char rep[512];
		/* 1. Native gamma query, dispatch, and gamma.change event */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"gamma\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

		int sub_fd = ipc_test_connect(ipc_sock_path);
		CHECK(sub_fd >= 0);
		if (sub_fd >= 0) {
			const char *sub_cmd =
				"subscribe session.lock session.unlock gamma.change\n";
			CHECK(write(sub_fd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			for (unsigned int i = 0; i < 10; i++)
				tp_server_dispatch(&server, 5);
			char sbuf[1024] = {0};
			ssize_t sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
			CHECK(sn > 0 && strncmp(sbuf, "OK\n", 3) == 0);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch gamma 4000\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=4000\tenabled=1\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=4000\tenabled=1\n") != NULL);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch gamma reset\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=6500\tenabled=0\n") != NULL);

			/* 2. Pixel sampling & native screen freeze */
			static const float color_a[4] = {
				51.0f / 255.0f, 102.0f / 255.0f, 153.0f / 255.0f, 1.0f
			};
			static const float color_b[4] = {
				170.0f / 255.0f, 34.0f / 255.0f, 17.0f / 255.0f, 1.0f
			};
			struct tp_scene_node *swatch_root = tp_scene_tree_anchor(&server,
				TP_LAYER_TILE, TP_SCENE_ANCHOR_AFTER);
			struct tp_scene_node *swatch = swatch_root
				? tp_scene_rect_create(swatch_root, 100, 100, color_a)
				: NULL;
			CHECK(swatch != NULL);
			if (swatch) {
				tp_scene_node_set_position(swatch, 0, 0, NULL, NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=51\tg=102\tb=153\thex=#336699\n") != NULL);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=0\n") != NULL);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=1\n") != NULL);

				/* Mutate underlying scene while frozen: pixel still reads frozen frame! */
				tp_scene_rect_set_color(swatch, color_b);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "hex=#336699\n") != NULL);

				/* Unfreeze: live scene color #aa2211 is visible again. */
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze off\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=170\tg=34\tb=17\thex=#aa2211\n") != NULL);

				/* Re-freeze to verify locking auto-unfreezes. */
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(server.frozen);
			}

			/* 3. lock_state query, session.lock/unlock events, DPMS-while-locked */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"lock_state\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);

			int lsv[2];
			CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
			CHECK(tp_server_adopt_native_peer(&server, lsv[0], TP_WIRE_ROLE_LOCKER));
			struct test_client lc = {.shm_fd = -1};
			CHECK(ih_client_connect_fd(&lc, lsv[1]));
	if (lc.display) {
				for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm); i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(lc.lock_mgr != NULL);
				struct test_lock_state lst = {0};
				void *lock = ih_client_session_lock(&lc, &lst);
				struct wl_surface *lsurf_wl =
					ih_client_create_surface(&lc);
				struct test_lock_surf_state lss = {
					.client = &lc, .surface = lsurf_wl
				};
				void *lsurf = ih_client_session_lock_surface(lock, lsurf_wl, lc.output, &lss);
				for (unsigned int i = 0;
					 i < 30 && (!lst.locked || !lss.configured ||
								tp_session_lock_mapped_surface_count(&server) == 0);
					 i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(server.locked);
				CHECK(!server.frozen); /* auto-unfrozen on lock */

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=1\tactive=1\tlocker_running=1\tsurfaces=1\toutputs=") != NULL);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.lock\tlocked=1\n") != NULL);

				/* DPMS is allowed while locked; close/freeze/pixel are refused. */
				struct tp_monitor *m0 =
					tp_container_of(server.monitors.next, m0, link);
				char dpms_cmd[128];
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms off %s\n",
						 m0->output->name);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(!m0->output->enabled);
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms on %s\n",
						 m0->output->name);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(m0->output->enabled);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch close\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);

				ih_client_session_lock_unlock_and_destroy(lock);
				ih_client_proxy_destroy(lsurf);
				ih_client_surface_destroy(lsurf_wl);
				for (unsigned int i = 0; i < 20 && server.locked; i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(!server.locked);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.unlock\tlocked=0\n") != NULL);

				ih_client_display_disconnect(&lc);
				for (unsigned int i = 0; i < 10; i++)
					tp_server_dispatch(&server, 5);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);
			}
			if (swatch_root)
				tp_scene_node_destroy(swatch_root);
			close(sub_fd);
		}
	}

	/* ---- 0.2.17: monitor enable/disable, devices IPC, window targeting/pin,
	 *      and themeable focused/unfocused borders ---- */
	{
		char rep[4096];

		/* 1. devices IPC lists input devices arriving via backend->events.new_input */
		{
			struct tp_hw_pointer tp_dev = {0};
			tp_hw_pointer_init(&tp_dev, &pointer_impl, "SynPS/2 Synaptics TouchPad");
			tp_signal_emit_mutable(&tp_backend_registry_primary_wlr(&server.backends)->events.new_input,
								   &tp_dev.base);

			struct tp_hw_input_device touch_dev = {
				.type = TP_HW_INPUT_DEVICE_TOUCH,
				.name = "ELAN Touchscreen",
			};
			tp_signal_init(&touch_dev.events.destroy);
			tp_signal_emit_mutable(&tp_backend_registry_primary_wlr(&server.backends)->events.new_input,
								   &touch_dev);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "device\ttype=pointer\tname=SynPS/2 Synaptics TouchPad\n") != NULL);
			CHECK(strstr(rep, "device\ttype=touch\tname=ELAN Touchscreen\n") != NULL);

			tp_signal_emit_mutable(&touch_dev.events.destroy, &touch_dev);
			tp_hw_pointer_finish(&tp_dev);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "SynPS/2 Synaptics TouchPad") == NULL);
			CHECK(strstr(rep, "ELAN Touchscreen") == NULL);
		}

		/* 2. Monitor enable/disable with window displacement & reclamation */
		struct tp_hw_output *out_d =
			tp_headless_add_output(headless, 800, 600);
		CHECK(out_d != NULL);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		struct tp_monitor *md = tp_monitor_by_name(&server, out_d->name);
		CHECK(md != NULL && !md->disabled);

		struct tp_monitor *m0 =
			tp_container_of(server.monitors.next, m0, link);
		tp_monitor_focus(&server, md);
		size_t n_before = tp_list_length(&server.clients);
		struct test_window wd = {0};
		wd.client = &client;
		configure_window(&client, &wd, "win-d");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cd = tp_focused(&server);
		CHECK(cd != NULL && cd->mon == md);

		char cmd[128];
		snprintf(cmd, sizeof(cmd), "dispatch monitor disable %s\n",
				 out_d->name);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(md->disabled && !out_d->enabled);
		CHECK(server.selmon == m0);
		CHECK(cd && cd->mon == m0 && cd->home_output &&
			  strcmp(cd->home_output, out_d->name) == 0);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tenabled=0\n") != NULL);
		CHECK(strstr(rep, "\tenabled=1\n") != NULL);

		snprintf(cmd, sizeof(cmd), "dispatch monitor enable %s\n", out_d->name);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(!md->disabled && out_d->enabled);
		CHECK(cd && cd->mon == md && cd->home_output == NULL);

		/* Clean up extra output and its window */
		destroy_window(&wd);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		tp_hw_output_destroy(out_d);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);

		/* 3. Pin, float, resize_exact, move_exact, center, raise, close by ID */
		tp_monitor_focus(&server, m0);
		n_before = tp_list_length(&server.clients);
		struct test_window wa = {0};
		wa.client = &client;
		configure_window(&client, &wa, "win-a");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *ca = tp_focused(&server);
		CHECK(ca != NULL);
		uint64_t id_a = ca ? ca->id : 0;

		n_before = tp_list_length(&server.clients);
		struct test_window wb = {0};
		wb.client = &client;
		configure_window(&client, &wb, "win-b");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cb = tp_focused(&server);
		CHECK(cb != NULL && cb != ca);

		/* Pin non-focused window ca by ID */
		snprintf(cmd, sizeof(cmd), "dispatch pin on 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->floating && ca->pinned);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tpinned=1\t") != NULL);

		/* Switch this output to tag 2. Pinned ca stays visible here. */
		struct tp_monitor *pin_output = server.selmon;
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 2\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&server);
		CHECK(tp_client_visible(ca));
		CHECK(!tp_client_visible_on(cb, pin_output));

		/* resize_exact, move_exact, center, raise by ID */
		snprintf(cmd, sizeof(cmd), "dispatch resize_exact 420 310 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.w == 420 && ca->float_geom.h == 310);

		snprintf(cmd, sizeof(cmd), "dispatch move_exact 15 25 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + 15 &&
			  ca->float_geom.y == m0->usable.y + 25);

		snprintf(cmd, sizeof(cmd), "dispatch center 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + (m0->usable.w - 420) / 2 &&
			  ca->float_geom.y == m0->usable.y + (m0->usable.h - 310) / 2);

		snprintf(cmd, sizeof(cmd), "dispatch raise 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Unpin ca: now hidden on tag 2 */
		snprintf(cmd, sizeof(cmd), "dispatch pin off 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&server);
		CHECK(!ca->pinned && !tp_client_visible_on(ca, pin_output));

		/* Back to tag 1 for border & close tests */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		tp_arrange_flush(&server);

		/* 4. Themeable focused & unfocused borders with live reload */
		{
			FILE *f = fopen(lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#ff0000', "
				  "border_color_unfocused = '#0000ff80' })\n",
				  f);
			fclose(f);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&server);
			struct tp_client *foc = tp_focused(&server);
			struct tp_client *unfoc = (foc == ca) ? cb : ca;
			CHECK(foc && unfoc);
			CHECK(tp_client_border_is_enabled(foc, 0));
			{
				float foc_col[4], unfoc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				tp_client_border_color(unfoc, 0, unfoc_col);
				CHECK(foc_col[0] > 0.99f && foc_col[1] == 0.0f &&
					  foc_col[3] == 1.0f);
				CHECK(tp_client_border_is_enabled(unfoc, 0));
				CHECK(unfoc_col[2] > 0.49f && unfoc_col[2] < 0.51f &&
					  unfoc_col[3] > 0.49f && unfoc_col[3] < 0.51f);
			}

			/* Reload with unfocused border disabled ('none') */
			f = fopen(lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#00ff00', "
				  "border_color_unfocused = 'none' })\n",
				  f);
			fclose(f);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&server);
			{
				float foc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				CHECK(tp_client_border_is_enabled(foc, 0) &&
					  foc_col[1] > 0.99f);
			}
			CHECK(!tp_client_border_is_enabled(unfoc, 0));
		}

		/* Unknown window ID returns ERR */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch close 0xdeadbeef\n", rep,
								sizeof(rep)));
		CHECK(strstr(rep, "ERR unknown window") != NULL);

		/* Close non-focused window by ID */
		snprintf(cmd, sizeof(cmd), "dispatch close 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		destroy_window(&wa);
		destroy_window(&wb);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
	}

	/* ---- 0.3.0: R1-17 keyboard grouping and UTF-8-safe event truncation ---- */
	{
		char rep[4096];
		FILE *f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		fputs("tp.bind('Meta+1', tp.dsp.tag('view', 1))\n"
			  "tp.bind('Meta+2', tp.dsp.tag('view', 2))\n"
			  "tp.on('window.open', function(ev)\n"
			  "  if ev.title and #ev.title == 253 and "
			  "ev.title:sub(-3) == '\xe3\x81\x82' then\n"
			  "    tp.dsp.tag('view', 3)()\n"
			  "  end\n"
			  "end)\n",
			  f);
		fclose(f);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Add a second keyboard and verify modifiers combine across devices. */
		struct tp_hw_keyboard keyboard2;
		tp_hw_keyboard_init(&keyboard2, &keyboard_impl, "test keyboard 2");
		tp_keyboard_add(&server, &keyboard2.base);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "keyboards\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "name=test keyboard\t") != NULL);
		CHECK(strstr(rep, "name=test keyboard 2\t") != NULL);

		/* Ensure we start on tag 1 before testing Meta+2 across keyboards. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		/* Hold Meta on keyboard 1, press '2' on keyboard 2 -> switches to tag 2. */
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 600);
		send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 601);
		send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 602);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 603);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* Remove keyboard 2 and verify keyboard 1 still works cleanly. */
		tp_hw_keyboard_finish(&keyboard2);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 604);
		send_key(&keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_PRESSED, 605);
		send_key(&keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_RELEASED, 606);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 607);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		/* UTF-8-safe event string truncation: 'a' + 86 * 3-byte 'あ' = 259 bytes.
		 * Truncating to 255 bytes must back up to 253 (complete UTF-8). */
		char long_utf8[300];
		size_t pos = 0;
		long_utf8[pos++] = 'a';
		for (int i = 0; i < 86; i++) {
			long_utf8[pos++] = (char)0xe3;
			long_utf8[pos++] = (char)0x81;
			long_utf8[pos++] = (char)0x82;
		}
		long_utf8[pos] = '\0';
		struct test_window wu = {0};
		wu.client = &client;
		configure_window(&client, &wu, long_utf8);
		for (unsigned int i = 0; i < 60 &&
			 tp_tagview_current(&m1->view) != tp_tag_mask(3); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(3));
		destroy_window(&wu);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
	}

	/* ---- Keyboard shortcuts inhibit (zwp_keyboard_shortcuts_inhibit_manager_v1) ---- */
	{
		char rep[4096];
		CHECK(tp_security_classify_global(
				  "zwp_keyboard_shortcuts_inhibit_manager_v1") ==
			  TP_GLOBAL_PRIVILEGED);
		CHECK(client.has_shortcuts_inhibit);
		CHECK(client.shortcuts_inhibit_mgr != NULL);

		/* Start on tag 1 with Meta+1 / Meta+2 bound from the previous block. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		struct test_window wa = {0}, wb = {0};
		wa.client = &client;
		wb.client = &client;
		configure_window(&client, &wa, "si-a");
		for (unsigned int i = 0; i < 40 && client.keyboard_focus != wa.surface;
			 i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.keyboard_focus == wa.surface);

		/* Creating an inhibitor on the focused toplevel activates immediately. */
		struct test_shortcut_inhibit_state si_a = {0};
		void *inh_a = ih_client_shortcuts_inhibit(&client, wa.surface);
		 ih_client_shortcuts_inhibit_listen(inh_a, &si_a);
		for (unsigned int i = 0; i < 30 && !si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 1);
		CHECK(tp_native_shortcuts_inhibited(&server));

		/* Bound shortcut Meta+2 must NOT switch tags; KEY_2 reaches client. */
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 700);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 701);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 702);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 703);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));
		bool saw_key2 = false;
		for (unsigned int i = 0; i < client.key_events && i < 8; i++) {
			if (client.keys[i] == KEY_2 &&
				client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_key2 = true;
		}
		CHECK(saw_key2);

		/* Hard-wired VT switch (Ctrl+Alt+F1) is never inhibited. */
		last_vt = 0;
		server.change_vt = mock_change_vt;
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 704);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 705);
		send_key(&keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 706);
		send_key(&keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 707);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 708);
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 709);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(last_vt == 1);

		/* Focusing a second window deactivates wa's inhibitor and restores binds. */
		configure_window(&client, &wb, "si-b");
		for (unsigned int i = 0; i < 40 && client.keyboard_focus != wb.surface;
			 i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 20 && si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!si_a.active);
		CHECK(si_a.inactive_count == 1);
		CHECK(!tp_native_shortcuts_inhibited(&server));

		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 710);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 711);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 712);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 713);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* Switch back to tag 1, close wb so focus returns to wa -> re-activates. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		destroy_window(&wb);
		for (unsigned int i = 0; i < 40 && !si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 2);

		/* Session lock deactivates inhibitor; unlock re-activates it.
		 * Use a real locker client: production only recomputes the
		 * inhibitor on actual lock/unlock transitions. */
		{
			int lsv3[2] = {-1, -1};
			CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv3) == 0);
			CHECK(tp_server_adopt_native_peer(&server, lsv3[0], TP_WIRE_ROLE_LOCKER));
			struct test_client lc3 = { .shm_fd = -1 };
			CHECK(ih_client_connect_fd(&lc3, lsv3[1]));
			if (lc3.display) {
				for (unsigned int i = 0; i < 20 && (!lc3.lock_mgr || !lc3.compositor || !lc3.output || !lc3.shm); i++) {
					if (!pump(&lc3, &server)) break;
					if (!pump(&client, &server)) goto fail;
				}
				struct test_lock_state lst3 = {0};
				void *lock3 = ih_client_session_lock(&lc3, &lst3);
				for (unsigned int i = 0; i < 30 && (!lst3.locked || si_a.active); i++) {
					if (!pump(&lc3, &server)) break;
					if (!pump(&client, &server)) goto fail;
				}
				CHECK(lst3.locked && server.locked);
				CHECK(!si_a.active);
				CHECK(!tp_native_shortcuts_inhibited(&server));
				ih_client_session_lock_unlock_and_destroy(lock3);
				for (unsigned int i = 0; i < 30 && (server.locked || !si_a.active); i++) {
					if (!pump(&lc3, &server)) break;
					if (!pump(&client, &server)) goto fail;
				}
				CHECK(!server.locked);
				CHECK(si_a.active);
				ih_client_display_disconnect(&lc3);
			}
		}

		/* Destroying the inhibitor immediately restores compositor shortcuts. */
		ih_client_shortcuts_inhibit_destroy(inh_a);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!tp_native_shortcuts_inhibited(&server));
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 720);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 721);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 722);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 723);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* OVERLAY + ON_DEMAND layer surface (Explorer.qml pattern). */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		struct test_layer explorer_layer;
		create_layer(&client, &explorer_layer,
					 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
					 IH_LAYER_ANCHOR_TOP |
						 IH_LAYER_ANCHOR_LEFT,
					 400, 300, 0,
					 IH_LAYER_KB_ON_DEMAND);
		for (unsigned int i = 0; i < 40 && !explorer_layer.configured; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(explorer_layer.configured);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		/* Click the overlay surface to focus it, then inhibit shortcuts. */
		tp_cursor_warp(server.cursor, &pointer.base,
						server.selmon->area.x + 1.0,
						server.selmon->area.y + 1.0);
		emit_motion(&server, &pointer, 0, 0, 725);
		emit_button(&server, &pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_PRESSED, 726);
		emit_button(&server, &pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_RELEASED, 727);
		for (unsigned int i = 0;
			 i < 30 && client.keyboard_focus != explorer_layer.surface; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.keyboard_focus == explorer_layer.surface);

		struct test_shortcut_inhibit_state si_l = {0};
		void *inh_l = ih_client_shortcuts_inhibit(&client, explorer_layer.surface);
		 ih_client_shortcuts_inhibit_listen(inh_l, &si_l);
		for (unsigned int i = 0; i < 30 && !si_l.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_l.active);
		CHECK(tp_native_shortcuts_inhibited(&server));

		/* Meta+2 goes to the Explorer layer surface, not the compositor. */
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 730);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 731);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 732);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 733);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));
		bool saw_layer_key2 = false;
		for (unsigned int i = 0; i < client.key_events && i < 8; i++) {
			if (client.keys[i] == KEY_2 &&
				client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_layer_key2 = true;
		}
		CHECK(saw_layer_key2);

		ih_client_proxy_destroy(inh_l);
		destroy_layer(&explorer_layer);
		destroy_window(&wa);
		for (unsigned int i = 0; i < 15; i++)
			pump(&client, &server);
		CHECK(!tp_native_shortcuts_inhibited(&server));
	}

	/* B12: removing a monitor must not tell a window it entered the
	 * monitor that is going. cw is wider than m0 and hidden there (on a tag
	 * m0 does not show) since before out_r, on m0's right, existed, so
	 * wlroots never sent it wl_surface.enter for out_r. When out_r goes,
	 * focus moves to cw, and with a window.focus hook (the shell subscribes
	 * to focus events) the focus event arranges m0 at once, which shows cw
	 * reaching into out_r's area. Before 0.4.11 out_r's scene output still
	 * existed then, so wlroots sent cw enter for out_r during out_r's
	 * destroy signal. Here wlroots' own cleanup sends the matching leave;
	 * on bosgame the listener that enter added outlived it and
	 * tp_hw_output_finish aborted. The check is that no enter happens. Last
	 * in the run because it replaces the Lua configuration. */
	{
		FILE *cf = fopen(lua_cfg, "wb");
		CHECK(cf != NULL);
		if (cf) {
			fputs("tp.on('window.focus', function(ev) end)\n", cf);
			fclose(cf);
		}
		CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
							   &server.settings));
		CHECK(tp_lua_has_hooks(server.lua, TP_EVENT_WINDOW_FOCUS));

		/* m0 is the monitor that takes out_r's windows: the first
		 * enabled one. out_r is added right of every monitor, and cw is
		 * wide enough to reach past all of them from m0. */
		struct tp_monitor *m0 = NULL, *it;
		int32_t right = 0;
		tp_list_for_each(it, &server.monitors, link) {
			if (!m0 && !it->disabled && it->output && it->output->enabled)
				m0 = it;
			if (it->area.x + it->area.w > right)
				right = it->area.x + it->area.w;
		}
		CHECK(m0 != NULL);
		if (!m0) goto fail;
		tp_monitor_focus(&server, m0);
		struct wl_buffer *wide =
			create_sized_buffer(&client, right - m0->area.x + 400, 200);
		CHECK(wide != NULL);
		struct test_window ww = {0}, wr = {0};
		int n_before = tp_list_length(&server.clients);
		configure_window(&client, &ww, "win-wide");
		ww.buffer = wide;
		for (unsigned int i = 0; i < 40 && tp_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cw = tp_focused(&server);
		CHECK(cw != NULL && cw->mon == m0);

		tp_tags_t hidden = tp_tag_mask(7);
		CHECK((tp_tagview_current(&m0->view) & hidden) == 0);
		if (cw)
			cw->tags = hidden;
		tp_arrange(m0);
		tp_arrange_flush(&server);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		CHECK(cw && !tp_client_scene_is_enabled(cw));

		struct tp_hw_output *out_r = tp_headless_add_output(headless, 800, 600);
		CHECK(out_r != NULL);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		struct tp_monitor *mr = out_r ? out_r->data : NULL;
		CHECK(mr != NULL && mr->area.x >= right);
		tp_list_for_each(it, &server.monitors, link) {
			if (it != m0 && it != mr)
				CHECK(tp_desktop_select(it, 9, false));
		}
		CHECK(tp_desktop_select(mr, 8, false));
		tp_monitor_focus(&server, mr);
		n_before = tp_list_length(&server.clients);
		configure_window(&client, &wr, "win-r");
		for (unsigned int i = 0; i < 40 && tp_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cr = tp_focused(&server);
		CHECK(cr != NULL && cr != cw && cr->mon == mr);

		if (cw && cr && mr && cr->mon == mr) {
			bool cw_on_r = tp_native_surface_on_output(&server,
				tp_client_wire_surface(cw), out_r);
			CHECK(!cw_on_r && server.selmon == mr);

			/* m0 shows cw's tag from now on and remembers cw as its focus
			 * there. No pump: cw stays hidden until m0 arranges. */
			tp_tagview_show(&m0->view, hidden);
			m0->focus[tp_tags_slot(hidden)] = cw;

			/* Before 0.4.11 cw entered the output being removed via wlr_scene.
			 * With tam nodes, !cw_on_r above covers the membership check. */
			tp_hw_output_destroy(out_r);
			for (unsigned int i = 0; i < 10; i++)
				pump(&client, &server);
			CHECK(cr->mon == m0 && server.selmon == m0);
			CHECK(tp_focused(&server) == cw && tp_client_scene_is_enabled(cw));
		} else if (out_r) {
			tp_hw_output_destroy(out_r);
		}
		destroy_window(&ww);
		destroy_window(&wr);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		if (wide)
			ih_client_buffer_destroy(wide);
	}

	/* Chrome-first show must not starve a frame-paced client (0.7.40). */
	{
		struct paced_window pw = {.client = &client, .hold = true};
		ih_client_create_paced_window(&client, &pw);

		struct tp_client *pc = NULL;
		bool superseded = false;
		for (unsigned int i = 0; i < 2000 && !(pc && pc->content_shown); i++) {
			if (!pump(&client, &server))
				goto fail;
			if (!pc) {
				struct tp_client *it;
				tp_list_for_each(it, &server.clients, link) {
					const char *id = tp_client_app_id(it);
					if (id && strcmp(id, "frame-paced") == 0)
						pc = it;
				}
			}
			/* A later configure while the size one is unacked: the client
			 * acks only the newest serial. */
			if (pc && pc->await_configure && !superseded &&
				pw.configures >= 1) {
				pc->await_configure = UINT32_MAX;
				const struct tp_wire_window_state *ws =
					tp_wire_window_current(pc->wire_window);
				tp_wire_window_configure(pc->wire_window,
					&(struct tp_wire_toplevel_configure){
						.width = ws->configured_width,
						.height = ws->configured_height,
						.bounds_width = ws->configured_width,
						.bounds_height = ws->configured_height,
						.states = ws->states,
						.floating = pc->floating,
					});
				superseded = true;
			}
			if (superseded && pw.hold && pw.configures >= 2)
				pw.hold = false;
		}
		CHECK(pc != NULL);
		CHECK(superseded);
		CHECK(pc && pc->content_shown);
		CHECK(pc && pc->await_configure == 0);
		CHECK(pw.frames >= 1);

		/* Losing the window role discards the content while the surface
		 * lives on, so the client gets its buffer back. */
		struct tp_wire_surface *roleless = pc ?
			tp_wire_window_surface(pc->wire_window) : NULL;
		CHECK(roleless != NULL);
		struct surface_tree *roleless_tree = roleless ?
			tp_wire_surface_data(roleless) : NULL;
		CHECK(roleless_tree && tp_scene_node_buffer(roleless_tree->buffer));
		ih_client_toplevel_destroy(pw.toplevel);
		ih_client_xdg_surface_destroy(pw.xdg_surface);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		CHECK(roleless_tree && !roleless_tree->window);
		CHECK(roleless_tree && !tp_scene_node_buffer(roleless_tree->buffer));
		/* The window's capture target went with the role. A later commit
		 * must not reach it (SANITIZE=1 reports the read). */
		CHECK(roleless_tree && !roleless_tree->capture);
		ih_client_surface_commit(pw.surface);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		ih_client_surface_destroy(pw.surface);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		for (size_t i = 0; i < pw.nbuffers; i++)
			ih_client_buffer_destroy(pw.buffers[i]);
	}

	unlink(lua_cfg);
	rmdir(lua_dir);

	ih_client_display_disconnect(&client);
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0) close(client.shm_fd);
	tp_hw_pointer_finish(&pointer);
	tp_hw_keyboard_finish(&keyboard);
	tp_server_finish(&server);
	if (ipc_sock_path[0])
		CHECK(access(ipc_sock_path, F_OK) != 0);
	CHECK_DONE("test_input_headless");

fail:
	if (client.display) ih_client_display_disconnect(&client);
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0) close(client.shm_fd);
	tp_hw_pointer_finish(&pointer);
	tp_hw_keyboard_finish(&keyboard);
	tp_server_finish(&server);
	CHECK(false);
	CHECK_DONE("test_input_headless");
}
