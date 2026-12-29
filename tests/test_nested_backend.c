/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for src/backend/nested*.c (P6 0.7.29; libtam-wire in
 * 0.7.55). The fake-parent test speaks the other end of the wire
 * with a tam_wire server thread; the real-host interop proof is
 * smoke-headless check #16. */
#include "check.h"
#include "../src/backend/nested_internal.h"
#include "tam-pane/allocator.h"
#include "tam-pane/nested.h"
#include <drm/drm_fourcc.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <tam_wire.h>
#include <tam_wire_protocol.h>
#include <tam_wire_xdg_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <tam_wire_fractional_protocol.h>

static void test_env_matrix(void) {
	setenv("WLR_WL_OUTPUTS", "999999999999999999999999", 1);
	CHECK(tp_nested_output_count_env() == 1);
	setenv("WLR_WL_OUTPUTS", "0", 1);
	CHECK(tp_nested_output_count_env() == 0);
	unsetenv("WLR_WL_OUTPUTS");
	bool use_tam = false;

	unsetenv("TAM_PANE_NESTED");
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "", 1);
	use_tam = false;
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "wlr", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "WLR", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "tam", 1);
	use_tam = false;
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "bogus", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	unsetenv("TAM_PANE_NESTED");
}

static void test_wrappers_null(void) {
	CHECK(!tp_backend_is_tam_nested(NULL));
	CHECK(!tp_backend_is_nested(NULL));
	CHECK(!tp_output_is_tam_nested(NULL));
	CHECK(!tp_output_is_nested(NULL));
	CHECK(!tp_input_device_is_tam_nested(NULL));
	CHECK(!tp_input_device_is_nested(NULL));
	CHECK(tp_nested_output_host_scale(NULL) == 0.0f);
	CHECK(!tp_nested_output_has_host_viewport(NULL));
	CHECK(!tp_nested_output_set_viewport_destination(NULL, 1, 1));
	tp_nested_output_set_host_scale_cb(NULL, NULL, NULL);
	tp_nested_setup_host_scale(NULL);
	CHECK(tp_nested_add_output(NULL) == NULL);
}

static void test_create_without_parent(void) {
	char tmpl[] = "/tmp/tam-pane-nested-none.XXXXXX";
	char *empty_runtime = mkdtemp(tmpl);
	CHECK(empty_runtime != NULL);

	char *old_runtime = getenv("XDG_RUNTIME_DIR");
	char old_runtime_copy[256];
	bool had_runtime = old_runtime != NULL;
	if (had_runtime) {
		CHECK(snprintf(old_runtime_copy, sizeof(old_runtime_copy),
			"%s", old_runtime) < (int)sizeof(old_runtime_copy));
	}

	unsetenv("WAYLAND_DISPLAY");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("DISPLAY");
	unsetenv("TAM_PANE_NESTED");
	/* Isolate from the live session socket so the connect cannot
	 * fall back to $XDG_RUNTIME_DIR/wayland-0. */
	setenv("XDG_RUNTIME_DIR", empty_runtime, 1);

	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);

	/* Without a parent compositor the create must fail cleanly. */
	CHECK(tp_nested_backend_create(dispatch, NULL) == NULL);

	tam_loop_free(dispatch);
	if (had_runtime)
		setenv("XDG_RUNTIME_DIR", old_runtime_copy, 1);
	else
		unsetenv("XDG_RUNTIME_DIR");
	rmdir(empty_runtime);
}

/* --- fake parent compositor (tam_wire server thread) --- */

struct fake_parent {
	int fd;
	atomic_bool stop, send_capabilities;
	struct tam_wire *wire;
	uint32_t compositor_id, shm_id, seat_id, xdg_wm_base_id;
	uint32_t viewporter_id, fscale_mgr_id;
	uint32_t main_surface_id, xdg_surface_id, toplevel_id;
	uint32_t viewport_id;
	bool saw_title, saw_ack, saw_attach, saw_pool, saw_pool_buffer;
	bool saw_frame, saw_dest, configured_sent;
	int32_t dest_w, dest_h;
	int binds;
	atomic_int pointers, keyboards;
};

static void fake_send(struct fake_parent *fp, uint32_t obj, uint16_t opcode,
	const union tam_wire_arg *args, size_t nargs) {
	struct tam_wire_error err;
	tam_wire_send(fp->wire, obj, opcode, args, nargs, &err);
}

static void fake_insert(struct fake_parent *fp, uint32_t id,
	const struct tam_wire_interface *iface, uint32_t version) {
	struct tam_wire_error err;
	tam_wire_object_add(fp->wire, id, iface, version, NULL, &err);
}

static const struct tam_wire_interface *iface_by_name(const char *name,
	uint32_t *out_id_slot, struct fake_parent *fp) {
	(void)fp;
	if (strcmp(name, "wl_compositor") == 0) {
		*out_id_slot = fp->compositor_id;
		return &tam_wire_compositor_interface;
	}
	if (strcmp(name, "wl_shm") == 0) {
		*out_id_slot = fp->shm_id;
		return &tam_wire_shm_interface;
	}
	if (strcmp(name, "wl_seat") == 0) {
		*out_id_slot = fp->seat_id;
		return &tam_wire_seat_interface;
	}
	if (strcmp(name, "xdg_wm_base") == 0) {
		*out_id_slot = fp->xdg_wm_base_id;
		return &tam_wire_xdg_wm_base_interface;
	}
	if (strcmp(name, "wp_viewporter") == 0) {
		*out_id_slot = fp->viewporter_id;
		return &tam_wire_wp_viewporter_interface;
	}
	if (strcmp(name, "wp_fractional_scale_manager_v1") == 0) {
		*out_id_slot = fp->fscale_mgr_id;
		return &tam_wire_wp_fractional_scale_manager_v1_interface;
	}
	return NULL;
}

static void fake_global(struct fake_parent *fp, uint32_t registry,
	uint32_t name, const char *iface, uint32_t version) {
	union tam_wire_arg args[3];
	args[0].u = name;
	args[1].s = iface;
	args[2].u = version;
	fake_send(fp, registry, 0u, args, 3u);
}

static void fake_handle(struct fake_parent *fp,
	struct tam_wire_closure *closure) {
	const struct tam_wire_interface *iface =
		closure->object ? closure->object->iface : NULL;
	if (iface == NULL)
		return;
	uint32_t obj = closure->object_id;
	if (iface == &tam_wire_display_interface) {
		if (closure->opcode == 1u) { /* get_registry */
			uint32_t reg = closure->args[0].n;
			fake_global(fp, reg, 1u, "wl_compositor", 7u);
			fake_global(fp, reg, 2u, "wl_shm", 3u);
			fake_global(fp, reg, 3u, "wl_seat", 11u);
			fake_global(fp, reg, 4u, "xdg_wm_base", 7u);
			fake_global(fp, reg, 5u, "wp_viewporter", 1u);
			fake_global(fp, reg, 6u,
				"wp_fractional_scale_manager_v1", 1u);
		} else if (closure->opcode == 0u) { /* sync */
			uint32_t cb = closure->args[0].n;
			fake_insert(fp, cb, &tam_wire_callback_interface, 1u);
			union tam_wire_arg args[1];
			args[0].u = 0u;
			fake_send(fp, cb, 0u, args, 1u);
			struct tam_wire_error err;
			tam_wire_object_remove(fp->wire, cb);
			(void)err;
		}
		return;
	}
	if (iface == &tam_wire_registry_interface && closure->opcode == 0u) {
		/* bind: name, interface, version, new_id */
		uint32_t slot = 0u;
		const struct tam_wire_interface *bound =
			iface_by_name(closure->args[1].s, &slot, fp);
		if (bound == NULL)
			return;
		uint32_t id = closure->args[3].n;
		uint32_t version = closure->args[2].u;
		fake_insert(fp, id, bound, version);
		if (bound == &tam_wire_compositor_interface)
			fp->compositor_id = id;
		else if (bound == &tam_wire_shm_interface)
			fp->shm_id = id;
		else if (bound == &tam_wire_seat_interface)
			fp->seat_id = id;
		else if (bound == &tam_wire_xdg_wm_base_interface)
			fp->xdg_wm_base_id = id;
		else if (bound == &tam_wire_wp_viewporter_interface)
			fp->viewporter_id = id;
		else if (bound == &tam_wire_wp_fractional_scale_manager_v1_interface)
			fp->fscale_mgr_id = id;
		fp->binds++;
		if (bound == &tam_wire_shm_interface) {
			union tam_wire_arg args[1];
			args[0].u = (uint32_t)WL_SHM_FORMAT_ARGB8888;
			fake_send(fp, id, 0u, args, 1u);
			args[0].u = (uint32_t)WL_SHM_FORMAT_XRGB8888;
			fake_send(fp, id, 0u, args, 1u);
		}
		if (bound == &tam_wire_seat_interface) {
			union tam_wire_arg args[1];
			args[0].u = 0u;
			fake_send(fp, id, 0u, args, 1u);
			args[0].s = "fake-seat";
			fake_send(fp, id, 1u, args, 1u);
		}
		return;
	}
	if (iface == &tam_wire_compositor_interface &&
			closure->opcode == 0u) {
		uint32_t id = closure->args[0].n;
		fake_insert(fp, id, &tam_wire_surface_interface,
			closure->object->version);
		if (fp->main_surface_id == 0u)
			fp->main_surface_id = id;
		return;
	}
	if (iface == &tam_wire_xdg_wm_base_interface) {
		if (closure->opcode == 2u) { /* get_xdg_surface */
			uint32_t id = closure->args[0].n;
			fake_insert(fp, id, &tam_wire_xdg_surface_interface,
				closure->object->version);
			fp->xdg_surface_id = id;
		}
		return;
	}
	if (iface == &tam_wire_xdg_surface_interface &&
			closure->opcode == 1u) { /* get_toplevel */
		uint32_t id = closure->args[0].n;
		fake_insert(fp, id, &tam_wire_xdg_toplevel_interface,
			closure->object->version);
		fp->toplevel_id = id;
		return;
	}
	if (iface == &tam_wire_xdg_surface_interface &&
			closure->opcode == 4u) { /* ack_configure */
		fp->saw_ack = true;
		return;
	}
	if (iface == &tam_wire_xdg_toplevel_interface &&
			closure->opcode == 2u) { /* set_title */
		fp->saw_title = true;
		return;
	}
	if (iface == &tam_wire_surface_interface) {
		if (closure->opcode == 1u && closure->args[0].o != 0u)
			fp->saw_attach = true;
		else if (closure->opcode == 3u) { /* frame */
			uint32_t id = closure->args[0].n;
			fake_insert(fp, id, &tam_wire_callback_interface, 1u);
			fp->saw_frame = true;
			union tam_wire_arg args[1];
			args[0].u = 0u;
			fake_send(fp, id, 0u, args, 1u);
			struct tam_wire_error err;
			tam_wire_object_remove(fp->wire, id);
			(void)err;
		} else if (closure->opcode == 6u && obj == fp->main_surface_id &&
				fp->toplevel_id != 0u && !fp->configured_sent) {
			fp->configured_sent = true;
			static const char empty[] = "";
			union tam_wire_arg args[3];
			args[0].i = 1280;
			args[1].i = 720;
			args[2].a.data = empty;
			args[2].a.len = 0u;
			fake_send(fp, fp->toplevel_id, 0u, args, 3u);
			union tam_wire_arg sargs[1];
			sargs[0].u = 42u;
			fake_send(fp, fp->xdg_surface_id, 0u, sargs, 1u);
		}
		return;
	}
	if (iface == &tam_wire_shm_interface && closure->opcode == 0u) {
		int fd = tam_wire_closure_take_fd(closure, 1u);
		if (fd >= 0)
			close(fd);
		fake_insert(fp, closure->args[0].n,
			&tam_wire_shm_pool_interface, closure->object->version);
		fp->saw_pool = true;
		return;
	}
	if (iface == &tam_wire_shm_pool_interface && closure->opcode == 0u) {
		fake_insert(fp, closure->args[0].n, &tam_wire_buffer_interface,
			closure->object->version);
		fp->saw_pool_buffer = true;
		return;
	}
	if (iface == &tam_wire_seat_interface) {
		if (closure->opcode == 0u) {
			fake_insert(fp, closure->args[0].n,
				&tam_wire_pointer_interface,
				closure->object->version);
			fp->pointers++;
		} else if (closure->opcode == 1u) {
			fake_insert(fp, closure->args[0].n,
				&tam_wire_keyboard_interface,
				closure->object->version);
			fp->keyboards++;
		}
		return;
	}
	if (iface == &tam_wire_wp_viewporter_interface &&
			closure->opcode == 1u) {
		uint32_t id = closure->args[0].n;
		fake_insert(fp, id, &tam_wire_wp_viewport_interface, 1u);
		fp->viewport_id = id;
		return;
	}
	if (iface == &tam_wire_wp_fractional_scale_manager_v1_interface &&
			closure->opcode == 1u) {
		uint32_t id = closure->args[0].n;
		fake_insert(fp, id,
			&tam_wire_wp_fractional_scale_v1_interface, 1u);
		union tam_wire_arg args[1];
		args[0].u = 150u; /* 1.25 */
		fake_send(fp, id, 0u, args, 1u);
		return;
	}
	if (iface == &tam_wire_wp_viewport_interface &&
			closure->opcode == 2u) {
		fp->saw_dest = true;
		fp->dest_w = closure->args[0].i;
		fp->dest_h = closure->args[1].i;
		return;
	}
}

static void *fake_parent_thread(void *arg) {
	struct fake_parent *fp = arg;
	struct tam_wire_error err;
	fp->wire = tam_wire_create(fp->fd, TAM_WIRE_SERVER, &err);
	if (fp->wire == NULL)
		return NULL;
	while (!fp->stop && !tam_wire_failed(fp->wire)) {
		struct pollfd pfd = { .fd = tam_wire_fd(fp->wire),
			.events = POLLIN };
		int prc = poll(&pfd, 1, 20);
		if (prc < 0)
			continue;
		if (prc > 0 && (pfd.revents & POLLIN)) {
			long r = tam_wire_read(fp->wire, &err);
			if (r == 0)
				break;
			if (r < 0 && r != -2)
				break;
		}
		struct tam_wire_closure closure;
		int nrc;
		while ((nrc = tam_wire_next(fp->wire, &closure, &err)) == 1) {
			fake_handle(fp, &closure);
			tam_wire_closure_release(&closure);
		}
		if (fp->seat_id && atomic_exchange(&fp->send_capabilities, false)) {
			union tam_wire_arg caps = {
				.u = WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD,
			};
			fake_send(fp, fp->seat_id, 0u, &caps, 1u);
		}
		tam_wire_flush(fp->wire, &err);
	}
	tam_wire_destroy(fp->wire);
	fp->wire = NULL;
	return NULL;
}

struct scale_watch {
	float scale;
	int calls;
};

static void on_fake_scale(void *data, struct tp_hw_output *output,
	float scale) {
	(void)output;
	struct scale_watch *watch = data;
	watch->scale = scale;
	watch->calls++;
}

static bool wait_flag(volatile bool *flag, int timeout_ms) {
	for (int waited = 0; waited < timeout_ms; waited += 5) {
		if (*flag)
			return true;
		struct timespec ts = { .tv_sec = 0, .tv_nsec = 5 * 1000 * 1000 };
		nanosleep(&ts, NULL);
	}
	return *flag;
}

static void no_fd_destroy(struct tp_hw_buffer *buffer) {
	tp_hw_buffer_finish(buffer);
}

static bool no_fd_shm(struct tp_hw_buffer *buffer,
	struct tp_hw_shm_attributes *out) {
	*out = (struct tp_hw_shm_attributes){
		.fd = -1, .width = buffer->width, .height = buffer->height,
		.format = DRM_FORMAT_XRGB8888, .stride = buffer->width * 4,
	};
	return true;
}

static const struct tp_hw_buffer_impl no_fd_buffer_impl = {
	.destroy = no_fd_destroy,
	.get_shm = no_fd_shm,
};

static void test_fake_parent_session(void) {
	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
		0, sv) == 0);

	struct fake_parent fp = {.fd = sv[1]};
	pthread_t thread;
	CHECK(pthread_create(&thread, NULL, fake_parent_thread, &fp) == 0);

	char fd_str[32];
	snprintf(fd_str, sizeof(fd_str), "%d", sv[0]);
	setenv("WAYLAND_SOCKET", fd_str, 1);
	setenv("WLR_WL_OUTPUTS", "0", 1);
	unsetenv("TAM_PANE_NESTED");

	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);

	struct tp_hw_backend *backend = tp_nested_backend_create(dispatch, NULL);
	CHECK(backend != NULL);
	if (backend == NULL) {
		close(sv[0]);
		fp.stop = true;
		pthread_join(thread, NULL);
		tam_loop_free(dispatch);
		return;
	}
	CHECK(tp_backend_is_nested(backend));
	CHECK(tp_hw_backend_start(backend));

	/* A capability change must send requests even with no output traffic. */
	fp.send_capabilities = true;
	for (int i = 0; i < 100 && (!fp.pointers || !fp.keyboards); i++)
		tam_loop_iterate(dispatch, 20);
	CHECK(fp.pointers == 1 && fp.keyboards == 1);

	struct tp_hw_output *output = tp_nested_add_output(backend);
	CHECK(output != NULL);
	CHECK(output && strcmp(output->name, "WL-1") == 0);
	CHECK(tp_output_is_nested(output));

	struct scale_watch watch = {0};
	tp_nested_output_set_host_scale_cb(output, on_fake_scale, &watch);
	tp_nested_setup_host_scale(output);
	CHECK(tp_nested_output_has_host_viewport(output));

	/* Preferred scale 1.25 arrives over the wire; adoption fires
	 * on the nested dispatch tail. */
	for (int i = 0; i < 100 && watch.calls == 0; i++)
		tam_loop_iterate(dispatch, 20);
	CHECK(watch.calls >= 1);
	CHECK(watch.scale > 1.24f && watch.scale < 1.26f);
	CHECK(tp_nested_output_host_scale(output) > 1.24f);

	CHECK(tp_nested_output_set_viewport_destination(output, 800, 450));
	CHECK(wait_flag(&fp.saw_dest, 2000));
	CHECK(fp.dest_w == 800 && fp.dest_h == 450);

	/* One enabled commit with a real SHM buffer exercises the
	 * configure pump, ack, attach, pool import, and frame. */
	struct tp_hw_allocator *alloc = tp_shm_allocator_create();
	CHECK(alloc != NULL);
	struct tp_hw_drm_format fmt = { .format = DRM_FORMAT_XRGB8888 };
	struct tp_hw_buffer *buffer = alloc ?
		tp_hw_allocator_create_buffer(alloc, 1280, 720, &fmt) : NULL;
	CHECK(buffer != NULL);

	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, true);
	tp_hw_output_state_set_custom_mode(&state, 1280, 720, 0);
	tp_hw_output_state_set_buffer(&state, buffer);
	CHECK(tp_hw_output_commit_state(output, &state));
	tp_hw_output_state_finish(&state);

	CHECK(wait_flag(&fp.saw_title, 2000));
	CHECK(wait_flag(&fp.saw_ack, 2000));
	CHECK(wait_flag(&fp.saw_attach, 2000));
	CHECK(fp.saw_pool && fp.saw_pool_buffer);
	CHECK(wait_flag(&fp.saw_frame, 2000));
	CHECK(fp.pointers >= 1 && fp.keyboards >= 1);
	CHECK(fp.binds >= 6);

	/* A client SHM buffer has no fd to share with the parent. The test
	 * must refuse it, or direct scanout only finds out at commit. */
	struct tp_hw_buffer no_fd;
	tp_hw_buffer_init(&no_fd, &no_fd_buffer_impl, 1280, 720);
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_buffer(&state, &no_fd);
	CHECK(!tp_hw_output_test_state(output, &state));
	tp_hw_output_state_finish(&state);
	tp_hw_buffer_drop(&no_fd);

	if (buffer)
		tp_hw_buffer_drop(buffer);
	tp_hw_backend_destroy(backend);
	fp.stop = true;
	pthread_join(thread, NULL);
	if (alloc)
		tp_hw_allocator_destroy(alloc);
	tam_loop_free(dispatch);
	unsetenv("WLR_WL_OUTPUTS");
}

int main(void) {
	test_env_matrix();
	test_wrappers_null();
	test_create_without_parent();
	test_fake_parent_session();
	CHECK_DONE("test_nested_backend");
}
