/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TEST_WIRE_SEAT_CLIENT_H
#define TEST_WIRE_SEAT_CLIENT_H
#include <assert.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <wayland-client.h>

struct pointer_trace {
	uint64_t hash;
	unsigned events, frames, enters, leaves, motions, buttons, axes;
	unsigned sources, discrete, value120, directions, stops;
	uint32_t serial;
	struct wl_surface *focus;
};

static void trace(struct pointer_trace *t, uint32_t value) {
	t->hash = (t->hash ^ value) * UINT64_C(1099511628211);
	t->events++;
}

static void pointer_entered(void *data, struct wl_pointer *p, uint32_t serial,
	struct wl_surface *s, wl_fixed_t x, wl_fixed_t y) {
	struct pointer_trace *t = data;
	assert(!t->focus && serial);
	t->focus = s;
	t->serial = serial;
	t->enters++;
	trace(t, 0);
}

static void pointer_left(void *data, struct wl_pointer *p, uint32_t serial,
	struct wl_surface *s) {
	struct pointer_trace *t = data;
	assert(t->focus == s);
	t->focus = NULL;
	t->leaves++;
	trace(t, 1);
}

static void pointer_motion(void *data, struct wl_pointer *p, uint32_t time,
	wl_fixed_t x, wl_fixed_t y) {
	struct pointer_trace *t = data;
	assert(t->focus);
	t->motions++;
	trace(t, 2); trace(t, time); trace(t, x); trace(t, y);
}

static void pointer_button(void *data, struct wl_pointer *p, uint32_t serial,
	uint32_t time, uint32_t button, uint32_t state) {
	struct pointer_trace *t = data;
	assert(t->focus && serial);
	t->buttons++;
	trace(t, 3); trace(t, time); trace(t, button); trace(t, state);
}

static void pointer_axis(void *data, struct wl_pointer *p, uint32_t time,
	uint32_t axis, wl_fixed_t value) {
	struct pointer_trace *t = data;
	assert(t->focus);
	t->axes++;
	trace(t, 4); trace(t, time); trace(t, axis); trace(t, value);
}

static void pointer_frame(void *data, struct wl_pointer *p) {
	struct pointer_trace *t = data;
	t->frames++;
	trace(t, 5);
}

static void pointer_source(void *data, struct wl_pointer *p, uint32_t source) {
	struct pointer_trace *t = data;
	t->sources++;
	trace(t, 6); trace(t, source);
}

static void pointer_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) {
	struct pointer_trace *t = data;
	t->stops++;
	trace(t, 7); trace(t, time); trace(t, axis);
}

static void pointer_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t value) {
	struct pointer_trace *t = data;
	t->discrete++;
	trace(t, 8); trace(t, axis); trace(t, value);
}

static void pointer_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t value) {
	struct pointer_trace *t = data;
	assert(value);
	t->value120++;
	trace(t, 9); trace(t, axis); trace(t, value);
}

static void pointer_direction(void *data, struct wl_pointer *p, uint32_t axis, uint32_t value) {
	struct pointer_trace *t = data;
	t->directions++;
	trace(t, 10); trace(t, axis); trace(t, value);
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_entered, .leave = pointer_left, .motion = pointer_motion,
	.button = pointer_button, .axis = pointer_axis, .frame = pointer_frame,
	.axis_source = pointer_source, .axis_stop = pointer_stop,
	.axis_discrete = pointer_discrete, .axis_value120 = pointer_value120,
	.axis_relative_direction = pointer_direction,
};

struct wire_peer {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_seat *seat;
	uint32_t version, capabilities, name_events;
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
	struct wire_peer *p = data;
	if (p->version >= 2)
		assert(p->name_events == 1);
	p->capabilities = caps;
}
static void seat_name(void *data, struct wl_seat *seat, const char *name) {
	struct wire_peer *p = data;
	assert(!strcmp(name, "seat0"));
	p->name_events++;
}
static const struct wl_seat_listener seat_listener = {seat_caps, seat_name};

static void seat_global(struct wire_peer *p, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	if (!strcmp(interface, "wl_compositor")) {
		assert(version >= 6);
		p->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 6);
	} else if (!strcmp(interface, "wl_seat") && !p->seat) {
		assert(version >= p->version);
		p->seat = wl_registry_bind(r, name, &wl_seat_interface, p->version);
		wl_seat_add_listener(p->seat, &seat_listener, p);
	}
}

static inline int read_peer(struct wl_display *display) {
	struct pollfd fd = {wl_display_get_fd(display), POLLIN, 0};
	assert(poll(&fd, 1, 0) >= 0);
	return fd.revents ? wl_display_dispatch(display) : 0;
}

static void synced(void *data, struct wl_callback *cb, uint32_t serial) {
	*(bool *)data = true;
	wl_callback_destroy(cb);
}
static const struct wl_callback_listener sync_listener = {synced};
#endif
