/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/capture.h"
#include "tam-pane/wire/desktop.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/seat.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include <assert.h>
#include <poll.h>
#include <string.h>
#include <fcntl.h>
#include <libdrm/drm_fourcc.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

struct peer {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_output *output;
	struct wl_shm *shm;
	struct wl_compositor *compositor;
	struct wl_seat *seat;
	struct xdg_wm_base *wm;
	struct ext_foreign_toplevel_list_v1 *list;
	struct ext_foreign_toplevel_image_capture_source_manager_v1 *window_source;
	struct ext_foreign_toplevel_handle_v1 *window;
	struct zwlr_screencopy_manager_v1 *sc;
	struct ext_output_image_capture_source_manager_v1 *source;
	struct ext_image_copy_capture_manager_v1 *copy;
	struct ext_session_lock_manager_v1 *lock;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	unsigned capture_globals;
};

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_output *output;
	struct tp_wire_capture *target, *window;
	enum tp_wire_capture_mode last_request;
	unsigned requests, reads, copies, copies_before_read;
	int delayed_write;
	uint32_t pixels[24];
};

struct frame {
	uint32_t width, height, stride, format, transform;
	unsigned negotiated, ready, failed, stopped, dma, device;
	struct tp_wire_capture_box damage;
};

static void window_closed(void *data, struct ext_foreign_toplevel_handle_v1 *proxy) {}
static void window_done(void *data, struct ext_foreign_toplevel_handle_v1 *proxy) {}
static void window_text(void *data, struct ext_foreign_toplevel_handle_v1 *proxy, const char *value) {}
static const struct ext_foreign_toplevel_handle_v1_listener window_listener = {
	window_closed, window_done, window_text, window_text, window_text,
};
static void window_listed(void *data, struct ext_foreign_toplevel_list_v1 *list,
	struct ext_foreign_toplevel_handle_v1 *window) {
	struct peer *p = data;
	assert(!p->window);
	p->window = window;
	ext_foreign_toplevel_handle_v1_add_listener(window, &window_listener, NULL);
}
static void list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list) {}
static const struct ext_foreign_toplevel_list_v1_listener list_listener = {
	window_listed, list_finished,
};

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *iface, uint32_t version) {
	struct peer *p = data;
	if (!strcmp(iface, wl_output_interface.name))
		p->output = wl_registry_bind(r, name, &wl_output_interface, 1);
	else if (!strcmp(iface, wl_compositor_interface.name))
		p->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_seat_interface.name))
		p->seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name))
		p->wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(iface, ext_foreign_toplevel_list_v1_interface.name)) {
		p->list = wl_registry_bind(r, name, &ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(p->list, &list_listener, p);
	} else if (!strcmp(iface, wl_shm_interface.name))
		p->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwp_linux_dmabuf_v1_interface.name))
		p->dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, 4);
	else if (!strcmp(iface, ext_session_lock_manager_v1_interface.name))
		p->lock = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(iface, zwlr_screencopy_manager_v1_interface.name)) {
		p->sc = wl_registry_bind(r, name, &zwlr_screencopy_manager_v1_interface, 3);
		p->capture_globals++;
	} else if (!strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name)) {
		p->source = wl_registry_bind(r, name, &ext_output_image_capture_source_manager_v1_interface, 1);
		p->capture_globals++;
	} else if (!strcmp(iface, ext_image_copy_capture_manager_v1_interface.name)) {
		p->copy = wl_registry_bind(r, name, &ext_image_copy_capture_manager_v1_interface, 1);
		p->capture_globals++;
	} else if (!strcmp(iface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name)) {
		p->window_source = wl_registry_bind(r, name,
			&ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
		p->capture_globals++;
	}
}

static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {global, removed};

static void synced(void *data, struct wl_callback *cb, uint32_t serial) {
	*(bool *)data = true;
	wl_callback_destroy(cb);
}
static const struct wl_callback_listener sync_listener = {synced};

static int read_peer(struct wl_display *display) {
	struct pollfd fd = {wl_display_get_fd(display), POLLIN, 0};
	assert(poll(&fd, 1, 0) >= 0);
	return fd.revents ? wl_display_dispatch(display) : 0;
}

static void roundtrip(struct fixture *f, struct peer *p) {
	bool done = false;
	struct wl_callback *cb = wl_display_sync(p->display);
	wl_callback_add_listener(cb, &sync_listener, &done);
	for (unsigned i = 0; i < 64 && !done; i++) {
		assert(wl_display_flush(p->display) >= 0);
		assert(tam_loop_iterate(f->loop, 0) == 0);
		assert(read_peer(p->display) >= 0);
	}
	assert(done);
}

static void connect_peer(struct fixture *f, struct peer *p, unsigned roles) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], roles));
	p->display = wl_display_connect_to_fd(fd[1]);
	assert(p->display);
	p->registry = wl_display_get_registry(p->display);
	wl_registry_add_listener(p->registry, &registry_listener, p);
	roundtrip(f, p);
	roundtrip(f, p);
}

static void disconnect_peer(struct peer *p) {
	void *proxies[] = {p->registry, p->output, p->shm, p->dmabuf,
		p->sc, p->source, p->copy, p->lock, p->wm, p->compositor, p->seat,
		p->list, p->window_source, p->window};
	for (size_t i = 0; i < sizeof(proxies) / sizeof(*proxies); i++)
		if (proxies[i])
			wl_proxy_destroy(proxies[i]);
	wl_display_disconnect(p->display);
}

static void request(struct tp_wire_capture *t, enum tp_wire_capture_mode mode, void *data) {
	struct fixture *f = data;
	assert(t == f->target || t == f->window);
	f->last_request = mode;
	f->requests++;
}

static const void *read_pixels(void *data, size_t *stride) {
	struct fixture *f = data;
	f->reads++;
	f->copies_before_read = f->copies;
	*stride = 6 * 4;
	return f->pixels;
}

static bool copy_dma(void *data, const struct tp_wire_dmabuf *dst,
	const struct tp_wire_capture_box *src, const struct tp_wire_capture_box *damage, int *fence) {
	struct fixture *f = data;
	f->copies++;
	for (int32_t y = damage->y; y < damage->y + damage->height; y++) {
		size_t n = (size_t)damage->width * 4;
		assert(pwrite(dst->fd[0], &f->pixels[(src->y + y) * 6 + src->x + damage->x],
			n, dst->offset[0] + (size_t)y * dst->stride[0] + damage->x * 4) == (ssize_t)n);
	}
	if (f->delayed_write == -2) {
		int pipe_fds[2];
		assert(pipe(pipe_fds) == 0);
		*fence = pipe_fds[0];
		f->delayed_write = pipe_fds[1];
	}
	return true;
}

static void sample(struct fixture *f) {
	tp_wire_capture_sample(f->target, TP_WIRE_CAPTURE_CONTENT,
		&(struct tp_wire_capture_sample){.width = 6, .height = 4, .data = f, .timestamp = {17, 313},
			.read_shm = read_pixels, .copy_dmabuf = copy_dma});
}

static bool importable(const struct tp_wire_dmabuf *a, void *data) {
	return a->format == DRM_FORMAT_XRGB8888 && a->modifier == DRM_FORMAT_MOD_LINEAR;
}

static void window_changed(struct tp_wire_window *window, void *data) {
	struct fixture *f = data;
	if (!tp_wire_window_current(window)->mapped) {
		f->window = NULL;
		return;
	}
	f->window = tp_wire_capture_window(window);
	assert(tp_wire_capture_configure(f->window, TP_WIRE_CAPTURE_CONTENT, 6, 4, 0, false));
}

static void init(struct fixture *f) {
	f->delayed_write = -1;
	f->loop = tam_loop_new();
	assert(f->loop);
	f->display = tp_wire_display_create(f->loop);
	assert(f->display);
	static const struct tp_wire_dmabuf_format format = {DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR};
	assert(tp_wire_surface_enable(f->display, &(struct tp_wire_surface_options){
		.device = 1, .formats = &format, .format_count = 1, .importable = importable}));
	struct tp_wire_seat *seat = tp_wire_seat_enable(f->display,
		&(struct tp_wire_seat_options){.name = "seat0"});
	assert(seat && tp_wire_seat_capabilities(seat, TP_WIRE_POINTER));
	assert(tp_wire_shell_enable(f->display, &(struct tp_wire_shell_options){
		.changed = window_changed, .data = f}));
	assert(tp_wire_desktop_enable(f->display, &(struct tp_wire_desktop_options){0}));
	assert(tp_wire_lock_idle_enable(f->display, &(struct tp_wire_lock_idle_options){0}));
	assert(tp_wire_capture_enable(f->display, &(struct tp_wire_capture_options){
		.data = f, .device = 1, .formats = &format, .format_count = 1, .request = request}));
	f->output = tp_wire_output_create(f->display, &(struct tp_wire_output_state){
		.name = "capture-test", .description = "", .make = "", .model = "",
		.width = 6, .height = 4, .refresh_mhz = 60000, .scale = 2,
		.logical_width = 3, .logical_height = 4, .transform = WL_OUTPUT_TRANSFORM_90});
	assert(f->output);
	f->target = tp_wire_capture_output(f->output);
	assert(tp_wire_capture_configure(f->target, TP_WIRE_CAPTURE_CONTENT, 6, 4,
		WL_OUTPUT_TRANSFORM_90, true));
	for (unsigned i = 0; i < 24; i++)
		f->pixels[i] = 0xff004200u + i;
}

static void sc_buffer(void *data, struct zwlr_screencopy_frame_v1 *proxy,
	uint32_t fmt, uint32_t w, uint32_t h, uint32_t stride) {
	struct frame *v = data;
	v->format = fmt;
	v->width = w;
	v->height = h;
	v->stride = stride;
}
static void sc_flags(void *data, struct zwlr_screencopy_frame_v1 *proxy, uint32_t flags) {
	assert(flags == 0);
}
static void sc_ready(void *data, struct zwlr_screencopy_frame_v1 *proxy,
	uint32_t hi, uint32_t lo, uint32_t nsec) {
	assert(hi == 0 && lo == 17 && nsec == 313);
	((struct frame *)data)->ready++;
}
static void sc_failed(void *data, struct zwlr_screencopy_frame_v1 *proxy) {
	((struct frame *)data)->failed++;
}
static void sc_damage(void *data, struct zwlr_screencopy_frame_v1 *proxy,
	uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
	((struct frame *)data)->damage = (struct tp_wire_capture_box){x, y, w, h};
}
static void sc_dma(void *data, struct zwlr_screencopy_frame_v1 *proxy,
	uint32_t fmt, uint32_t w, uint32_t h) {
	assert(fmt == DRM_FORMAT_XRGB8888);
	((struct frame *)data)->dma++;
}
static void sc_done(void *data, struct zwlr_screencopy_frame_v1 *proxy) {
	((struct frame *)data)->negotiated++;
}

static const struct zwlr_screencopy_frame_v1_listener sc_listener = {
	sc_buffer, sc_flags, sc_ready, sc_failed, sc_damage, sc_dma, sc_done,
};

static void ext_size(void *data, struct ext_image_copy_capture_session_v1 *proxy, uint32_t w, uint32_t h) {
	struct frame *v = data;
	v->width = w;
	v->height = h;
}
static void ext_shm(void *data, struct ext_image_copy_capture_session_v1 *proxy, uint32_t format) {
	((struct frame *)data)->format = format;
}
static void ext_device(void *data, struct ext_image_copy_capture_session_v1 *proxy, struct wl_array *a) {
	dev_t device;
	assert(a->size == sizeof(device));
	memcpy(&device, a->data, sizeof(device));
	assert(device == 1);
	((struct frame *)data)->device++;
}
static void ext_dma(void *data, struct ext_image_copy_capture_session_v1 *proxy,
	uint32_t format, struct wl_array *a) {
	uint64_t modifier;
	assert(a->size == sizeof(modifier));
	memcpy(&modifier, a->data, sizeof(modifier));
	assert(format == DRM_FORMAT_XRGB8888 && modifier == DRM_FORMAT_MOD_LINEAR);
	((struct frame *)data)->dma++;
}
static void ext_done(void *data, struct ext_image_copy_capture_session_v1 *proxy) {
	((struct frame *)data)->negotiated++;
}
static void ext_stopped(void *data, struct ext_image_copy_capture_session_v1 *proxy) {
	((struct frame *)data)->stopped++;
}
static const struct ext_image_copy_capture_session_v1_listener session_listener = {
	ext_size, ext_shm, ext_device, ext_dma, ext_done, ext_stopped,
};
static void ext_transform(void *data, struct ext_image_copy_capture_frame_v1 *proxy, uint32_t transform) {
	((struct frame *)data)->transform = transform;
}
static void ext_damage(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
	int32_t x, int32_t y, int32_t w, int32_t h) {
	((struct frame *)data)->damage = (struct tp_wire_capture_box){x, y, w, h};
}
static void ext_time(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
	uint32_t hi, uint32_t lo, uint32_t nsec) {
	assert(hi == 0 && lo == 17 && nsec == 313);
}
static void ext_ready(void *data, struct ext_image_copy_capture_frame_v1 *proxy) {
	((struct frame *)data)->ready++;
}
static void ext_failed(void *data, struct ext_image_copy_capture_frame_v1 *proxy, uint32_t reason) {
	((struct frame *)data)->failed = reason + 1;
}
static const struct ext_image_copy_capture_frame_v1_listener frame_listener = {
	ext_transform, ext_damage, ext_time, ext_ready, ext_failed,
};

static int storage(unsigned size, bool seal) {
	int fd = memfd_create("capture-test", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	assert(fd >= 0 && ftruncate(fd, size) == 0);
	if (seal)
		assert(fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) == 0);
	return fd;
}

static struct wl_buffer *shm(struct peer *p, const struct frame *v, int fd) {
	struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, v->stride * v->height);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, v->width, v->height,
		v->stride, v->format);
	wl_shm_pool_destroy(pool);
	return b;
}

static struct wl_buffer *dma(struct peer *p, int fd) {
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(p->dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0, 0, 24, 0, 0);
	struct wl_buffer *b = zwp_linux_buffer_params_v1_create_immed(params, 6, 4,
		DRM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	return b;
}

static struct ext_image_copy_capture_frame_v1 *capture(
	struct ext_image_copy_capture_session_v1 *session, struct frame *v, struct wl_buffer *b) {
	struct ext_image_copy_capture_frame_v1 *frame = ext_image_copy_capture_session_v1_create_frame(session);
	ext_image_copy_capture_frame_v1_add_listener(frame, &frame_listener, v);
	ext_image_copy_capture_frame_v1_attach_buffer(frame, b);
	ext_image_copy_capture_frame_v1_capture(frame);
	return frame;
}

static void window_configured(void *data, struct xdg_surface *surface, uint32_t serial) {
	xdg_surface_ack_configure(surface, serial);
	*(bool *)data = true;
}
static const struct xdg_surface_listener xdg_listener = {window_configured};

static void top_configured(void *data, struct xdg_toplevel *t, int32_t w, int32_t h,
	struct wl_array *states) {}
static void top_closed(void *data, struct xdg_toplevel *t) {}
static const struct xdg_toplevel_listener top_listener = {
	.configure = top_configured, .close = top_closed,
};

static void window_capture(struct fixture *f, struct peer *p) {
	bool configured = false;
	struct wl_surface *surface = wl_compositor_create_surface(p->compositor);
	struct xdg_surface *role = xdg_wm_base_get_xdg_surface(p->wm, surface);
	xdg_surface_add_listener(role, &xdg_listener, &configured);
	struct xdg_toplevel *top = xdg_surface_get_toplevel(role);
	xdg_toplevel_add_listener(top, &top_listener, NULL);
	wl_surface_commit(surface);
	roundtrip(f, p);
	assert(configured);

	struct frame v = {.width = 6, .height = 4, .stride = 24, .format = WL_SHM_FORMAT_XRGB8888};
	int input_fd = storage(96, true);
	struct wl_buffer *input = shm(p, &v, input_fd);
	wl_surface_attach(surface, input, 0, 0);
	wl_surface_commit(surface);
	roundtrip(f, p);
	assert(p->window && f->window);
	struct ext_image_capture_source_v1 *src =
		ext_foreign_toplevel_image_capture_source_manager_v1_create_source(p->window_source, p->window);
	struct ext_image_copy_capture_session_v1 *s =
		ext_image_copy_capture_manager_v1_create_session(p->copy, src, 0);
	ext_image_copy_capture_session_v1_add_listener(s, &session_listener, &v);
	ext_image_capture_source_v1_destroy(src);
	roundtrip(f, p);
	assert(v.negotiated == 1 && !v.dma);
	int fd = storage(96, true);
	struct wl_buffer *b = shm(p, &v, fd);
	struct ext_image_copy_capture_frame_v1 *frame = capture(s, &v, b);
	roundtrip(f, p);
	tp_wire_capture_sample(f->window, TP_WIRE_CAPTURE_CONTENT,
		&(struct tp_wire_capture_sample){.width = 6, .height = 4, .data = f,
			.timestamp = {17, 313}, .read_shm = read_pixels});
	roundtrip(f, p);
	uint32_t actual[24];
	assert(v.ready == 1 && v.transform == 0);
	assert(pread(fd, actual, sizeof(actual), 0) == sizeof(actual));
	assert(!memcmp(actual, f->pixels, sizeof(actual)));
	ext_image_copy_capture_frame_v1_destroy(frame);
	frame = capture(s, &v, b);
	xdg_toplevel_destroy(top);
	roundtrip(f, p);
	assert(v.stopped == 1 && v.failed == 3 && v.ready == 1);
	ext_image_copy_capture_frame_v1_destroy(frame);
	ext_image_copy_capture_session_v1_destroy(s);
	wl_buffer_destroy(b);
	wl_buffer_destroy(input);
	xdg_surface_destroy(role);
	wl_surface_destroy(surface);
	close(input_fd);
	close(fd);
}

struct cursor_events {unsigned enter, leave, position, hotspot;};
static void cursor_enter(void *data, struct ext_image_copy_capture_cursor_session_v1 *s) {
	((struct cursor_events *)data)->enter++;
}
static void cursor_leave(void *data, struct ext_image_copy_capture_cursor_session_v1 *s) {
	((struct cursor_events *)data)->leave++;
}
static void cursor_position(void *data, struct ext_image_copy_capture_cursor_session_v1 *s,
	int32_t x, int32_t y) {
	assert(x == 3 && y == 4);
	((struct cursor_events *)data)->position++;
}
static void cursor_hotspot(void *data, struct ext_image_copy_capture_cursor_session_v1 *s,
	int32_t x, int32_t y) {
	assert(x == 1 && y == 2);
	((struct cursor_events *)data)->hotspot++;
}
static const struct ext_image_copy_capture_cursor_session_v1_listener cursor_listener = {
	cursor_enter, cursor_leave, cursor_position, cursor_hotspot,
};

static void cursor_capture(struct fixture *f, struct peer *p) {
	assert(tp_wire_capture_configure(f->target, TP_WIRE_CAPTURE_CURSOR, 2, 2, 0, false));
	tp_wire_capture_cursor(f->target, true, 3, 4, 1, 2);
	struct wl_pointer *pointer = wl_seat_get_pointer(p->seat);
	struct ext_image_capture_source_v1 *src =
		ext_output_image_capture_source_manager_v1_create_source(p->source, p->output);
	struct ext_image_copy_capture_cursor_session_v1 *cursor =
		ext_image_copy_capture_manager_v1_create_pointer_cursor_session(p->copy, src, pointer);
	struct cursor_events events = {0};
	ext_image_copy_capture_cursor_session_v1_add_listener(cursor, &cursor_listener, &events);
	struct ext_image_copy_capture_session_v1 *s =
		ext_image_copy_capture_cursor_session_v1_get_capture_session(cursor);
	struct frame v = {.stride = 8};
	ext_image_copy_capture_session_v1_add_listener(s, &session_listener, &v);
	ext_image_capture_source_v1_destroy(src);
	roundtrip(f, p);
	assert(events.enter == 1 && events.position == 1 && events.hotspot == 1);
	assert(v.negotiated == 1 && v.format == WL_SHM_FORMAT_ARGB8888 && v.width == 2);
	int fd = storage(16, true);
	struct wl_buffer *b = shm(p, &v, fd);
	struct ext_image_copy_capture_frame_v1 *frame = capture(s, &v, b);
	roundtrip(f, p);
	assert(f->last_request == TP_WIRE_CAPTURE_CURSOR);
	tp_wire_capture_sample(f->target, TP_WIRE_CAPTURE_CURSOR,
		&(struct tp_wire_capture_sample){.width = 2, .height = 2, .data = f,
			.timestamp = {17, 313}, .read_shm = read_pixels});
	roundtrip(f, p);
	uint32_t actual[4];
	assert(v.ready == 1 && pread(fd, actual, 16, 0) == 16);
	assert(actual[0] == f->pixels[0] && actual[3] == f->pixels[7]);
	tp_wire_capture_cursor(f->target, false, 3, 4, 1, 2);
	roundtrip(f, p);
	assert(events.leave == 1);
	ext_image_copy_capture_frame_v1_destroy(frame);
	ext_image_copy_capture_session_v1_destroy(s);
	ext_image_copy_capture_cursor_session_v1_destroy(cursor);
	wl_pointer_destroy(pointer);
	wl_buffer_destroy(b);
	close(fd);
}

int main(void) {
	struct fixture f = {0};
	struct peer p = {0}, ordinary = {0}, locker = {0};
	init(&f);
	connect_peer(&f, &ordinary, 0);
	assert(!ordinary.capture_globals);
	disconnect_peer(&ordinary);
	connect_peer(&f, &p, TP_WIRE_ROLE_CAPTURE);
	assert(p.capture_globals == 4 && p.output && p.shm && p.dmabuf);

	struct frame region = {0}, ext = {0};
	struct zwlr_screencopy_frame_v1 *sc =
		zwlr_screencopy_manager_v1_capture_output_region(p.sc, 0, p.output, -1, 1, 3, 2);
	zwlr_screencopy_frame_v1_add_listener(sc, &sc_listener, &region);
	struct ext_image_capture_source_v1 *source =
		ext_output_image_capture_source_manager_v1_create_source(p.source, p.output);
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(p.copy, source, 0);
	ext_image_copy_capture_session_v1_add_listener(session, &session_listener, &ext);
	ext_image_capture_source_v1_destroy(source);
	roundtrip(&f, &p);
	assert(region.negotiated == 1 && region.dma == 1 && region.width == 4 && region.height == 3);
	assert(ext.negotiated == 1 && ext.width == 6 && ext.height == 4 && ext.device == 1 && ext.dma == 1);

	int sc_fd = storage(region.height * region.stride, true);
	struct wl_buffer *sc_buf = shm(&p, &region, sc_fd);
	zwlr_screencopy_frame_v1_copy_with_damage(sc, sc_buf);
	ext.stride = 32;
	int ext_fd = storage(ext.height * ext.stride, false);
	assert(fcntl(ext_fd, F_SETFL, O_APPEND) == 0);
	struct wl_buffer *ext_buf = shm(&p, &ext, ext_fd);
	struct ext_image_copy_capture_frame_v1 *frame = capture(session, &ext, ext_buf);
	roundtrip(&f, &p);
	assert(f.requests == 1);
	sample(&f);
	roundtrip(&f, &p);
	assert(f.reads == 1 && region.ready == 1 && ext.ready == 1);
	assert(ext.transform == WL_OUTPUT_TRANSFORM_90 && ext.damage.width == 6);
	uint32_t region_pixels[12], padded[32];
	assert(pread(sc_fd, region_pixels, sizeof(region_pixels), 0) == sizeof(region_pixels));
	assert(pread(ext_fd, padded, sizeof(padded), 0) == sizeof(padded));
	for (unsigned y = 0; y < 3; y++)
		for (unsigned x = 0; x < 4; x++)
			assert(region_pixels[y * 4 + x] == f.pixels[(y + 1) * 6 + x + 1]);
	for (unsigned y = 0; y < 4; y++) {
		assert(!memcmp(padded + 8 * y, f.pixels + 6 * y, 24));
		assert(padded[8 * y + 6] == 0 && padded[8 * y + 7] == 0);
	}
	zwlr_screencopy_frame_v1_destroy(sc);
	ext_image_copy_capture_frame_v1_destroy(frame);
	wl_buffer_destroy(sc_buf);
	close(sc_fd);

	frame = capture(session, &ext, ext_buf);
	roundtrip(&f, &p);
	assert(f.requests == 1);
	f.pixels[8] = 0xffaabbcc;
	tp_wire_capture_damage(f.target, TP_WIRE_CAPTURE_CONTENT,
		&(struct tp_wire_capture_box){2, 1, 1, 1});
	assert(f.requests == 2);
	sample(&f);
	roundtrip(&f, &p);
	assert(ext.ready == 2 && ext.damage.x == 2 && ext.damage.y == 1 && ext.damage.width == 1);
	assert(pread(ext_fd, padded, sizeof(padded), 0) == sizeof(padded) && padded[10] == f.pixels[8]);
	ext_image_copy_capture_frame_v1_destroy(frame);
	wl_buffer_destroy(ext_buf);
	close(ext_fd);

	int gpu_fd = storage(96, true);
	struct wl_buffer *gpu = dma(&p, gpu_fd);
	tp_wire_capture_damage(f.target, TP_WIRE_CAPTURE_CONTENT, NULL);
	frame = capture(session, &ext, gpu);
	roundtrip(&f, &p);
	struct frame mixed = {0};
	sc = zwlr_screencopy_manager_v1_capture_output(p.sc, 0, p.output);
	zwlr_screencopy_frame_v1_add_listener(sc, &sc_listener, &mixed);
	roundtrip(&f, &p);
	assert(mixed.negotiated == 1);
	sc_fd = storage(96, true);
	sc_buf = shm(&p, &mixed, sc_fd);
	zwlr_screencopy_frame_v1_copy(sc, sc_buf);
	roundtrip(&f, &p);
	sample(&f);
	roundtrip(&f, &p);
	assert(ext.ready == 3 && mixed.ready == 1 && f.copies == 1 && f.reads == 3);
	assert(f.copies_before_read == 1);
	zwlr_screencopy_frame_v1_destroy(sc);
	wl_buffer_destroy(sc_buf);
	close(sc_fd);
	assert(pread(gpu_fd, padded, 96, 0) == 96 && !memcmp(padded, f.pixels, 96));
	ext_image_copy_capture_frame_v1_destroy(frame);

	tp_wire_capture_damage(f.target, TP_WIRE_CAPTURE_CONTENT, NULL);
	window_capture(&f, &p);
	cursor_capture(&f, &p);
	frame = capture(session, &ext, gpu);
	roundtrip(&f, &p);
	f.delayed_write = -2;
	sample(&f);
	roundtrip(&f, &p);
	assert(ext.ready == 3 && !ext.failed && f.delayed_write >= 0);
	connect_peer(&f, &locker, TP_WIRE_ROLE_LOCKER);
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(locker.lock);
	roundtrip(&f, &locker);
	roundtrip(&f, &p);
	assert(ext.stopped == 1 && !ext.failed);
	close(f.delayed_write);
	assert(tam_loop_iterate(f.loop, 0) == 0);
	roundtrip(&f, &p);
	assert(ext.failed == 3 && ext.ready == 3);
	ext_image_copy_capture_frame_v1_destroy(frame);
	ext_image_copy_capture_session_v1_destroy(session);
	wl_buffer_destroy(gpu);
	close(gpu_fd);

	wl_proxy_destroy((struct wl_proxy *)lock);
	disconnect_peer(&locker);
	tp_wire_output_remove(f.output);
	disconnect_peer(&p);
	tp_wire_display_destroy(f.display);
	tam_loop_free(f.loop);
	puts("native capture passed (SHM pixels, DMA-BUF protocol, and lock during GPU completion)");
	return 0;
}
