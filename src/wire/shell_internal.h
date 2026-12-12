/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SHELL_INTERNAL_H
#define TP_WIRE_SHELL_INTERNAL_H

#include "surface_state.h"
#include "tam-pane/wire/shell.h"

#define TP_CONFIGURE_LIMIT 64
#define TP_INPUT_HISTORY 32
#define TP_ACTIVATION_LIMIT 256

enum {
	TP_XDG_ROLE, TP_XDG_DEFUNCT, TP_XDG_TOPMOST, TP_XDG_POPUP_PARENT,
	TP_XDG_SURFACE_STATE, TP_XDG_POSITIONER,
};
enum {
	TP_XDG_NOT_CONSTRUCTED = 1, TP_XDG_ALREADY_CONSTRUCTED, TP_XDG_BUFFER,
	TP_XDG_SERIAL, TP_XDG_SIZE, TP_XDG_DEFUNCT_ROLE,
};

struct tp_wire_positioner {
	struct tp_wire_shell_box anchor_rect;
	int32_t width, height, dx, dy, parent_width, parent_height;
	uint32_t anchor, gravity, adjustment, parent_serial;
	bool reactive;
};

struct tp_wire_configure {
	int32_t width, height;
	struct tp_wire_shell_box popup;
	uint32_t serial, states, decoration, decoration_id;
};

struct tp_wire_activation_grant {
	char token[33];
	char *app_id;
	uint64_t until;
};

struct tp_wire_input_stamp {
	struct tp_wire_surface *focus;
	uint64_t when;
	uint32_t serial, code;
	bool pointer, pressed, was_press;
};

struct tp_wire_shell {
	struct tp_wire_display *display;
	struct tp_wire_shell_options options;
	struct tp_wire_window *queued, **tail, *grab;
	struct tp_wire_input_stamp input[TP_INPUT_HISTORY];
	unsigned input_next;
	uint64_t popup_order;
	struct tp_wire_activation_grant grants[TP_ACTIVATION_LIMIT];
	bool locked;
};

struct tp_wire_xdg_base {
	struct tp_wire_client *client;
	struct tp_wire_window *windows, *ping_window;
	uint32_t id, ping;
};

struct tp_wire_window {
	struct tp_wire_xdg_base *base;
	struct tp_wire_surface *surface;
	struct tp_wire_window *base_next, **base_prev, *queue_next, **queue_prev;
	struct tp_wire_window *child, *sibling, **child_prev, *older_grab;
	struct tp_wire_window_state state;
	struct tp_wire_foreign *foreign;
	struct tp_wire_toplevel_configure desired, sent;
	struct tp_wire_positioner rules;
	struct tp_wire_shell_box geometry, pending_geometry, bounds, sent_popup;
	struct tp_wire_configure inline_queue[4], *configures, ack;
	unsigned head, count, capacity;
	char *title, *app_id;
	int32_t pending_limits[4];
	uint32_t id, role_id, version, decoration_id, decoration_epoch;
	uint64_t popup_order;
	uint32_t requested_mode, sent_mode, reposition, decoration_version;
	uint32_t pending_grab_seat, pending_grab_serial;
	bool initialized, configured, ack_pending, dismissed, has_bounds;
	bool geometry_dirty, has_geometry, reposition_pending, force;
	bool decoration_reset, decoration_sent, grabbed, announced;
};

void tp_wire_shell_finish(struct tp_wire_display *);
void tp_wire_shell_input(struct tp_wire_surface *, uint32_t serial, uint32_t code,
	bool pointer, bool pressed);
void tp_wire_shell_forget_input(struct tp_wire_surface *, bool pointer);
const struct tp_wire_input_stamp *tp_wire_shell_serial(struct tp_wire_client *,
	uint32_t seat, uint32_t serial, struct tp_wire_surface *, bool require_press);
bool tp_wire_seat_has_resource(struct tp_wire_client *, uint32_t);
struct tp_wire_surface *tp_wire_seat_pointer_serial(struct tp_wire_client *, uint32_t);
void tp_wire_shell_schedule(struct tp_wire_window *, bool force);
void tp_wire_shell_parent(struct tp_wire_window *, struct tp_wire_window *);
void tp_wire_shell_changed(struct tp_wire_window *);
void tp_wire_shell_role_destroy(void *);
bool tp_wire_shell_attach(struct tp_wire_surface *);
bool tp_wire_shell_precommit(struct tp_wire_surface *);
void tp_wire_shell_committed(struct tp_wire_surface *);
void tp_wire_shell_surface_destroyed(struct tp_wire_surface *);
bool tp_wire_shell_surface_destroy_request(struct tp_wire_surface *);
void tp_wire_shell_discard_buffer(struct tp_wire_surface *);

extern const struct tp_wire_handlers tp_wire_positioner_handlers;
extern const struct tp_wire_handlers tp_wire_popup_handlers;
extern const struct tp_wire_handlers tp_wire_toplevel_handlers;
extern const struct tp_wire_handlers tp_wire_decoration_manager_handlers;
extern const struct tp_wire_handlers tp_wire_activation_handlers;
bool tp_wire_positioner_place(struct tp_wire_window *, struct tp_wire_shell_box *);
bool tp_wire_popup_rules(struct tp_wire_window *, uint32_t);
void tp_wire_seat_shell_unmap(struct tp_wire_surface *);
void tp_wire_popup_reset_grab(struct tp_wire_window *);
uint32_t tp_wire_shell_decoration_mode(const struct tp_wire_window *);
struct tp_wire_output *tp_wire_output_from_resource(struct tp_wire_client *, uint32_t);

#endif
