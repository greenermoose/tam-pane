/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#define _GNU_SOURCE
#include "ime_internal.h"
#include "capture_internal.h"
#include "lock_idle_internal.h"
#include "shell_internal.h"
#include "data_internal.h"
#include <tam_wire_protocol.h>
#include <tam_wire_cursor_shape_protocol.h>
#include <tam_wire_panel_hover_protocol.h>
#include <tam_wire_pointer_warp_protocol.h>
#include "tam-pane/wire/seat.h"
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct tp_wire_seat_resource {
	struct tp_wire_seat_resource *next, **prev;
	struct tp_wire_client *client;
	uint32_t id, version;
	bool has_frame, has_source;
};

struct axis_accumulator {
	int32_t value120;
	int64_t distance;
};

struct selection_stamp {
	struct tp_wire_client *client;
	uint64_t focus_generation, msec;
	uint32_t serial;
	bool pointer;
};

struct tp_wire_seat {
	struct tp_wire_display *display;
	struct tp_wire_seat_options options;
	struct tp_wire_surface *keyboard_focus, *pointer_focus;
	struct tp_wire_cursor_request cursor;
	unsigned capabilities, ever;
	uint32_t pointer_serial, grab_serial, grab_button;
	struct tp_wire_surface *drag_hit;
	int32_t drag_x, drag_y;
	uint64_t buttons[(KEY_CNT + 63) / 64], swallowed[(KEY_CNT + 63) / 64];
	unsigned button_count, stamp_next;
	struct selection_stamp stamps[32];
	struct tp_wire_client *last_keyboard_client, *last_pointer_client;
	uint64_t pointer_generation, keyboard_focus_generation;
	uint64_t keyboard_client_generation, pointer_client_generation;
	int32_t x, y;
	struct {
		int32_t width, height;
		struct tp_wire_shell_box before, after; /* surface-local 24.8 */
	} hover;
	int64_t hotspot_x, hotspot_y;
	struct axis_accumulator scroll[2];
	uint32_t frame_source;
	bool frame_has_source;
	int keymap_fd;
	uint32_t keymap_size, modifiers[4];
	int32_t repeat_rate, repeat_delay;
	uint64_t keys[(KEY_CNT + 63) / 64];
	bool ime_routing_disabled;
	uint64_t returned[(KEY_CNT + 63) / 64];
	uint64_t ime_keys[(KEY_CNT + 63) / 64], ime_swallowed[(KEY_CNT + 63) / 64];
};

struct shape_device {
	struct tp_wire_seat *seat;
	uint64_t generation;
};


bool tp_seat_focus_allowed(struct tp_wire_surface *surface);
bool tp_seat_is_icon(struct tp_wire_surface *surface);
int32_t tp_seat_clamp_fixed(int64_t value);
void tp_seat_cursor_default(struct tp_wire_seat *s);
void tp_seat_leave(struct tp_wire_seat *s, struct tp_wire_seat_resource *res,
	struct tp_wire_surface *surface, uint16_t op, bool frame);
void tp_seat_pointer_enter(struct tp_wire_seat *s, struct tp_wire_seat_resource *res);
void tp_seat_set_pointer_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	int32_t x, int32_t y, bool notify_leave);
void tp_seat_stamp(struct tp_wire_seat *s, uint32_t serial, bool pointer);

/* Shared by keyboard and pointer dispatch on every input batch. */
static inline uint32_t tp_seat_next_serial(struct tp_wire_seat *s) {
	if (++s->display->serial == 0)
		++s->display->serial;
	return s->display->serial;
}

static inline void tp_seat_resource_event(struct tp_wire_seat_resource *res, uint16_t op,
	const union tam_wire_arg *args, size_t count) {
	tp_wire_event(res->client, res->id, op, args, count);
}

static inline struct tp_wire_seat_resource *tp_seat_pointers(struct tp_wire_seat *s) {
	return s->pointer_focus ? s->pointer_focus->client->pointers : NULL;
}
