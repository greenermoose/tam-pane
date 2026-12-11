/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_LOCK_IDLE_H
#define TP_WIRE_LOCK_IDLE_H
#include "tam-pane/wire/server.h"

struct tp_wire_output;
struct tp_wire_surface;
struct tp_wire_seat;

/* Callbacks run on the display thread. Defer dispatch and object lifetime
 * changes until they return. A NULL lock surface calls for an opaque cover. */
struct tp_wire_lock_idle_options {
	void (*lock_changed)(bool locked, void *);
	void (*lock_frame_needed)(struct tp_wire_output *, void *);
	void (*lock_surface_changed)(struct tp_wire_output *, struct tp_wire_surface *, void *);
	void (*idle_inhibited_changed)(bool inhibited, void *);
	void (*shortcuts_changed)(bool inhibited, void *);
	void *data;
};

/* Enable before listening or adopting clients, after enabling surfaces and seat. */
bool tp_wire_lock_idle_enable(struct tp_wire_display *, const struct tp_wire_lock_idle_options *);
bool tp_wire_session_locked(const struct tp_wire_display *);
/* Capture before submitting a secure frame. Confirm only after presentation.
 * Zero means there is no lock frame to acknowledge. Remove outputs only after
 * scanout is quiescent. New outputs must start covered while the session locks. */
uint64_t tp_wire_lock_frame_token(const struct tp_wire_output *);
void tp_wire_lock_frame_presented(struct tp_wire_output *, uint64_t token);

/* Report physical activity before compositor binding and grab handling. */
void tp_wire_idle_activity(struct tp_wire_display *);
void tp_wire_idle_surface_visible(struct tp_wire_surface *, bool);
bool tp_wire_shortcuts_inhibited(const struct tp_wire_display *);
#endif
