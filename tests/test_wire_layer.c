/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../src/wire/layer_internal.h"
#include "tam-pane/wire/seat.h"
#include "wire_layer_client.h"
#include <linux/input-event-codes.h>
#include <limits.h>
#include <stdio.h>
#include <sys/socket.h>

enum { TOP = 2, OVERLAY = 3, HORIZONTAL = 12, TOP_EDGE = 1 };

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_output *left, *right;
	struct tp_wire_seat *seat;
	struct tp_wire_layer *bar, *overlay;
	struct tp_wire_surface *requested;
	struct tp_wire_window *grab;
	struct tp_wire_shell_box usable;
	struct wl_surface *keyboard_focus;
	unsigned keys;
};

static const struct tp_wire_output_state mode = {
	.name = "left", .description = "left", .make = "test", .model = "test",
	.width = 128, .height = 96, .logical_width = 128, .logical_height = 96, .scale = 1,
};

static int cycle(struct fixture *f, struct layer_client *c) {
	(void)wl_display_flush(c->shell.peer.display);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	return read_peer(c->shell.peer.display);
}

static void roundtrip(struct fixture *f, struct layer_client *c) {
	bool synced = false;
	wl_callback_add_listener(wl_display_sync(c->shell.peer.display), &sync_listener, &synced);
	for (unsigned i = 0; !synced && i < 24; ++i)
		assert(cycle(f, c) >= 0);
	assert(synced && cycle(f, c) >= 0);
}

static void changed(struct tp_wire_layer *l, void *data) {
	struct fixture *f = data;
	if (!strcmp(tp_wire_layer_current(l)->name, "bar"))
		f->bar = l;
	else
		f->overlay = l;
}

static void usable(struct tp_wire_output *o, const struct tp_wire_shell_box *box, void *data) {
	struct fixture *f = data;
	if (o == f->left)
		f->usable = *box;
}

static void focus_changed(void *data) {
	struct fixture *f = data;
	struct tp_wire_surface *target = f->grab ? tp_wire_window_surface(f->grab) : f->requested;
	tp_wire_seat_keyboard_focus(f->seat, tp_wire_layer_keyboard_focus(f->display, target));
}

static void popup_changed(struct tp_wire_window *w, void *data) {
	struct fixture *f = data;
	if (f->grab == w)
		focus_changed(f);
}

static void grab_changed(struct tp_wire_window *w, void *data) {
	struct fixture *f = data;
	f->grab = w;
	focus_changed(f);
}

static void map_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int fd, uint32_t size) {
	close(fd);
}
static void key_enter(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *s, struct wl_array *keys) {
	((struct fixture *)data)->keyboard_focus = s;
}
static void key_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
	assert(((struct fixture *)data)->keyboard_focus == s);
	((struct fixture *)data)->keyboard_focus = NULL;
}
static void key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t time,
	uint32_t code, uint32_t state) {
	assert(((struct fixture *)data)->keyboard_focus && code == KEY_A);
	++((struct fixture *)data)->keys;
}
static void modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t d,
	uint32_t l, uint32_t locked, uint32_t group) {}
static void repeat_info(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener keyboard_events = {
	map_keymap, key_enter, key_leave, key, modifiers, repeat_info,
};

static void setup(struct fixture *f, struct layer_client *c, uint32_t version) {
	f->loop = tam_loop_new();
	f->display = tp_wire_display_create(f->loop);
	assert(f->display && tp_wire_surface_enable(f->display, NULL));
	f->seat = tp_wire_seat_enable(f->display, &(struct tp_wire_seat_options){.name = "seat0"});
	assert(f->seat);
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us"}, NULL) == 0);
	assert(tp_wire_seat_keymap(f->seat, &map, 25, 600));
	assert(tp_wire_seat_capabilities(f->seat, TP_WIRE_POINTER | TP_WIRE_KEYBOARD));
	assert(tp_wire_shell_enable(f->display, &(struct tp_wire_shell_options){
		.data = f, .grab_changed = grab_changed, .changed = popup_changed}));
	assert(tp_wire_layer_enable(f->display, &(struct tp_wire_layer_options){
		.data = f, .changed = changed, .usable = usable, .focus_changed = focus_changed}));
	f->left = tp_wire_output_create(f->display, &mode);
	struct tp_wire_output_state right = mode;
	right.name = right.description = "right";
	right.x = 128;
	right.logical_width = 200;
	f->right = tp_wire_output_create(f->display, &right);
	assert(f->left && f->right);
	tp_wire_layer_selected_output(f->display, f->left);
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], 0));
	layer_client_connect(c, fd[1], version);
	roundtrip(f, c);
	assert(c->manager && c->output_count == 2);
}

static void finish(struct fixture *f, struct layer_client *c) {
	layer_client_disconnect(c);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	tp_wire_display_destroy(f->display);
	tam_loop_free(f->loop);
}

static void panel_setup(struct panel *p, int zone, unsigned keyboard) {
	zwlr_layer_surface_v1_set_size(p->role, 0, 32);
	zwlr_layer_surface_v1_set_anchor(p->role, HORIZONTAL | TOP_EDGE);
	zwlr_layer_surface_v1_set_exclusive_zone(p->role, zone);
	zwlr_layer_surface_v1_set_keyboard_interactivity(p->role, keyboard);
	wl_surface_commit(p->surface);
}

struct popup {
	struct shell_window window;
	struct xdg_popup *role;
	unsigned done;
	int32_t y;
	uint32_t reposition;
};

static void popup_place(void *data, struct xdg_popup *p, int32_t x, int32_t y,
	int32_t w, int32_t h) {
	((struct popup *)data)->y = y;
	assert(w == 16 && h == 16);
}
static void popup_done(void *data, struct xdg_popup *p) { ++((struct popup *)data)->done; }
static void popup_repositioned(void *data, struct xdg_popup *p, uint32_t token) {
	((struct popup *)data)->reposition = token;
}
static const struct xdg_popup_listener popup_events = {
	popup_place, popup_done, popup_repositioned,
};

static struct xdg_positioner *positioner(struct layer_client *c) {
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(c->shell.wm);
	xdg_positioner_set_size(pos, 16, 16);
	xdg_positioner_set_anchor_rect(pos, 0, 0, 16, 16);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	return pos;
}

static void make_popup(struct fixture *f, struct layer_client *c, struct panel *panel,
	struct popup *p, struct popup *parent, struct wl_buffer *buffer, uint32_t serial,
	bool grab_first) {
	struct xdg_positioner *pos = positioner(c);
	shell_window_make(&c->shell, &p->window);
	p->role = xdg_surface_get_popup(p->window.xdg, parent ? parent->window.xdg : NULL, pos);
	xdg_popup_add_listener(p->role, &popup_events, p);
	if (grab_first)
		xdg_popup_grab(p->role, c->shell.peer.seat, serial);
	if (!parent)
		zwlr_layer_surface_v1_get_popup(panel->role, p->role);
	if (!grab_first)
		xdg_popup_grab(p->role, c->shell.peer.seat, serial);
	xdg_positioner_destroy(pos);
	wl_surface_commit(p->window.surface);
	roundtrip(f, c);
	assert(p->window.count == 1 && !p->done && p->y == 16);
	xdg_surface_ack_configure(p->window.xdg, p->window.serial);
	wl_surface_attach(p->window.surface, buffer, 0, 0);
	wl_surface_commit(p->window.surface);
	roundtrip(f, c);
	assert(f->grab && f->keyboard_focus == p->window.surface);
}

static void popup_destroy(struct popup *p) {
	xdg_popup_destroy(p->role);
	xdg_surface_destroy(p->window.xdg);
	wl_surface_destroy(p->window.surface);
}

static void lifecycle(void) {
	struct fixture f = {0};
	struct layer_client c = {0};
	setup(&f, &c, 4);
	struct wl_keyboard *k = wl_seat_get_keyboard(c.shell.peer.seat);
	wl_keyboard_add_listener(k, &keyboard_events, &f);
	struct pointer_trace pointer_events = {0};
	struct wl_pointer *pointer = wl_seat_get_pointer(c.shell.peer.seat);
	wl_pointer_add_listener(pointer, &pointer_listener, &pointer_events);
	struct wl_buffer *buffer = shell_buffer(&c.shell);
	struct panel bar = {0}, overlay = {0};
	panel_make(&c, &bar, NULL, TOP, "bar");
	panel_setup(&bar, 32, 1);
	roundtrip(&f, &c);
	assert(bar.width == 128 && bar.height == 32 && f.usable.height == 96);
	panel_attach(&bar, buffer);
	roundtrip(&f, &c);
	assert(f.usable.y == 32 && f.usable.height == 64 && f.keyboard_focus == bar.surface);
	tp_wire_seat_key(f.seat, 1, KEY_A, true);
	tp_wire_seat_key(f.seat, 2, KEY_A, false);
	roundtrip(&f, &c);
	assert(f.keys == 2);

	/* The second output wins with an exclusive overlay even when the first is selected. */
	panel_make(&c, &overlay, c.outputs[0], OVERLAY, "overlay");
	panel_setup(&overlay, -1, 1);
	roundtrip(&f, &c);
	assert(overlay.width == 200);
	panel_attach(&overlay, buffer);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == overlay.surface);
	/* Test the independent focus gate after a valid registry bind. */
	struct tp_wire_client *owner = tp_wire_layer_surface(f.overlay)->client;
	uid_t uid = owner->uid;
	owner->uid ^= 1;
	focus_changed(&f);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == bar.surface);
	owner->uid = uid;
	focus_changed(&f);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == overlay.surface);
	tp_wire_output_remove(f.right);
	roundtrip(&f, &c);
	assert(overlay.closed == 1 && f.keyboard_focus == bar.surface);
	tp_wire_layer_output_enabled(f.left, false);
	roundtrip(&f, &c);
	assert(!f.keyboard_focus && f.usable.height == 0);
	tp_wire_layer_output_enabled(f.left, true);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == bar.surface && f.usable.height == 64);

	struct tp_wire_output_state resized = mode;
	resized.logical_width = 160;
	assert(tp_wire_output_update(f.left, &resized));
	roundtrip(&f, &c);
	assert(bar.count == 2 && bar.width == 160 && f.usable.width == 160);
	assert(tp_wire_output_update(f.left, &mode));
	roundtrip(&f, &c);
	assert(bar.count == 3 && bar.width == 128);

	struct tp_wire_surface *native_bar = tp_wire_layer_surface(f.bar);
	tp_wire_shell_locked(f.display, true);
	roundtrip(&f, &c);
	assert(!f.keyboard_focus);
	tp_wire_shell_locked(f.display, false);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == bar.surface);
	zwlr_layer_surface_v1_set_keyboard_interactivity(bar.role, 2);
	assert(tp_wire_layer_keyboard_focus(f.display, NULL) == native_bar);
	wl_surface_commit(bar.surface);
	roundtrip(&f, &c);
	assert(!f.keyboard_focus);
	f.requested = native_bar;
	focus_changed(&f);
	roundtrip(&f, &c);
	assert(f.keyboard_focus == bar.surface);

	zwlr_layer_surface_v1_set_keyboard_interactivity(bar.role, 0);
	wl_surface_commit(bar.surface);
	roundtrip(&f, &c);
	assert(!f.keyboard_focus);
	tp_wire_seat_pointer_focus(f.seat, native_bar, 0, 0);
	roundtrip(&f, &c);
	struct popup hover = {0};
	make_popup(&f, &c, &bar, &hover, NULL, buffer, pointer_events.serial, true);
	unsigned keys_before_hover = f.keys;
	tp_wire_seat_key(f.seat, 3, KEY_A, true);
	tp_wire_seat_key(f.seat, 4, KEY_A, false);
	roundtrip(&f, &c);
	assert(f.keys == keys_before_hover + 2 && f.keyboard_focus == hover.window.surface);
	tp_wire_popup_dismiss(f.grab);
	roundtrip(&f, &c);
	assert(!f.grab && !f.keyboard_focus && hover.done == 1);
	popup_destroy(&hover);

	/* The dock fits a hover panel before its first commit and again
	 * before it maps. Neither is a protocol error (B47). */
	struct popup early = {0};
	struct xdg_positioner *epos = positioner(&c);
	shell_window_make(&c.shell, &early.window);
	early.role = xdg_surface_get_popup(early.window.xdg, NULL, epos);
	xdg_popup_add_listener(early.role, &popup_events, &early);
	xdg_popup_grab(early.role, c.shell.peer.seat, pointer_events.serial);
	zwlr_layer_surface_v1_get_popup(bar.role, early.role);
	xdg_popup_reposition(early.role, epos, 7);
	wl_surface_commit(early.window.surface);
	roundtrip(&f, &c);
	assert(early.window.count == 1 && !early.done && early.reposition == 7);
	xdg_popup_reposition(early.role, epos, 8);
	roundtrip(&f, &c);
	assert(early.window.count == 2 && early.reposition == 8);
	xdg_positioner_destroy(epos);
	xdg_surface_ack_configure(early.window.xdg, early.window.serial);
	wl_surface_attach(early.window.surface, buffer, 0, 0);
	wl_surface_commit(early.window.surface);
	roundtrip(&f, &c);
	assert(f.grab && f.keyboard_focus == early.window.surface);
	tp_wire_popup_dismiss(f.grab);
	roundtrip(&f, &c);
	assert(!f.grab && early.done == 1);
	popup_destroy(&early);

	uint32_t serial = tp_wire_seat_button(f.seat, 3, BTN_LEFT, true);
	tp_wire_seat_button(f.seat, 4, BTN_LEFT, false);
	struct popup menu = {0}, child = {0};
	make_popup(&f, &c, &bar, &menu, NULL, buffer, serial, true);
	tp_wire_seat_pointer_focus(f.seat, tp_wire_window_surface(f.grab), 0, 0);
	serial = tp_wire_seat_button(f.seat, 5, BTN_LEFT, true);
	make_popup(&f, &c, &bar, &child, &menu, buffer, serial, false);
	struct xdg_positioner *pos = positioner(&c);
	xdg_popup_reposition(child.role, pos, 42);
	xdg_positioner_destroy(pos);
	roundtrip(&f, &c);
	assert(child.reposition == 42 && child.window.count == 2);

	f.requested = NULL;
	wl_surface_attach(bar.surface, NULL, 0, 0);
	wl_surface_commit(bar.surface);
	roundtrip(&f, &c);
	assert(!f.grab && !f.keyboard_focus && menu.done == 1 && child.done == 1);
	assert(f.usable.y == 0 && f.usable.height == 96);
	popup_destroy(&child);
	popup_destroy(&menu);

	/* Two commits in one receive batch produce one configure. */
	panel_setup(&bar, INT32_MAX, 0);
	zwlr_layer_surface_v1_set_margin(bar.role, INT32_MAX, 10, 0, 10);
	wl_surface_commit(bar.surface);
	roundtrip(&f, &c);
	assert(bar.count == 4 && bar.width == 108);
	panel_attach(&bar, buffer);
	roundtrip(&f, &c);
	assert(f.usable.height == 0 && f.usable.y == 96 && bar.count == 4);
	wl_surface_commit(bar.surface);
	roundtrip(&f, &c);
	assert(bar.count == 4);
	wl_proxy_destroy((struct wl_proxy *)buffer);
	wl_keyboard_release(k);
	wl_pointer_release(pointer);
	panel_destroy_local(&overlay);
	panel_destroy_local(&bar);
	finish(&f, &c);
}

static void configure_backpressure(void) {
	struct fixture f = {0};
	struct layer_client c = {0};
	struct panel bar = {0};
	setup(&f, &c, 4);
	panel_make(&c, &bar, NULL, TOP, "bar");
	panel_setup(&bar, 0, 0);
	roundtrip(&f, &c);
	for (unsigned i = 0; i < 64; ++i) {
		zwlr_layer_surface_v1_set_size(bar.role, 32 + i, 32);
		wl_surface_commit(bar.surface);
		roundtrip(&f, &c);
	}
	assert(bar.count == 64 && bar.width == 94);
	zwlr_layer_surface_v1_ack_configure(bar.role, bar.serial);
	roundtrip(&f, &c);
	assert(bar.count == 65 && bar.width == 95);
	panel_destroy_local(&bar);
	finish(&f, &c);
}

enum invalid_case { NO_ANCHORS, BAD_SERIAL, EARLY_BUFFER, UNACKED, OLD_KEYBOARD, ROLE_CONFLICT };

static void invalid(enum invalid_case fault, uint32_t expected) {
	struct fixture f = {0};
	struct layer_client c = {0};
	struct panel p = {0};
	setup(&f, &c, fault == OLD_KEYBOARD ? 3 : 4);
	panel_make(&c, &p, NULL, TOP, "bar");
	struct wl_buffer *buffer = NULL;
	struct xdg_surface *xdg = NULL;
	switch (fault) {
	case NO_ANCHORS: wl_surface_commit(p.surface); break;
	case BAD_SERIAL:
		panel_setup(&p, 0, 0);
		roundtrip(&f, &c);
		zwlr_layer_surface_v1_ack_configure(p.role, p.serial);
		zwlr_layer_surface_v1_ack_configure(p.role, p.serial);
		break;
	case UNACKED:
		panel_setup(&p, 0, 0);
		roundtrip(&f, &c);
		/* Fall through to attaching without acknowledging. */
		__attribute__((fallthrough));
	case EARLY_BUFFER:
		buffer = shell_buffer(&c.shell);
		wl_surface_attach(p.surface, buffer, 0, 0);
		wl_surface_commit(p.surface);
		break;
	case OLD_KEYBOARD: zwlr_layer_surface_v1_set_keyboard_interactivity(p.role, 2); break;
	case ROLE_CONFLICT: xdg = xdg_wm_base_get_xdg_surface(c.shell.wm, p.surface); break;
	}
	for (unsigned i = 0; !wl_display_get_error(c.shell.peer.display) && i < 24; ++i)
		cycle(&f, &c);
	const struct wl_interface *iface = NULL;
	assert(wl_display_get_protocol_error(c.shell.peer.display, &iface, NULL) == expected);
	assert(iface == (fault == ROLE_CONFLICT ? &xdg_wm_base_interface :
		&zwlr_layer_surface_v1_interface));
	if (buffer)
		wl_proxy_destroy((struct wl_proxy *)buffer);
	if (xdg)
		wl_proxy_destroy((struct wl_proxy *)xdg);
	panel_destroy_local(&p);
	finish(&f, &c);
}

int main(void) {
	lifecycle();
	configure_backpressure();
	invalid(NO_ANCHORS, 1);
	invalid(BAD_SERIAL, 0);
	invalid(EARLY_BUFFER, 0);
	invalid(UNACKED, 0);
	invalid(OLD_KEYBOARD, 3);
	invalid(ROLE_CONFLICT, 0);
	puts("native wire layer-shell passed");
}
