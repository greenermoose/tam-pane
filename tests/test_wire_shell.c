/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "../src/wire/shell_internal.h"
#include "tam-pane/wire/seat.h"
#include "wire_shell_client.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include <stdio.h>
#include <sys/socket.h>

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *server;
	struct tp_wire_seat *seat;
	struct tp_wire_window *windows[5], *grab;
	unsigned initial, destroyed, activated, pongs, moves;
};

struct client {
	struct shell_client shell;
	struct zxdg_decoration_manager_v1 *decorations;
	struct xdg_activation_v1 *activation;
	uint32_t decoration_version;
};

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct client *c = data;
	shell_global(&c->shell, r, name, interface, version);
	if (!strcmp(interface, "zxdg_decoration_manager_v1")) {
		assert(version == 2);
		c->decorations = wl_registry_bind(r, name, &zxdg_decoration_manager_v1_interface,
			c->decoration_version);
	} else if (!strcmp(interface, "xdg_activation_v1")) {
		c->activation = wl_registry_bind(r, name, &xdg_activation_v1_interface, version);
	}
}

static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static int cycle(struct fixture *f, struct client *c) {
	struct wl_display *d = c->shell.peer.display;
	(void)wl_display_flush(d);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	return read_peer(d);
}

static void roundtrip(struct fixture *f, struct client *c) {
	bool seen = false;
	struct wl_display *d = c->shell.peer.display;
	wl_callback_add_listener(wl_display_sync(d), &sync_listener, &seen);
	for (unsigned i = 0; i < 24 && !seen; ++i)
		assert(cycle(f, c) >= 0);
	assert(seen);
	/* A deferred configure can follow the sync reply. */
	assert(cycle(f, c) >= 0);
}

static void initial(struct tp_wire_window *w, void *data) {
	struct fixture *f = data;
	assert(f->initial < 5);
	f->windows[f->initial++] = w;
	if (tp_wire_window_current(w)->role == TP_WIRE_TOPLEVEL) {
		struct tp_wire_toplevel_configure cfg = {.width = 32, .height = 32,
			.states = 1u << XDG_TOPLEVEL_STATE_CONSTRAINED_LEFT};
		assert(tp_wire_window_configure(w, &cfg));
	} else {
		tp_wire_popup_bounds(w, &(struct tp_wire_shell_box){0, 0, 32, 32});
	}
}

static void destroyed(struct tp_wire_window *w, void *data) { ++((struct fixture *)data)->destroyed; }
static void pong(struct tp_wire_window *w, void *data) { ++((struct fixture *)data)->pongs; }
static void grab(struct tp_wire_window *w, void *data) { ((struct fixture *)data)->grab = w; }
static void request(struct tp_wire_window *w, const struct tp_wire_window_request *r, void *data) {
	assert(r->action == TP_WIRE_WINDOW_MOVE);
	++((struct fixture *)data)->moves;
}
static void activation(struct tp_wire_window *w, const char *app_id, void *data) {
	struct fixture *f = data;
	assert(w == f->windows[3] && !strcmp(app_id, "example.app"));
	++f->activated;
}

static void setup(struct fixture *f) {
	f->loop = tam_loop_new();
	f->server = tp_wire_display_create(f->loop);
	assert(f->server && tp_wire_surface_enable(f->server, NULL));
	f->seat = tp_wire_seat_enable(f->server, &(struct tp_wire_seat_options){.name = "seat0"});
	assert(f->seat && tp_wire_seat_capabilities(f->seat, TP_WIRE_POINTER));
	assert(tp_wire_shell_enable(f->server, &(struct tp_wire_shell_options){.data = f,
		.initial = initial, .destroyed = destroyed, .pong = pong,
		.grab_changed = grab, .activate = activation, .request = request}));
}

static void connect_client(struct fixture *f, struct client *c, uint32_t version, uint32_t decoration) {
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_wire_display_adopt(f->server, pair[0], 0));
	c->decoration_version = decoration;
	c->shell.version = version;
	c->shell.peer.version = 9;
	c->shell.peer.display = wl_display_connect_to_fd(pair[1]);
	c->shell.peer.registry = wl_display_get_registry(c->shell.peer.display);
	wl_registry_add_listener(c->shell.peer.registry, &globals, c);
	roundtrip(f, c);
	assert(c->shell.wm && c->shell.shm && c->activation && c->decorations);
}

static void destroy_client(struct client *c) {
	wl_proxy_destroy((struct wl_proxy *)c->activation);
	wl_proxy_destroy((struct wl_proxy *)c->decorations);
	wl_proxy_destroy((struct wl_proxy *)c->shell.shm);
	if (c->shell.wm)
		wl_proxy_destroy((struct wl_proxy *)c->shell.wm);
	wl_proxy_destroy((struct wl_proxy *)c->shell.peer.seat);
	wl_proxy_destroy((struct wl_proxy *)c->shell.peer.compositor);
	wl_registry_destroy(c->shell.peer.registry);
	wl_display_disconnect(c->shell.peer.display);
}

static void attach(struct shell_window *w, struct wl_buffer *buffer) {
	xdg_surface_ack_configure(w->xdg, w->serial);
	wl_surface_attach(w->surface, buffer, 0, 0);
	wl_surface_commit(w->surface);
}

struct popup_trace {
	struct xdg_popup *popup;
	int32_t x, y, width, height;
	uint32_t reposition;
	unsigned count, done;
};

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y,
	int32_t width, int32_t height) {
	struct popup_trace *t = data;
	t->x = x; t->y = y; t->width = width; t->height = height;
	++t->count;
}
static void popup_done(void *data, struct xdg_popup *p) { ++((struct popup_trace *)data)->done; }
static void repositioned(void *data, struct xdg_popup *p, uint32_t token) {
	struct popup_trace *t = data;
	assert(t->count == 1);
	t->reposition = token;
}

static const struct xdg_popup_listener popups = {
	.configure = popup_configure, .popup_done = popup_done, .repositioned = repositioned,
};

static void popup_make(struct client *c, struct shell_window *w, struct xdg_surface *parent,
	struct popup_trace *trace, int32_t x, uint32_t serial) {
	shell_window_make(&c->shell, w);
	struct xdg_positioner *p = xdg_wm_base_create_positioner(c->shell.wm);
	xdg_positioner_set_size(p, 4, 4);
	xdg_positioner_set_anchor_rect(p, x, 0, 2, 2);
	xdg_positioner_set_anchor(p, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
	xdg_positioner_set_gravity(p, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(p, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X);
	trace->popup = xdg_surface_get_popup(w->xdg, parent, p);
	xdg_popup_add_listener(trace->popup, &popups, trace);
	xdg_positioner_destroy(p);
	xdg_popup_grab(trace->popup, c->shell.peer.seat, serial);
	wl_surface_commit(w->surface);
}

static void token_done(void *data, struct xdg_activation_token_v1 *token, const char *text) {
	assert(strlen(text) == 32);
	memcpy(data, text, 33);
}
static const struct xdg_activation_token_v1_listener tokens = {.done = token_done};

static void issue(struct fixture *f, struct client *c, struct wl_surface *s, uint32_t serial,
	char text[33]) {
	struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(c->activation);
	xdg_activation_token_v1_add_listener(token, &tokens, text);
	xdg_activation_token_v1_set_app_id(token, "example.app");
	xdg_activation_token_v1_set_surface(token, s);
	if (serial)
		xdg_activation_token_v1_set_serial(token, serial, c->shell.peer.seat);
	xdg_activation_token_v1_commit(token);
	roundtrip(f, c);
	assert(strlen(text) == 32);
	xdg_activation_token_v1_destroy(token);
}

static void decoration_mode(void *data, struct zxdg_toplevel_decoration_v1 *deco, uint32_t mode) {
	*(uint32_t *)data = mode;
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {.configure = decoration_mode};

static struct zxdg_toplevel_decoration_v1 *decorate(struct client *c, struct shell_window *w, uint32_t *mode) {
	struct zxdg_toplevel_decoration_v1 *d =
		zxdg_decoration_manager_v1_get_toplevel_decoration(c->decorations, w->toplevel);
	zxdg_toplevel_decoration_v1_add_listener(d, &decoration_listener, mode);
	return d;
}

static void success(void) {
	struct fixture f = {0};
	struct client c = {0}, other = {0};
	setup(&f);
	connect_client(&f, &c, 7, 2);
	struct wl_buffer *buffer = shell_buffer(&c.shell);
	struct shell_window top = {0}, popup = {0}, nested = {0}, target = {0};
	shell_toplevel_make(&c.shell, &top);
	uint32_t mode = 0;
	struct zxdg_toplevel_decoration_v1 *d = decorate(&c, &top, &mode);
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(top.count == 1 && top.capabilities == 1 && top.bounds == 1 &&
		top.states == (1u << XDG_TOPLEVEL_STATE_CONSTRAINED_LEFT) && mode == 2);
	struct tp_wire_window *window = f.windows[0];
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	assert(!state->serial && !state->mapped && !state->decoration);
	assert(tp_wire_window_ping(window));
	tp_wire_window_close(window);
	roundtrip(&f, &c);
	roundtrip(&f, &c);
	assert(f.pongs == 1 && top.closed == 1);
	attach(&top, buffer);
	roundtrip(&f, &c);
	assert(state->mapped && state->serial == top.serial && state->decoration == 2);

	zxdg_toplevel_decoration_v1_destroy(d);
	d = decorate(&c, &top, &mode);
	zxdg_toplevel_decoration_v1_set_mode(d, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
	struct tp_wire_toplevel_configure cfg = {.width = 28, .height = 27, .floating = true};
	assert(tp_wire_window_configure(window, &cfg));
	roundtrip(&f, &c);
	assert(mode == 1 && top.width == 28 && state->decoration == 2);
	xdg_surface_ack_configure(top.xdg, top.serial);
	cfg.width = 26;
	assert(tp_wire_window_configure(window, &cfg));
	roundtrip(&f, &c);
	assert(top.width == 26);
	xdg_surface_ack_configure(top.xdg, top.serial);
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(state->decoration == 1 && state->serial == top.serial);

	struct pointer_trace pointer_data = {0};
	struct wl_pointer *pointer = wl_seat_get_pointer(c.shell.peer.seat);
	wl_pointer_add_listener(pointer, &pointer_listener, &pointer_data);
	roundtrip(&f, &c);
	tp_wire_seat_pointer_focus(f.seat, tp_wire_window_surface(window), 0, 0);
	uint32_t click = tp_wire_seat_button(f.seat, 1, 0x110, true);
	assert(click);
	roundtrip(&f, &c);
	xdg_toplevel_move(top.toplevel, c.shell.peer.seat, click);
	roundtrip(&f, &c);
	assert(f.moves == 1);

	struct popup_trace denied = {0}, pop = {0}, child = {0};
	popup_make(&c, &popup, top.xdg, &denied, 2, 0);
	roundtrip(&f, &c);
	assert(denied.done == 1 && !popup.count);
	xdg_popup_destroy(denied.popup);
	xdg_surface_destroy(popup.xdg);
	wl_surface_destroy(popup.surface);
	popup = (struct shell_window){0};

	popup_make(&c, &popup, top.xdg, &pop, 28, click);
	roundtrip(&f, &c);
	assert(f.grab == f.windows[1] && pop.x == 24 && pop.y == 2 && popup.count == 1);
	attach(&popup, buffer);
	roundtrip(&f, &c);
	struct xdg_positioner *positioner = xdg_wm_base_create_positioner(c.shell.wm);
	xdg_positioner_set_size(positioner, 4, 4);
	xdg_positioner_set_anchor_rect(positioner, 2, 2, 2, 2);
	xdg_popup_reposition(pop.popup, positioner, 72);
	xdg_positioner_destroy(positioner);
	roundtrip(&f, &c);
	assert(pop.reposition == 72 && pop.count == 2 &&
		tp_wire_window_current(f.windows[1])->popup.x == 24);
	xdg_surface_ack_configure(popup.xdg, popup.serial);
	wl_surface_commit(popup.surface);
	roundtrip(&f, &c);
	assert(tp_wire_window_current(f.windows[1])->popup.x == 1);
	tp_wire_seat_pointer_focus(f.seat, tp_wire_window_surface(f.windows[1]), 0, 0);
	click = tp_wire_seat_button(f.seat, 2, 0x111, true);
	popup_make(&c, &nested, popup.xdg, &child, 0, click);
	roundtrip(&f, &c);
	assert(f.grab == f.windows[2] && nested.count == 1);
	attach(&nested, buffer);
	roundtrip(&f, &c);

	connect_client(&f, &other, 1, 1);
	struct wl_buffer *other_buffer = shell_buffer(&other.shell);
	shell_toplevel_make(&other.shell, &target);
	wl_surface_commit(target.surface);
	roundtrip(&f, &other);
	assert(target.count == 1 && !target.capabilities && !target.bounds && !target.states);
	attach(&target, other_buffer);
	roundtrip(&f, &other);

	char granted[33] = {0}, invalid[33] = {0}, expired[33] = {0}, locked[33] = {0};
	issue(&f, &c, popup.surface, click, granted);
	issue(&f, &c, popup.surface, 0, invalid);
	issue(&f, &c, popup.surface, click, expired);
	for (unsigned i = 0; i < TP_ACTIVATION_LIMIT; ++i)
		if (!strcmp(f.server->shell->grants[i].token, expired))
			f.server->shell->grants[i].until = 1;
	xdg_activation_v1_activate(other.activation, granted, target.surface);
	xdg_activation_v1_activate(other.activation, granted, target.surface);
	xdg_activation_v1_activate(other.activation, invalid, target.surface);
	xdg_activation_v1_activate(other.activation, expired, target.surface);
	roundtrip(&f, &other);
	assert(f.activated == 1);
	issue(&f, &c, popup.surface, click, locked);
	tp_wire_shell_locked(f.server, true);
	roundtrip(&f, &c);
	assert(!f.grab && pop.done == 1 && child.done == 1);
	tp_wire_shell_locked(f.server, false);
	xdg_activation_v1_activate(other.activation, locked, target.surface);
	roundtrip(&f, &other);
	assert(f.activated == 1);

	xdg_popup_destroy(child.popup);
	xdg_surface_destroy(nested.xdg);
	wl_surface_destroy(nested.surface);
	xdg_popup_destroy(pop.popup);
	xdg_surface_destroy(popup.xdg);
	wl_surface_destroy(popup.surface);
	wl_pointer_release(pointer);
	zxdg_toplevel_decoration_v1_destroy(d);
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(!state->decoration);
	wl_surface_attach(top.surface, NULL, 0, 0);
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(!state->mapped && !state->serial);
	unsigned before = top.count;
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(top.count == before + 1);
	attach(&top, buffer);
	roundtrip(&f, &c);
	assert(state->mapped);
	for (unsigned i = 0; i < TP_CONFIGURE_LIMIT + 1; ++i) {
		cfg.width = 100 + i;
		assert(tp_wire_window_configure(window, &cfg));
		roundtrip(&f, &c);
	}
	assert(top.width == 100 + TP_CONFIGURE_LIMIT - 1);
	xdg_surface_ack_configure(top.xdg, top.serial);
	wl_surface_commit(top.surface);
	roundtrip(&f, &c);
	assert(top.width == 100 + TP_CONFIGURE_LIMIT);

	wl_buffer_destroy(buffer);
	shell_toplevel_destroy(&top);
	roundtrip(&f, &c);
	destroy_client(&c);
	wl_buffer_destroy(other_buffer);
	/* Drop the client connection with a live role and a queued configure. */
	cfg.width++;
	assert(tp_wire_window_configure(f.windows[3], &cfg));
	wl_proxy_destroy((struct wl_proxy *)target.toplevel);
	wl_proxy_destroy((struct wl_proxy *)target.xdg);
	wl_proxy_destroy((struct wl_proxy *)target.surface);
	destroy_client(&other);
	tp_wire_display_destroy(f.server);
	tam_loop_free(f.loop);
	assert(f.destroyed == 4);
}

enum bad_case {EARLY_ATTACH, NO_ACK, OLD_ACK, BASE_FIRST, LATE_V1, ORPHAN_DECORATION};

static void rejection(enum bad_case which, const struct wl_interface *expected, uint32_t error) {
	struct fixture f = {0};
	struct client c = {0};
	setup(&f);
	connect_client(&f, &c, 7, 1);
	struct shell_window w = {0};
	shell_toplevel_make(&c.shell, &w);
	struct wl_buffer *buffer = shell_buffer(&c.shell);
	struct zxdg_toplevel_decoration_v1 *decoration = NULL;
	uint32_t mode = 0;
	if (which != EARLY_ATTACH && which != BASE_FIRST) {
		wl_surface_commit(w.surface);
		roundtrip(&f, &c);
		assert(w.serial);
	}
	switch (which) {
	case EARLY_ATTACH:
	case NO_ACK:
		wl_surface_attach(w.surface, buffer, 0, 0);
		wl_surface_commit(w.surface);
		break;
	case OLD_ACK:
		xdg_surface_ack_configure(w.xdg, w.serial);
		xdg_surface_ack_configure(w.xdg, w.serial);
		break;
	case BASE_FIRST:
		xdg_wm_base_destroy(c.shell.wm);
		c.shell.wm = NULL;
		break;
	case LATE_V1:
		attach(&w, buffer);
		roundtrip(&f, &c);
		decoration = decorate(&c, &w, &mode);
		break;
	case ORPHAN_DECORATION:
		decoration = decorate(&c, &w, &mode);
		xdg_toplevel_destroy(w.toplevel);
		w.toplevel = NULL;
		break;
	}
	int result = 0;
	for (unsigned i = 0; i < 24 && result >= 0; ++i)
		result = cycle(&f, &c);
	assert(result < 0);
	const struct wl_interface *actual;
	uint32_t id;
	assert(wl_display_get_protocol_error(c.shell.peer.display, &actual, &id) == error);
	assert((id && actual == expected) || (which == BASE_FIRST && !actual));
	wl_proxy_destroy((struct wl_proxy *)buffer);
	if (decoration)
		wl_proxy_destroy((struct wl_proxy *)decoration);
	if (w.toplevel)
		wl_proxy_destroy((struct wl_proxy *)w.toplevel);
	wl_proxy_destroy((struct wl_proxy *)w.xdg);
	wl_proxy_destroy((struct wl_proxy *)w.surface);
	destroy_client(&c);
	tp_wire_display_destroy(f.server);
	tam_loop_free(f.loop);
}

static void tooltip_placement(void) {
	struct tp_wire_window parent = {.state.geometry = {0, 0, 869, 594}};
	struct tp_wire_window popup = {.state.parent = &parent,
		.rules = {.width = 214, .height = 47, .anchor = XDG_POSITIONER_ANCHOR_BOTTOM,
			.gravity = XDG_POSITIONER_GRAVITY_BOTTOM, .adjustment = 9,
			.anchor_rect = {-4, 85, 175, 44}},
		.has_bounds = true, .bounds = {0, 0, 869, 594}};
	struct tp_wire_shell_box box;
	/* B53: GTK's file chooser sidebar tooltip slides onto the output. */
	assert(tp_wire_positioner_place(&popup, &box));
	assert(box.x == 0 && box.y == 129);
	assert(popup.rules.anchor_rect.x == -4);

	popup.configured = popup.reposition_pending = true;
	popup.has_bounds = false;
	popup.rules.anchor = XDG_POSITIONER_ANCHOR_NONE;
	popup.rules.gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
	popup.rules.width = popup.rules.height = 4;
	assert(tp_wire_positioner_place(&popup, &box) && box.x == 85);
	popup.rules.anchor_rect = (struct tp_wire_shell_box){860, -4, 20, 12};
	assert(tp_wire_positioner_place(&popup, &box) && box.x == 864 && box.y == 4);
	popup.rules.anchor_rect = (struct tp_wire_shell_box){0, 590, 10, INT32_MAX};
	assert(tp_wire_positioner_place(&popup, &box) && box.y == 592);
	popup.rules.anchor_rect = (struct tp_wire_shell_box){-10, 0, 10, 10};
	assert(!tp_wire_positioner_place(&popup, &box));
	popup.rules.anchor_rect = (struct tp_wire_shell_box){869, 0, INT32_MAX, 10};
	assert(!tp_wire_positioner_place(&popup, &box));
}

int main(void) {
	tooltip_placement();
	success();
	rejection(EARLY_ATTACH, &xdg_surface_interface, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER);
	rejection(NO_ACK, &xdg_surface_interface, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER);
	rejection(OLD_ACK, &xdg_surface_interface, XDG_SURFACE_ERROR_INVALID_SERIAL);
	rejection(BASE_FIRST, &xdg_wm_base_interface, XDG_WM_BASE_ERROR_DEFUNCT_SURFACES);
	rejection(LATE_V1, &zxdg_decoration_manager_v1_interface, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_UNCONFIGURED_BUFFER);
	rejection(ORPHAN_DECORATION, &zxdg_toplevel_decoration_v1_interface, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ORPHANED);
	puts("native shell interop passed");
}
