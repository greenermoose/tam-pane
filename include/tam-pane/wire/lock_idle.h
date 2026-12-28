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
	bool (*lock_allowed)(void *);
	bool (*lock_ready)(void *);
	void (*lock_changed)(bool locked, void *);
	void (*lock_frame_needed)(struct tp_wire_output *, void *);
	void (*lock_surface_changed)(struct tp_wire_output *, struct tp_wire_surface *, void *);
	void (*idle_inhibited_changed)(bool inhibited, void *);
	void (*shortcuts_changed)(bool inhibited, void *);
	void *data;
};

/* Enable before listening or adopting clients, after enabling surfaces and seat. */
bool tp_wire_lock_idle_enable(struct tp_wire_display *, const struct tp_wire_lock_idle_options *);
void tp_wire_seat_lock_reset(struct tp_wire_display *);
void tp_wire_lock_maybe_ack(struct tp_wire_display *);
bool tp_wire_lock_has_owner(const struct tp_wire_display *);
bool tp_wire_session_locked(const struct tp_wire_display *);
/* Capture before submitting a secure frame. Confirm only after presentation.
 * Zero means there is no lock frame to acknowledge. Remove outputs only after
 * scanout is quiescent. New outputs must start covered while the session locks. */
/* A powered-off output retains its identity and leaves the presentation barrier. */
void tp_wire_lock_output_quiescent(struct tp_wire_output *, bool);
uint64_t tp_wire_lock_frame_token(const struct tp_wire_output *);
void tp_wire_lock_frame_presented(struct tp_wire_output *, uint64_t token);

/* Report physical activity before compositor binding and grab handling. */
/* Apply a host inhibitor to ordinary notifications, alongside native inhibitors. */
void tp_wire_idle_external_inhibited(struct tp_wire_display *, bool);
void tp_wire_idle_activity(struct tp_wire_display *);
void tp_wire_idle_surface_visible(struct tp_wire_surface *, bool);
bool tp_wire_shortcuts_inhibited(const struct tp_wire_display *);
/* True when the focused inhibitor belongs to this surface. */
bool tp_wire_shortcuts_inhibited_by(const struct tp_wire_display *,
	const struct tp_wire_surface *);
#endif
