/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/surface.h"
#include "ext-data-control-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"
#include "wire_seat_client.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

static const char mime[] = "text/plain";
struct client {
	struct wire_peer peer;
	struct wl_data_device_manager *manager;
	struct ext_data_control_manager_v1 *ext;
	struct zwlr_data_control_manager_v1 *wlr;
	struct zwp_primary_selection_device_manager_v1 *primary;
	struct wl_surface *surface;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wl_data_device *device;
	struct wl_data_offer *offers[32], *selection, *drag;
	unsigned count, enters, leaves, motions, drops, sends, cancelled, performed, finished;
	uint32_t action, core_version;
	bool selection_before_enter;
};
struct fixture {
	struct tp_wire_display *display;
	struct tp_wire_seat *seat;
	tam_loop_t *loop;
	struct tp_wire_surface *surfaces[8];
	unsigned count, icons;
};

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct client *c = data;
	seat_global(&c->peer, r, name, interface, version);
	if (!strcmp(interface, "wl_data_device_manager")) {
		assert(version == 4);
		c->manager = wl_registry_bind(r, name, &wl_data_device_manager_interface, c->core_version);
	} else if (!strcmp(interface, "ext_data_control_manager_v1"))
		c->ext = wl_registry_bind(r, name, &ext_data_control_manager_v1_interface, 1);
	else if (!strcmp(interface, "zwlr_data_control_manager_v1"))
		c->wlr = wl_registry_bind(r, name, &zwlr_data_control_manager_v1_interface, 1);
	else if (!strcmp(interface, "zwp_primary_selection_device_manager_v1"))
		c->primary = wl_registry_bind(r, name, &zwp_primary_selection_device_manager_v1_interface, 1);
}

static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void offered(void *data, struct wl_data_offer *o, const char *type) {
	assert(!strcmp(type, mime));
}
static void actions(void *data, struct wl_data_offer *o, uint32_t action) {}
static void action(void *data, struct wl_data_offer *o, uint32_t action) {
	((struct client *)data)->action = action;
}
static const struct wl_data_offer_listener offer_events = {offered, actions, action};

static void offer(void *data, struct wl_data_device *device, struct wl_data_offer *o) {
	struct client *c = data;
	assert(c->count < 32);
	c->offers[c->count++] = o;
	wl_data_offer_add_listener(o, &offer_events, c);
}
static void enter(void *data, struct wl_data_device *device, uint32_t serial,
	struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {
	struct client *c = data;
	assert(serial && surface == c->surface);
	c->drag = o;
	c->enters++;
	if (o && c->core_version >= 3)
		wl_data_offer_accept(o, serial, mime);
}
static void leave(void *data, struct wl_data_device *device) { ((struct client *)data)->leaves++; }
static void motion(void *data, struct wl_data_device *device, uint32_t time,
	wl_fixed_t x, wl_fixed_t y) { ((struct client *)data)->motions++; }
static void drop(void *data, struct wl_data_device *device) { ((struct client *)data)->drops++; }
static void selection(void *data, struct wl_data_device *device, struct wl_data_offer *o) {
	((struct client *)data)->selection = o;
}
static const struct wl_data_device_listener device_events = {offer, enter, leave, motion, drop, selection};

static void target(void *data, struct wl_data_source *s, const char *type) {}
static void keyboard_keymap(void *data, struct wl_keyboard *k, uint32_t format,
	int32_t fd, uint32_t size) { close(fd); }
static void keyboard_enter(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface, struct wl_array *keys) {
	struct client *c = data;
	c->selection_before_enter = c->selection != NULL;
}
static void keyboard_leave(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface) {}
static void keyboard_key(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t time, uint32_t key, uint32_t state) {}
static void keyboard_modifiers(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {}
static void keyboard_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener keyboard_events = {
	keyboard_keymap, keyboard_enter, keyboard_leave, keyboard_key, keyboard_modifiers,
	keyboard_repeat,
};

static void source_send(void *data, struct wl_data_source *s, const char *type, int32_t fd) {
	assert(!strcmp(type, mime) && write(fd, "x", 1) == 1);
	close(fd);
	((struct client *)data)->sends++;
}
static void cancelled(void *data, struct wl_data_source *s) { ((struct client *)data)->cancelled++; }
static void performed(void *data, struct wl_data_source *s) { ((struct client *)data)->performed++; }
static void finished(void *data, struct wl_data_source *s) { ((struct client *)data)->finished++; }
static void source_action(void *data, struct wl_data_source *s, uint32_t action) {}
static const struct wl_data_source_listener source_events = {
	target, source_send, cancelled, performed, finished, source_action,
};

static void created(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	assert(f->count < sizeof(f->surfaces) / sizeof(f->surfaces[0]));
	f->surfaces[f->count++] = surface;
}

static void icon(struct tp_wire_surface *surface, int32_t x, int32_t y, void *data) {
	((struct fixture *)data)->icons++;
}

static void cycle(struct fixture *f, struct client *a, struct client *b) {
	for (unsigned i = 0; i < 4; ++i) {
		assert(wl_display_flush(a->peer.display) >= 0);
		if (b)
			assert(wl_display_flush(b->peer.display) >= 0);
		for (unsigned j = 0; j < 3; ++j)
			assert(tam_loop_iterate(f->loop, 0) == 0);
		assert(read_peer(a->peer.display) >= 0);
		if (b)
			assert(read_peer(b->peer.display) >= 0);
	}
}

static void connect_client(struct fixture *f, struct client *c) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], 0));
	c->peer.version = 9;
	c->peer.display = wl_display_connect_to_fd(fd[1]);
	c->peer.registry = wl_display_get_registry(c->peer.display);
	wl_registry_add_listener(c->peer.registry, &globals, c);
	cycle(f, c, NULL);
	assert(c->manager && c->wlr && c->ext && c->primary);
	c->device = wl_data_device_manager_get_data_device(c->manager, c->peer.seat);
	wl_data_device_add_listener(c->device, &device_events, c);
	c->surface = wl_compositor_create_surface(c->peer.compositor);
	c->pointer = wl_seat_get_pointer(c->peer.seat);
	c->keyboard = wl_seat_get_keyboard(c->peer.seat);
	wl_keyboard_add_listener(c->keyboard, &keyboard_events, c);
	cycle(f, c, NULL);
}

static struct wl_data_source *make_source(struct client *c) {
	struct wl_data_source *s = wl_data_device_manager_create_data_source(c->manager);
	wl_data_source_add_listener(s, &source_events, c);
	wl_data_source_offer(s, mime);
	return s;
}

static void transfer(struct fixture *f, struct client *a, struct client *b,
	struct wl_data_offer *offer, bool valid) {
	int fd[2];
	assert(pipe2(fd, O_CLOEXEC | O_NONBLOCK) == 0);
	wl_data_offer_receive(offer, mime, fd[1]);
	close(fd[1]);
	cycle(f, a, b);
	char byte = 0;
	assert(read(fd[0], &byte, 1) == (valid ? 1 : 0));
	assert(!valid || byte == 'x');
	close(fd[0]);
}

struct primary_state {
	struct zwp_primary_selection_offer_v1 *offer;
	unsigned changes;
};

static void primary_offer(void *data, struct zwp_primary_selection_device_v1 *dev,
	struct zwp_primary_selection_offer_v1 *offer) {}
static void primary_selection(void *data, struct zwp_primary_selection_device_v1 *dev,
	struct zwp_primary_selection_offer_v1 *offer) {
	struct primary_state *state = data;
	if (state->offer)
		zwp_primary_selection_offer_v1_destroy(state->offer);
	state->offer = offer;
	state->changes++;
}
static const struct zwp_primary_selection_device_v1_listener primary_events = {
	primary_offer, primary_selection,
};

struct wlr_state {
	struct zwlr_data_control_offer_v1 *offer;
	unsigned clipboard, primary;
};

static void wlr_offer(void *data, struct zwlr_data_control_device_v1 *dev,
	struct zwlr_data_control_offer_v1 *offer) {}
static void wlr_clipboard(void *data, struct zwlr_data_control_device_v1 *dev,
	struct zwlr_data_control_offer_v1 *offer) {
	struct wlr_state *state = data;
	if (state->offer)
		zwlr_data_control_offer_v1_destroy(state->offer);
	state->offer = offer;
	state->clipboard++;
}
static void wlr_primary(void *data, struct zwlr_data_control_device_v1 *dev,
	struct zwlr_data_control_offer_v1 *offer) { ((struct wlr_state *)data)->primary++; }
static void wlr_finished(void *data, struct zwlr_data_control_device_v1 *dev) { assert(false); }
static const struct zwlr_data_control_device_v1_listener wlr_events = {
	wlr_offer, wlr_clipboard, wlr_finished, wlr_primary,
};

struct control_state {
	struct ext_data_control_offer_v1 *offers[16], *clipboard, *primary;
	unsigned count, clipboard_events, primary_events, cancelled;
};
static void ext_offer(void *data, struct ext_data_control_device_v1 *dev,
	struct ext_data_control_offer_v1 *offer) {
	struct control_state *s = data;
	assert(s->count < 16);
	s->offers[s->count++] = offer;
}
static void ext_clipboard(void *data, struct ext_data_control_device_v1 *dev,
	struct ext_data_control_offer_v1 *offer) {
	struct control_state *s = data;
	s->clipboard = offer;
	s->clipboard_events++;
}
static void ext_primary(void *data, struct ext_data_control_device_v1 *dev,
	struct ext_data_control_offer_v1 *offer) {
	struct control_state *s = data;
	s->primary = offer;
	s->primary_events++;
}
static void ext_finished(void *data, struct ext_data_control_device_v1 *dev) { assert(false); }
static const struct ext_data_control_device_v1_listener ext_events = {
	ext_offer, ext_clipboard, ext_finished, ext_primary,
};
static void ext_send(void *data, struct ext_data_control_source_v1 *s, const char *type, int32_t fd) {
	assert(!strcmp(type, mime) && write(fd, "x", 1) == 1);
	close(fd);
}
static void ext_cancelled(void *data, struct ext_data_control_source_v1 *s) {
	((struct control_state *)data)->cancelled++;
}
static const struct ext_data_control_source_v1_listener ext_source_events = {ext_send, ext_cancelled};

static void expect_error(struct fixture *f, struct client *c,
	const struct wl_interface *expected_interface, uint32_t code) {
	assert(wl_display_flush(c->peer.display) >= 0);
	for (unsigned i = 0; i < 3; ++i)
		assert(tam_loop_iterate(f->loop, 0) == 0);
	assert(read_peer(c->peer.display) < 0);
	const struct wl_interface *iface = NULL;
	uint32_t object = 0;
	assert(wl_display_get_error(c->peer.display) == EPROTO);
	assert(wl_display_get_protocol_error(c->peer.display, &iface, &object) == code &&
		iface == expected_interface && object);
}

static void destroy_offer(struct client *c, struct wl_data_offer *offer) {
	for (unsigned i = 0; i < c->count; ++i)
		if (c->offers[i] == offer) {
			c->offers[i] = NULL;
			wl_data_offer_destroy(offer);
			return;
		}
	assert(false);
}

static void destroy_client(struct client *c) {
	for (unsigned i = 0; i < c->count; ++i)
		if (c->offers[i])
			wl_data_offer_destroy(c->offers[i]);
	wl_data_device_release(c->device);
	if (c->manager)
		wl_proxy_destroy((struct wl_proxy *)c->manager);
	ext_data_control_manager_v1_destroy(c->ext);
	zwlr_data_control_manager_v1_destroy(c->wlr);
	zwp_primary_selection_device_manager_v1_destroy(c->primary);
	wl_surface_destroy(c->surface);
	wl_pointer_release(c->pointer);
	wl_keyboard_release(c->keyboard);
	wl_seat_release(c->peer.seat);
	wl_compositor_destroy(c->peer.compositor);
	wl_registry_destroy(c->peer.registry);
	wl_display_disconnect(c->peer.display);
}

int main(void) {
	struct fixture f = {.loop = tam_loop_new()};
	f.display = tp_wire_display_create(f.loop);
	assert(f.display && tp_wire_surface_enable(f.display,
		&(struct tp_wire_surface_options){.created = created, .data = &f}));
	f.seat = tp_wire_seat_enable(f.display, &(struct tp_wire_seat_options){.name = "seat0"});
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us"}, NULL) == 0);
	assert(f.seat && tp_wire_seat_keymap(f.seat, &map, 25, 600));
	assert(tp_wire_seat_capabilities(f.seat, TP_WIRE_POINTER | TP_WIRE_KEYBOARD));
	assert(tp_wire_data_enable(f.display, &(struct tp_wire_data_options){.icon = icon, .data = &f}));
	struct client a = {.core_version = 4}, b = {.core_version = 3};
	connect_client(&f, &a);
	connect_client(&f, &b);
	struct control_state control = {0};
	struct ext_data_control_device_v1 *dev = ext_data_control_manager_v1_get_data_device(b.ext, b.peer.seat);
	ext_data_control_device_v1_add_listener(dev, &ext_events, &control);
	struct wlr_state older = {0};
	struct zwlr_data_control_device_v1 *wlr = zwlr_data_control_manager_v1_get_data_device(b.wlr, b.peer.seat);
	zwlr_data_control_device_v1_add_listener(wlr, &wlr_events, &older);
	struct primary_state standard = {0};
	struct zwp_primary_selection_device_v1 *primary_device =
		zwp_primary_selection_device_manager_v1_get_device(b.primary, b.peer.seat);
	zwp_primary_selection_device_v1_add_listener(primary_device, &primary_events, &standard);
	cycle(&f, &a, &b);
	assert(control.clipboard_events == 1 && control.primary_events == 1);
	assert(older.clipboard == 1 && !older.primary && !standard.changes);

	tp_wire_seat_keyboard_focus(f.seat, f.surfaces[0]);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	uint32_t serial = tp_wire_seat_button(f.seat, 1, BTN_LEFT, true);
	assert(serial);
	struct wl_data_source *rejected = make_source(&a);
	wl_data_device_set_selection(a.device, rejected, serial + 513);
	cycle(&f, &a, &b);
	assert(!a.selection && !control.clipboard && a.cancelled == 1);
	wl_data_source_destroy(rejected);
	struct wl_data_source *clip = make_source(&a);
	wl_data_device_set_selection(a.device, clip, serial);
	cycle(&f, &a, &b);
	assert(a.selection && control.clipboard && !b.selection);
	struct wl_data_offer *stale = a.selection;
	tp_wire_seat_keyboard_focus(f.seat, f.surfaces[1]);
	cycle(&f, &a, &b);
	assert(b.selection && b.selection_before_enter);
	transfer(&f, &a, &b, stale, false);
	transfer(&f, &a, &b, b.selection, true);

	struct ext_data_control_source_v1 *ext = ext_data_control_manager_v1_create_data_source(b.ext);
	ext_data_control_source_v1_add_listener(ext, &ext_source_events, &control);
	ext_data_control_source_v1_offer(ext, mime);
	ext_data_control_device_v1_set_selection(dev, ext);
	cycle(&f, &a, &b);
	assert(a.cancelled == 2);
	wl_data_device_set_selection(a.device, NULL, serial);
	cycle(&f, &a, &b);
	assert(b.selection && control.clipboard && !control.cancelled);
	transfer(&f, &a, &b, b.selection, true);
	ext_data_control_source_v1_destroy(ext);
	cycle(&f, &a, &b);
	assert(!control.clipboard && !b.selection);

	struct ext_data_control_source_v1 *primary = ext_data_control_manager_v1_create_data_source(b.ext);
	ext_data_control_source_v1_offer(primary, mime);
	ext_data_control_device_v1_set_primary_selection(dev, primary);
	cycle(&f, &a, &b);
	assert(control.primary && standard.offer && !control.clipboard && !older.primary);
	ext_data_control_device_v1_set_primary_selection(dev, NULL);
	cycle(&f, &a, &b);
	assert(!control.primary && !standard.offer && !control.clipboard);
	ext_data_control_source_v1_destroy(primary);

	struct wl_surface *drag_icon = wl_compositor_create_surface(a.peer.compositor);
	struct wl_data_source *drag = make_source(&a);
	wl_data_source_set_actions(drag, 7);
	wl_data_device_start_drag(a.device, drag, a.surface, drag_icon, serial);
	cycle(&f, &a, &b);
	assert(a.enters == 1 && f.icons == 1);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[1], 256, 512);
	tp_wire_seat_motion(f.seat, 2, 512, 768);
	cycle(&f, &a, &b);
	assert(a.leaves == 1 && b.enters == 1 && b.motions == 1 && b.drag);
	wl_data_offer_set_actions(b.drag, 7, 4);
	cycle(&f, &a, &b);
	assert(b.action == 4);
	tp_wire_seat_button(f.seat, 3, BTN_LEFT, false);
	cycle(&f, &a, &b);
	assert(b.drops == 1 && b.leaves == 1 && a.performed == 1 && f.icons == 2);
	transfer(&f, &a, &b, b.drag, true);
	wl_data_offer_set_actions(b.drag, 3, 2);
	wl_data_offer_finish(b.drag);
	cycle(&f, &a, &b);
	assert(a.finished == 1);
	wl_data_source_destroy(drag);
	wl_surface_destroy(drag_icon);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	serial = tp_wire_seat_button(f.seat, 4, BTN_LEFT, true);
	wl_data_device_start_drag(a.device, NULL, a.surface, NULL, serial);
	cycle(&f, &a, &b);
	assert(a.enters == 2 && !a.drag);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[1], 0, 0);
	cycle(&f, &a, &b);
	assert(a.leaves == 2 && b.enters == 1);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	tp_wire_seat_button(f.seat, 5, BTN_LEFT, false);
	cycle(&f, &a, &b);
	assert(a.drops == 1);

	serial = tp_wire_seat_button(f.seat, 6, BTN_LEFT, true);
	struct wl_data_source *interrupted = make_source(&a);
	wl_data_device_start_drag(a.device, interrupted, a.surface, NULL, serial);
	cycle(&f, &a, &b);
	assert(a.enters == 4);
	tp_wire_shell_locked(f.display, true);
	cycle(&f, &a, &b);
	assert(a.cancelled == 3 && a.leaves == 4);
	tp_wire_shell_locked(f.display, false);
	tp_wire_seat_button(f.seat, 7, BTN_LEFT, false);
	wl_data_source_destroy(interrupted);

	struct client legacy = {.core_version = 2};
	connect_client(&f, &legacy);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	serial = tp_wire_seat_button(f.seat, 8, BTN_LEFT, true);
	struct wl_data_source *legacy_drag = make_source(&a);
	wl_data_source_set_actions(legacy_drag, 3);
	wl_data_device_start_drag(a.device, legacy_drag, a.surface, NULL, serial);
	cycle(&f, &a, &legacy);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[3], 0, 0);
	cycle(&f, &a, &legacy);
	assert(legacy.enters == 1 && legacy.drag);
	tp_wire_seat_button(f.seat, 9, BTN_LEFT, false);
	cycle(&f, &a, &legacy);
	assert(legacy.drops == 1 && a.performed == 2 && a.finished == 1);
	transfer(&f, &a, &legacy, legacy.drag, true);
	destroy_offer(&legacy, legacy.drag);
	cycle(&f, &a, &legacy);
	assert(a.finished == 2);
	wl_data_source_destroy(legacy_drag);
	destroy_client(&legacy);

	/* Clicking inside a client's popup and closing that popup (pointer focus
	 * leaving to NULL while keyboard focus stays on the same client) must
	 * keep the click's serial valid for set_selection; moving focus to
	 * another client and back must invalidate it and cancel the rejected
	 * source. */
	struct wl_surface *popup = wl_compositor_create_surface(a.peer.compositor);
	cycle(&f, &a, &b);
	struct tp_wire_surface *popup_surface = f.surfaces[f.count - 1];
	tp_wire_seat_keyboard_focus(f.seat, f.surfaces[0]);
	tp_wire_seat_pointer_focus(f.seat, popup_surface, 0, 0);
	uint32_t popup_serial = tp_wire_seat_button(f.seat, 10, BTN_LEFT, true);
	tp_wire_seat_button(f.seat, 10, BTN_LEFT, false);
	wl_surface_destroy(popup);
	cycle(&f, &a, &b);
	struct wl_data_source *popup_clip = make_source(&a);
	wl_data_device_set_selection(a.device, popup_clip, popup_serial);
	cycle(&f, &a, &b);
	assert(a.selection && control.clipboard && a.cancelled == 3);

	tp_wire_seat_keyboard_focus(f.seat, f.surfaces[1]);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[1], 0, 0);
	tp_wire_seat_keyboard_focus(f.seat, f.surfaces[0]);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	struct wl_data_source *stale_clip = make_source(&a);
	wl_data_device_set_selection(a.device, stale_clip, popup_serial);
	cycle(&f, &a, &b);
	assert(a.cancelled == 4);
	wl_data_source_destroy(stale_clip);
	wl_data_source_destroy(popup_clip);

	wl_data_source_destroy(clip);
	for (unsigned i = 0; i < control.count; ++i)
		ext_data_control_offer_v1_destroy(control.offers[i]);
	ext_data_control_device_v1_destroy(dev);
	zwlr_data_control_device_v1_destroy(wlr);
	zwp_primary_selection_device_v1_destroy(primary_device);
	wl_data_device_manager_release(a.manager);
	a.manager = NULL;
	cycle(&f, &a, &b);

	/* A destination may inspect data during the grab, but cannot finish
	 * until it actually receives a drop. */
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[1], 0, 0);
	serial = tp_wire_seat_button(f.seat, 10, BTN_LEFT, true);
	struct wl_data_source *early = make_source(&b);
	wl_data_source_set_actions(early, 1);
	wl_data_device_start_drag(b.device, early, b.surface, NULL, serial);
	cycle(&f, &a, &b);
	assert(b.drag && b.enters == 2);
	wl_data_offer_set_actions(b.drag, 1, 1);
	wl_data_offer_finish(b.drag);
	expect_error(&f, &b, &wl_data_offer_interface, WL_DATA_OFFER_ERROR_INVALID_FINISH);
	wl_data_source_destroy(early);
	destroy_client(&b);

	/* The origin cannot simultaneously serve as the non-interactive icon. */
	tp_wire_seat_button(f.seat, 11, BTN_LEFT, false);
	tp_wire_seat_pointer_focus(f.seat, f.surfaces[0], 0, 0);
	serial = tp_wire_seat_button(f.seat, 12, BTN_LEFT, true);
	wl_data_device_start_drag(a.device, NULL, a.surface, a.surface, serial);
	expect_error(&f, &a, &wl_data_device_interface, WL_DATA_DEVICE_ERROR_ROLE);
	destroy_client(&a);
	tp_wire_display_destroy(f.display);
	tam_loop_free(f.loop);
	puts("native clipboard and drag-and-drop passed");
	return 0;
}
