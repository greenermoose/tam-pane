/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SURFACE_STATE_H
#define TP_WIRE_SURFACE_STATE_H
#include "surface_internal.h"

enum tp_surface_dirty {
	TP_ATTACH = 1, TP_INPUT = 2, TP_OPAQUE = 4,
};
struct tp_wire_callback {
	struct tp_wire_callback *next, **prev;
	struct tp_wire_client *client;
	uint32_t id;
};
struct tp_wire_update {
	struct tp_wire_update *next;
	struct tp_wire_surface_state state;
	struct tp_region damage, buffer_damage, input, opaque;
	struct tp_wire_callback *frames;
	struct tp_wire_presentation *feedback;
	struct tp_wire_dependency *children;
	unsigned dirty;
	struct tp_wire_dependency *claim;
	bool input_set, has_destination, committed_buffer;
	int32_t destination[2];
	uint32_t viewport_id;
};
enum tp_wire_surface_role {
	TP_SURFACE_NO_ROLE, TP_SURFACE_SUBSURFACE, TP_SURFACE_CURSOR,
	TP_SURFACE_XDG_TOPLEVEL, TP_SURFACE_XDG_POPUP, TP_SURFACE_LAYER, TP_SURFACE_DRAG_ICON,
	TP_SURFACE_LOCK, TP_SURFACE_IME_POPUP,
};
struct tp_wire_surface {
	uint32_t guide_id;
	int64_t warp_until_ms; /* zero after use or keyboard leave */
	struct tp_wire_client *client;
	uint32_t id, version, idle_inhibitors;
	uint64_t identity;
	struct tp_wire_update pending, current;
	struct tp_wire_update *first, *last;
	struct tp_wire_callback *frames;
	struct tp_wire_extension *viewport, *fractional;
	struct tp_wire_subsurface *role, *children, *pending_children;
	struct tp_wire_membership *outputs;
	struct tp_wire_window *window;
	struct tp_wire_layer *layer;
	struct tp_wire_lock_surface *lock_surface;
	struct tp_wire_ime_popup *ime_popup;
	struct tp_wire_shortcut *shortcut;
	enum tp_wire_surface_role role_kind;
	uint32_t preferred_scale, preferred_transform, preferred_fractional;
	void *host_data;
	struct tp_wire_surface *notify_next;
	bool notify_pending, had_buffer, idle_visible;
};
struct tp_wire_extension {
	struct tp_wire_surface *surface;
	struct tp_wire_client *client;
	uint32_t id;
};
extern const struct tp_wire_handlers tp_wire_viewporter_handlers;
extern const struct tp_wire_handlers tp_wire_fractional_handlers;
extern const struct tp_wire_handlers tp_wire_presentation_handlers;
void tp_wire_frames_finish(struct tp_wire_callback **, bool, uint32_t);
void tp_wire_surface_extensions_finish(struct tp_wire_surface *);
void tp_wire_surface_outputs_finish(struct tp_wire_surface *);
void tp_wire_output_sync(struct tp_wire_output *, struct tp_wire_client *, uint32_t);
void tp_wire_seat_surface_committed(struct tp_wire_surface *);
void tp_wire_seat_surface_destroyed(struct tp_wire_surface *);
#endif
