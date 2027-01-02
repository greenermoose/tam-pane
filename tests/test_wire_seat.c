/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "cursor-shape-v1-client-protocol.h"
#include "tam-panel-hover-v1-client-protocol.h"
#include "tam-guide-v1-client-protocol.h"
#include "tam-pointer-warp-v1-client-protocol.h"
#include "wire_seat_client.h"
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *surface[8];
	unsigned count, cursors, warps;
	struct tp_wire_surface *warp_surface;
	double warp_x, warp_y;
	struct tp_wire_cursor_request cursor;
};

struct client {
	struct wire_peer peer;
	struct wp_cursor_shape_manager_v1 *shapes;
	struct tam_panel_hover_v1 *hover;
	struct tam_guide_v1 *guide;
	struct tam_pointer_warp_v1 *warp;
	unsigned requests;
	struct wl_subcompositor *subcompositor;
	struct wl_shm *shm;
	struct wl_surface *surface;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct pointer_trace pointer_trace;
	struct wl_surface *keyboard_focus;
	unsigned keymaps, repeats, keys, modifiers, enters, leaves;
	uint32_t held, depressed, shape_version;
};

static void keymap(void *data, struct wl_keyboard *k, uint32_t format, int32_t fd,
	uint32_t size) {
	struct client *c = data;
	assert(format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 100);
	assert((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
	assert(fcntl(fd, F_GET_SEALS) & F_SEAL_WRITE);
	int flags = c->peer.version < 7 ? MAP_SHARED : MAP_PRIVATE;
	char *text = mmap(NULL, size, PROT_READ, flags, fd, 0);
	assert(text != MAP_FAILED && text[size - 1] == 0 && strstr(text, "xkb_keymap"));
	assert(munmap(text, size) == 0);
	close(fd);
	c->keymaps++;
}

static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface, struct wl_array *keys) {
	struct client *c = data;
	assert(c->keymaps && !c->keyboard_focus && serial);
	assert(c->peer.version < 4 || c->repeats);
	c->keyboard_focus = surface;
	c->held = keys->size / sizeof(uint32_t);
	if (c->held)
		assert(((uint32_t *)keys->data)[0] == KEY_LEFTSHIFT);
	c->enters++;
}

static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface) {
	struct client *c = data;
	assert(c->keyboard_focus == surface && serial);
	c->keyboard_focus = NULL;
	c->leaves++;
}

static void key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time,
	uint32_t code, uint32_t state) {
	struct client *c = data;
	assert(c->keyboard_focus && serial && code == KEY_LEFTSHIFT);
	c->keys++;
}

static void modifiers(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
	struct client *c = data;
	assert(c->keyboard_focus && serial);
	c->depressed = depressed;
	c->modifiers++;
}

static void repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {
	struct client *c = data;
	assert(c->keymaps > c->repeats && rate == 25 && delay == 600);
	c->repeats++;
}

static const struct wl_keyboard_listener keyboard_listener = {
	keymap, keyboard_enter, keyboard_leave, key, modifiers, repeat,
};

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct client *c = data;
	seat_global(&c->peer, r, name, interface, version);
	if (!strcmp(interface, "tam_guide_v1"))
		c->guide = wl_registry_bind(r, name, &tam_guide_v1_interface, 1);
	if (!strcmp(interface, "tam_panel_hover_v1"))
		c->hover = wl_registry_bind(r, name, &tam_panel_hover_v1_interface, 1);
	if (!strcmp(interface, "tam_pointer_warp_v1"))
		c->warp = wl_registry_bind(r, name, &tam_pointer_warp_v1_interface, 1);
	if (!strcmp(interface, "wl_subcompositor"))
		c->subcompositor = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(interface, "wl_shm"))
		c->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, "wp_cursor_shape_manager_v1")) {
		assert(version == 2);
		c->shapes = wl_registry_bind(r, name, &wp_cursor_shape_manager_v1_interface,
			c->shape_version);
	}
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void created(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	assert(f->count < 8);
	f->surface[f->count++] = surface;
}

static void cursor(const struct tp_wire_cursor_request *request, void *data) {
	struct fixture *f = data;
	f->cursor = *request;
	f->cursors++;
}

static void warp_cb(struct tp_wire_surface *surface, double x, double y, void *data) {
	struct fixture *f = data;
	f->warp_surface = surface;
	f->warp_x = x;
	f->warp_y = y;
	f->warps++;
}

static void setup(struct fixture *f, unsigned capabilities) {
	*f = (struct fixture){0};
	f->loop = tam_loop_new();
	f->display = tp_wire_display_create(f->loop);
	assert(f->display && tp_wire_surface_enable(f->display,
		&(struct tp_wire_surface_options){.created = created, .data = f}));
	f->seat = tp_wire_seat_enable(f->display, &(struct tp_wire_seat_options){
		.name = "seat0", .cursor = cursor, .warp = warp_cb, .data = f});
	assert(f->seat);
	assert(!tp_wire_seat_capabilities(f->seat, TP_WIRE_KEYBOARD));
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us,de"}, NULL)
		== TAM_KEYMAP_OK);
	assert(tp_wire_seat_keymap(f->seat, &map, 25, 600));
	assert(tp_wire_seat_capabilities(f->seat, capabilities));
}

static void sync_client(struct fixture *f, struct client *c) {
	bool seen = false;
	wl_callback_add_listener(wl_display_sync(c->peer.display), &sync_listener, &seen);
	for (unsigned n = 0; n < 100 && !seen; n++) {
		assert(wl_display_flush(c->peer.display) >= 0);
		assert(tam_loop_iterate(f->loop, 0) == 0);
		assert(read_peer(c->peer.display) >= 0);
	}
	assert(seen);
}

static void connect_client(struct fixture *f, struct client *c, uint32_t version,
	uint32_t shape_version) {
	*c = (struct client){.peer.version = version, .shape_version = shape_version};
	int sockets[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	assert(tp_wire_display_adopt(f->display, sockets[0], 0));
	c->peer.display = wl_display_connect_to_fd(sockets[1]);
	assert(c->peer.display);
	c->peer.registry = wl_display_get_registry(c->peer.display);
	wl_registry_add_listener(c->peer.registry, &globals, c);
	sync_client(f, c);
	assert(c->peer.seat && c->peer.compositor && c->shapes && c->subcompositor);
	c->surface = wl_compositor_create_surface(c->peer.compositor);
	sync_client(f, c);
}

static void devices(struct fixture *f, struct client *c) {
	c->pointer = wl_seat_get_pointer(c->peer.seat);
	c->keyboard = wl_seat_get_keyboard(c->peer.seat);
	wl_pointer_add_listener(c->pointer, &pointer_listener, &c->pointer_trace);
	wl_keyboard_add_listener(c->keyboard, &keyboard_listener, c);
	sync_client(f, c);
}

static void disconnect_client(struct client *c) {
	if (c->pointer)
		wl_pointer_destroy(c->pointer);
	if (c->keyboard)
		wl_keyboard_destroy(c->keyboard);
	if (c->surface)
		wl_proxy_destroy((struct wl_proxy *)c->surface);
	wl_proxy_destroy((struct wl_proxy *)c->shapes);
	if (c->guide) tam_guide_v1_destroy(c->guide);
	if (c->warp) tam_pointer_warp_v1_destroy(c->warp);
	if (c->hover)
		wl_proxy_destroy((struct wl_proxy *)c->hover);
	wl_seat_destroy(c->peer.seat);
	wl_compositor_destroy(c->peer.compositor);
	wl_proxy_destroy((struct wl_proxy *)c->subcompositor);
	wl_proxy_destroy((struct wl_proxy *)c->shm);
	wl_registry_destroy(c->peer.registry);
	wl_display_disconnect(c->peer.display);
}

static void finish(struct fixture *f) {
	tp_wire_display_destroy(f->display);
	tam_loop_free(f->loop);
}

static void show_guide(void *data, struct tam_guide_v1 *guide, struct wl_surface *surface) {
	struct client *c = data;
	assert(c->surface == surface);
	c->requests++;
}

static void test_focus(void) {
	struct fixture f;
	struct client a, b;
	setup(&f, TP_WIRE_POINTER | TP_WIRE_KEYBOARD);
	connect_client(&f, &a, 9, 2);
	connect_client(&f, &b, 5, 1);
	devices(&f, &a);
	static const struct tam_guide_v1_listener listener = {.show = show_guide};
	assert(a.guide && !tp_wire_surface_guide(f.surface[0]));
	tam_guide_v1_add_listener(a.guide, &listener, &a);
	tam_guide_v1_enable(a.guide, a.surface);
	sync_client(&f, &a);
	tp_wire_seat_keyboard_focus(f.seat, f.surface[0]);
	tp_wire_seat_pointer_focus(f.seat, f.surface[0], 512, -256);
	assert(tp_wire_surface_guide(f.surface[0]));
	sync_client(&f, &a);
	assert(a.requests == 1);
	assert(tp_wire_seat_key(f.seat, 42, KEY_LEFTSHIFT, true));
	assert(!tp_wire_seat_key(f.seat, 43, KEY_LEFTSHIFT, true));
	tp_wire_seat_modifiers(f.seat, 1, 0, 0, 0);
	sync_client(&f, &a);
	assert(a.enters == 1 && a.keys == 1 && a.modifiers == 2 && a.depressed == 1);
	assert(a.pointer_trace.enters == 1 && a.pointer_trace.frames == 1);
	tp_wire_seat_motion(f.seat, 44, 512, -256);
	tp_wire_seat_motion(f.seat, 45, 513, -256);
	tp_wire_seat_pointer_frame(f.seat);
	tp_wire_seat_scroll(f.seat, &(struct tp_wire_scroll){.time = 46,
		.distance = 64, .value120 = 30, .relative_direction = 1});
	tp_wire_seat_pointer_frame(f.seat);
	sync_client(&f, &a);
	assert(a.pointer_trace.motions == 1 && a.pointer_trace.value120 == 1 &&
		a.pointer_trace.directions == 1 && a.pointer_trace.frames == 3);

	struct wp_cursor_shape_device_v1 *shape = wp_cursor_shape_manager_v1_get_pointer(a.shapes, a.pointer);
	wp_cursor_shape_device_v1_set_shape(shape, a.pointer_trace.serial, 36);
	sync_client(&f, &a);
	assert(f.cursor.kind == TP_WIRE_CURSOR_SHAPE && f.cursor.shape == 36);
	struct wl_surface *image = wl_compositor_create_surface(a.peer.compositor);
	wl_pointer_set_cursor(a.pointer, a.pointer_trace.serial, image, 5, 6);
	wl_surface_offset(image, -2, 3);
	wl_surface_commit(image);
	sync_client(&f, &a);
	assert(f.cursor.kind == TP_WIRE_CURSOR_SURFACE && f.cursor.surface == f.surface[2]);
	assert(f.cursor.hotspot_x == 7 && f.cursor.hotspot_y == 3);
	assert(tp_wire_surface_current(f.surface[2])->input &&
		!tp_region_not_empty(tp_wire_surface_current(f.surface[2])->input));
	wl_surface_destroy(image);
	sync_client(&f, &a);
	assert(f.cursor.kind == TP_WIRE_CURSOR_DEFAULT);

	tp_wire_seat_keyboard_focus(f.seat, f.surface[1]);
	tp_wire_seat_pointer_focus(f.seat, f.surface[1], 0, 0);
	wp_cursor_shape_device_v1_set_shape(shape, a.pointer_trace.serial, 1);
	devices(&f, &b);
	sync_client(&f, &a);
	assert(a.leaves == 1 && a.pointer_trace.leaves == 1 && f.cursor.kind == TP_WIRE_CURSOR_DEFAULT);
	assert(b.held == 1 && b.enters == 1 && b.depressed == 1 && b.pointer_trace.enters == 1);
	assert(tp_wire_seat_key(f.seat, 48, KEY_LEFTSHIFT, false) && b.keys == 0);
	tp_wire_seat_modifiers(f.seat, 0, 0, 0, 0);
	for (unsigned i = 0; i < 4; i++) {
		tp_wire_seat_scroll(f.seat, &(struct tp_wire_scroll){.time = 50 + i,
			.distance = 64, .value120 = 30, .source = WL_POINTER_AXIS_SOURCE_WHEEL_TILT});
		tp_wire_seat_pointer_frame(f.seat);
	}
	sync_client(&f, &b);
	struct tam_keymap updated;
	assert(tam_keymap_compile(&updated, &(struct tam_keymap_spec){.layouts = "de"}, NULL)
		== TAM_KEYMAP_OK);
	assert(!tp_wire_seat_keymap(f.seat, &updated, -1, 600));
	assert(tp_wire_seat_keymap(f.seat, &updated, 25, 600));
	sync_client(&f, &b);
	assert(b.keymaps == 2 && b.repeats == 2);
	assert(b.keys == 1 && b.depressed == 0 && b.pointer_trace.discrete == 1 &&
		b.pointer_trace.axes == 1 && b.pointer_trace.sources == 1 &&
		b.pointer_trace.frames == 2 && !b.pointer_trace.value120);
	assert(tp_wire_seat_capabilities(f.seat, 0));
	sync_client(&f, &b);
	assert(!b.peer.capabilities && b.leaves == 1 && b.pointer_trace.leaves == 1);
	struct wl_pointer *inert = wl_seat_get_pointer(b.peer.seat);
	struct pointer_trace inert_trace = {0};
	wl_pointer_add_listener(inert, &pointer_listener, &inert_trace);
	sync_client(&f, &b);
	assert(tp_wire_seat_capabilities(f.seat, TP_WIRE_POINTER | TP_WIRE_KEYBOARD));
	tp_wire_seat_pointer_focus(f.seat, f.surface[0], 10, 20);
	tp_wire_seat_keyboard_focus(f.seat, f.surface[0]);
	sync_client(&f, &a);
	assert(a.enters == 1 && a.pointer_trace.enters == 1);
	struct wl_pointer *fresh = wl_seat_get_pointer(a.peer.seat);
	struct pointer_trace trace = {0};
	wl_pointer_add_listener(fresh, &pointer_listener, &trace);
	sync_client(&f, &a);
	assert(trace.enters == 1 && !inert_trace.enters);
	wp_cursor_shape_device_v1_set_shape(shape, trace.serial, 1);
	sync_client(&f, &a);
	assert(f.cursor.kind == TP_WIRE_CURSOR_DEFAULT);
	wl_pointer_release(fresh);
	wl_pointer_release(inert);
	wp_cursor_shape_device_v1_destroy(shape);
	disconnect_client(&b);
	disconnect_client(&a);
	finish(&f);
}

static void expect_error(struct fixture *f, struct client *c,
	const struct wl_interface *expected, uint32_t code) {
	int result = 0;
	assert(wl_display_flush(c->peer.display) >= 0);
	for (unsigned n = 0; n < 100 && result >= 0; n++) {
		assert(tam_loop_iterate(f->loop, 0) == 0);
		result = read_peer(c->peer.display);
	}
	const struct wl_interface *interface = NULL;
	assert(result < 0 && wl_display_get_protocol_error(c->peer.display, &interface, NULL) == code);
	assert(interface == expected);
}

static void test_errors(void) {
	struct fixture f;
	struct client c;
	setup(&f, TP_WIRE_POINTER);
	connect_client(&f, &c, 9, 1);
	c.keyboard = wl_seat_get_keyboard(c.peer.seat);
	expect_error(&f, &c, &wl_seat_interface, WL_SEAT_ERROR_MISSING_CAPABILITY);
	disconnect_client(&c);
	connect_client(&f, &c, 9, 1);
	c.pointer = wl_seat_get_pointer(c.peer.seat);
	wl_pointer_add_listener(c.pointer, &pointer_listener, &c.pointer_trace);
	sync_client(&f, &c);
	tp_wire_seat_pointer_focus(f.seat, f.surface[1], 0, 0);
	sync_client(&f, &c);
	struct wp_cursor_shape_device_v1 *shape =
		wp_cursor_shape_manager_v1_get_pointer(c.shapes, c.pointer);
	wp_cursor_shape_device_v1_set_shape(shape, c.pointer_trace.serial, 35);
	expect_error(&f, &c, &wp_cursor_shape_device_v1_interface, 1);
	wl_proxy_destroy((struct wl_proxy *)shape);
	disconnect_client(&c);

	connect_client(&f, &c, 9, 2);
	c.pointer = wl_seat_get_pointer(c.peer.seat);
	wl_pointer_add_listener(c.pointer, &pointer_listener, &c.pointer_trace);
	struct wl_surface *image = wl_compositor_create_surface(c.peer.compositor);
	struct wl_subsurface *sub = wl_subcompositor_get_subsurface(c.subcompositor,
		image, c.surface);
	wl_subsurface_destroy(sub);
	sync_client(&f, &c);
	tp_wire_seat_pointer_focus(f.seat, f.surface[2], 0, 0);
	sync_client(&f, &c);
	wl_pointer_set_cursor(c.pointer, c.pointer_trace.serial, image, 1, 1);
	expect_error(&f, &c, &wl_pointer_interface, WL_POINTER_ERROR_ROLE);
	wl_proxy_destroy((struct wl_proxy *)image);
	disconnect_client(&c);
	finish(&f);
}

/* An image of width by height pixels, attached at scale 2 and committed. */
static struct wl_buffer *odd_image(struct client *c, struct wl_surface *surface,
	int32_t width, int32_t height) {
	int fd = memfd_create("image", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, width * height * 4) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, width * height * 4);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		width * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_set_buffer_scale(surface, 2);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, width, height);
	wl_surface_commit(surface);
	return buffer;
}

/* Chromium sends pointer images whose size does not divide by their scale
 * (B55). It must stay connected, whether the image comes before or after
 * set_cursor. Other surfaces still get the protocol error. */
static void test_odd_cursor_image(void) {
	struct fixture f;
	struct client c;
	setup(&f, TP_WIRE_POINTER);
	connect_client(&f, &c, 9, 2);
	c.pointer = wl_seat_get_pointer(c.peer.seat);
	wl_pointer_add_listener(c.pointer, &pointer_listener, &c.pointer_trace);
	sync_client(&f, &c);
	tp_wire_seat_pointer_focus(f.seat, f.surface[0], 0, 0);
	sync_client(&f, &c);
	struct wl_surface *image = wl_compositor_create_surface(c.peer.compositor);
	struct wl_buffer *first = odd_image(&c, image, 25, 31);
	sync_client(&f, &c);
	wl_pointer_set_cursor(c.pointer, c.pointer_trace.serial, image, 1, 1);
	sync_client(&f, &c);
	assert(f.cursor.kind == TP_WIRE_CURSOR_SURFACE && f.cursor.surface == f.surface[1]);
	const struct tp_wire_surface_state *state = tp_wire_surface_current(f.surface[1]);
	assert(state->buffer && state->width == 12 && state->height == 15);
	unsigned updates = f.cursors;
	struct wl_buffer *second = odd_image(&c, image, 1, 1);
	sync_client(&f, &c);
	assert(f.cursors == updates + 1 && state->buffer);

	struct wl_surface *child = wl_compositor_create_surface(c.peer.compositor);
	struct wl_subsurface *sub = wl_subcompositor_get_subsurface(c.subcompositor,
		child, c.surface);
	struct wl_buffer *third = odd_image(&c, child, 25, 31);
	expect_error(&f, &c, &wl_surface_interface, WL_SURFACE_ERROR_INVALID_SIZE);
	wl_buffer_destroy(first);
	wl_buffer_destroy(second);
	wl_buffer_destroy(third);
	wl_subsurface_destroy(sub);
	wl_surface_destroy(child);
	wl_surface_destroy(image);
	disconnect_client(&c);
	finish(&f);
}

static void resize_hint(struct client *c, uint32_t serial) {
	tam_panel_hover_v1_preserve(c->hover, c->surface, serial,
		10 * 256, 10 * 256, 20 * 256, 20 * 256,
		20 * 256, 15 * 256, 40 * 256, 10 * 256);
}

static void test_resize_hover(void) {
	struct fixture f;
	struct client c;
	setup(&f, TP_WIRE_POINTER | TP_WIRE_KEYBOARD);
	connect_client(&f, &c, 9, 2);
	devices(&f, &c);
	assert(c.hover);
	struct wl_buffer *small = odd_image(&c, c.surface, 100, 100);
	sync_client(&f, &c);
	tp_wire_seat_pointer_focus(f.seat, f.surface[0], 15 * 256, 20 * 256);
	sync_client(&f, &c);
	uint32_t serial = c.pointer_trace.serial;
	double x, y;
	resize_hint(&c, serial);
	sync_client(&f, &c);
	/* Motion during negotiation changes the point to preserve. */
	tp_wire_seat_motion(f.seat, 1, 22 * 256, 15 * 256);
	struct wl_buffer *large = odd_image(&c, c.surface, 160, 120);
	sync_client(&f, &c);
	assert(tp_wire_seat_resize_hover(f.seat, f.surface[0], &x, &y));
	assert(x == 44 && y == 17.5);
	assert(!tp_wire_seat_resize_hover(f.seat, f.surface[0], &x, &y));
	/* No resize, stale serial, pointer outside the old control, press. */
	for (int i = 0; i < 4; ++i) {
		tp_wire_seat_motion(f.seat, 2, 20 * 256, 20 * 256);
		resize_hint(&c, serial + (i == 1));
		sync_client(&f, &c);
		if (i == 2)
			tp_wire_seat_motion(f.seat, 3, 30 * 256, 20 * 256);
		if (i == 3)
			tp_wire_seat_button(f.seat, 4, BTN_LEFT, true);
		struct wl_buffer *next = odd_image(&c, c.surface, 160 + 2 * i, 120);
		sync_client(&f, &c);
		assert(!tp_wire_seat_resize_hover(f.seat, f.surface[0], &x, &y));
		wl_buffer_destroy(next);
	}
	wl_buffer_destroy(small);
	wl_buffer_destroy(large);
	disconnect_client(&c);
	finish(&f);
}

static void test_pointer_warp(void) {
	struct fixture f;
	struct client a, b;
	setup(&f, TP_WIRE_POINTER | TP_WIRE_KEYBOARD);
	connect_client(&f, &a, 9, 2);
	connect_client(&f, &b, 9, 2);
	assert(a.warp && b.warp);
	struct wl_buffer *image = odd_image(&a, a.surface, 100, 100);
	struct wl_buffer *other = odd_image(&b, b.surface, 100, 100);
	/* Unfocused surface cannot warp the pointer. */
	tam_pointer_warp_v1_warp(a.warp, a.surface, 12 * 256, 8 * 256);
	sync_client(&f, &a);
	assert(f.warps == 0);
	/* Keyboard-focused surface can warp the pointer; another client cannot. */
	tp_wire_seat_keyboard_focus(f.seat, f.surface[0]);
	tam_pointer_warp_v1_warp(b.warp, b.surface, 5 * 256, 5 * 256);
	sync_client(&f, &b);
	assert(f.warps == 0);
	tam_pointer_warp_v1_warp(a.warp, a.surface, 24 * 256 + 128, 16 * 256);
	sync_client(&f, &a);
	assert(f.warps == 1 && f.warp_surface == f.surface[0]);
	assert(f.warp_x == 24.5 && f.warp_y == 16.0);
	/* Redrawing cannot renew placement. Nor can regaining focus without
	 * having used the original request. */
	struct wl_buffer *repaint = odd_image(&a, a.surface, 120, 120);
	tam_pointer_warp_v1_warp(a.warp, a.surface, 0, 0);
	sync_client(&f, &a);
	tp_wire_seat_keyboard_focus(f.seat, f.surface[1]);
	tp_wire_seat_keyboard_focus(f.seat, NULL);
	tp_wire_seat_keyboard_focus(f.seat, f.surface[1]);
	tam_pointer_warp_v1_warp(b.warp, b.surface, 0, 0);
	sync_client(&f, &b);
	assert(f.warps == 1);
	wl_buffer_destroy(repaint);
	wl_buffer_destroy(other);
	wl_buffer_destroy(image);
	disconnect_client(&a);
	disconnect_client(&b);
	finish(&f);
}

int main(void) {
	test_pointer_warp();
	test_resize_hover();
	test_focus();
	test_errors();
	test_odd_cursor_image();
	puts("native seat interop passed");
}
