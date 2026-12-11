/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_LOCK_IDLE_INTERNAL_H
#define TP_WIRE_LOCK_IDLE_INTERNAL_H
#include "server_internal.h"
#include "tam-pane/wire/lock_idle.h"

struct tp_wire_lock_idle {
	struct tp_wire_lock_idle_options options;
	struct tp_wire_lock *owner;
	struct tp_wire_idle_notification *pending, *idled;
	struct tp_wire_idle_inhibitor *inhibitors;
	struct tp_wire_shortcut *shortcut;
	uint64_t last_activity, uninhibited_at, timer_due;
	int timer;
	bool locked, inhibited, stopping;
};

void tp_wire_lock_maybe_ack(struct tp_wire_display *);
bool tp_wire_lock_outputs_ready(struct tp_wire_display *);
void tp_wire_lock_outputs_reset(struct tp_wire_display *);
void tp_wire_lock_output_changed(struct tp_wire_output *);
void tp_wire_lock_output_gone(struct tp_wire_output *);
bool tp_wire_lock_precommit(struct tp_wire_surface *);
void tp_wire_lock_surface_committed(struct tp_wire_surface *);
void tp_wire_lock_surface_gone(struct tp_wire_surface *);
bool tp_wire_lock_focus_allowed(struct tp_wire_surface *);
struct tp_wire_surface *tp_wire_seat_keyboard_focused(struct tp_wire_display *);
void tp_wire_shortcut_surface_gone(struct tp_wire_surface *);
struct tp_wire_surface *tp_wire_seat_keyboard_focused(struct tp_wire_display *);
void tp_wire_shortcut_surface_gone(struct tp_wire_surface *);
void tp_wire_seat_lock_reset(struct tp_wire_display *);
void tp_wire_shortcut_focus(struct tp_wire_display *, struct tp_wire_surface *);
void tp_wire_idle_surface_gone(struct tp_wire_surface *);
void tp_wire_idle_recheck(struct tp_wire_display *);
void tp_wire_lock_idle_finish(struct tp_wire_display *);

extern const struct tp_wire_handlers tp_wire_lock_manager_handlers;
extern const struct tp_wire_handlers tp_wire_idle_manager_handlers;
extern const struct tp_wire_handlers tp_wire_inhibit_manager_handlers;
extern const struct tp_wire_handlers tp_wire_shortcut_manager_handlers;
#endif
