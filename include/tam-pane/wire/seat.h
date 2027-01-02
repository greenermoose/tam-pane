/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SEAT_H
#define TP_WIRE_SEAT_H

#include "tam-pane/wire/server.h"
#include <tam_keymap.h>

struct tp_wire_seat;
struct tp_wire_surface;

enum tp_wire_seat_capability {
	TP_WIRE_POINTER = 1,
	TP_WIRE_KEYBOARD = 2,
};

enum tp_wire_cursor_kind {
	TP_WIRE_CURSOR_DEFAULT,
	TP_WIRE_CURSOR_HIDDEN,
	TP_WIRE_CURSOR_SURFACE,
	TP_WIRE_CURSOR_SHAPE,
};

struct tp_wire_cursor_request {
	enum tp_wire_cursor_kind kind;
	struct tp_wire_surface *surface;
	int32_t hotspot_x, hotspot_y;
	uint32_t shape;
};

struct tp_wire_seat_options {
	const char *name;
	/* The request is borrowed for the call. The cursor surface remains
	 * valid until replaced or reset by the next notification.
	 * Call on the display thread. Callbacks may inspect surface state
	 * and send events. Dispatch and lifecycle changes must wait. */
	void (*cursor)(const struct tp_wire_cursor_request *, void *);
	void (*warp)(struct tp_wire_surface *, double x, double y, void *);
	void *data;
};

/* One display-owned seat. Enable before accepting clients. */
struct tp_wire_seat *tp_wire_seat_enable(struct tp_wire_display *,
	const struct tp_wire_seat_options *);
bool tp_wire_seat_capabilities(struct tp_wire_seat *, unsigned);
bool tp_wire_seat_keymap(struct tp_wire_seat *, const struct tam_keymap *,
	int32_t repeat_rate, int32_t repeat_delay);
void tp_wire_seat_keyboard_focus(struct tp_wire_seat *, struct tp_wire_surface *);
/* The surface that receives keys now, or NULL. */
bool tp_wire_surface_guide(struct tp_wire_surface *);
struct tp_wire_surface *tp_wire_seat_keyboard_focused(struct tp_wire_display *);
/* Changes each time keyboard focus moves. */
uint64_t tp_wire_seat_keyboard_generation(struct tp_wire_display *);
/* Suspend a private seat's grab while another seat owns host keyboard input. */
void tp_wire_seat_set_ime_routing(struct tp_wire_seat *, bool enabled);
/* Includes held keys whose release must be swallowed after suspension. */
bool tp_wire_seat_ime_owns_key(const struct tp_wire_seat *, uint32_t evdev);
uint32_t tp_wire_seat_key(struct tp_wire_seat *, uint32_t time, uint32_t evdev, bool pressed);
void tp_wire_seat_modifiers(struct tp_wire_seat *, uint32_t depressed,
	uint32_t latched, uint32_t locked, uint32_t group);

/* The host supplies effective focus after applying its grab policy.
 * During a data-device grab, supply the current hit-test surface and its
 * local coordinates so the seat can route drag enter, leave and motion.
 * Coordinates and axis distances are signed Wayland 24.8 fixed point. */
void tp_wire_seat_pointer_focus(struct tp_wire_seat *, struct tp_wire_surface *,
	int32_t x, int32_t y);
void tp_wire_seat_motion(struct tp_wire_seat *, uint32_t time, int32_t x, int32_t y);
bool tp_wire_seat_buttons_held(const struct tp_wire_seat *);
uint32_t tp_wire_seat_button(struct tp_wire_seat *, uint32_t time, uint32_t button,
	bool pressed);

struct tp_wire_scroll {
	uint32_t time, axis, source, relative_direction; /* wl_pointer enums */
	int32_t distance, value120;
	bool stop;
};
void tp_wire_seat_scroll(struct tp_wire_seat *, const struct tp_wire_scroll *);
void tp_wire_seat_pointer_frame(struct tp_wire_seat *);
/* Consume the focused surface's one-shot hover hint after commit.
 * The host checks the panel role and destination before moving the cursor. */
bool tp_wire_seat_resize_hover(struct tp_wire_seat *, struct tp_wire_surface *,
	double *x, double *y);

#endif
