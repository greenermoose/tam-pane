/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SHELL_H
#define TP_WIRE_SHELL_H

#include "tam-pane/wire/server.h"

struct tp_wire_surface;
struct tp_wire_window;
struct tp_wire_output;
struct tp_wire_layer;

struct tp_wire_shell_box {
	int32_t x, y, width, height;
};

enum tp_wire_window_role {
	TP_WIRE_TOPLEVEL = 1,
	TP_WIRE_POPUP,
};

struct tp_wire_window_state {
	enum tp_wire_window_role role;
	struct tp_wire_window *parent;
	struct tp_wire_layer *layer_parent;
	struct tp_wire_shell_box geometry, popup;
	const char *title, *app_id;
	int32_t configured_width, configured_height;
	int32_t min_width, min_height, max_width, max_height;
	uint32_t serial, states, decoration;
	bool mapped, requested_fullscreen;
};

struct tp_wire_toplevel_configure {
	int32_t width, height, bounds_width, bounds_height;
	/* Bits indexed by the corresponding xdg_toplevel protocol enum. */
	uint32_t states, capabilities;
	bool floating;
};

enum tp_wire_window_action {
	TP_WIRE_WINDOW_MENU, TP_WIRE_WINDOW_MOVE, TP_WIRE_WINDOW_RESIZE,
	TP_WIRE_WINDOW_MAXIMIZE, TP_WIRE_WINDOW_FULLSCREEN, TP_WIRE_WINDOW_MINIMIZE,
};

struct tp_wire_window_request {
	enum tp_wire_window_action action;
	struct tp_wire_output *output;
	int32_t x, y;
	uint32_t serial, edges;
	bool enabled;
};

struct tp_wire_shell_options {
	void *data;
	void (*initial)(struct tp_wire_window *, void *);
	void (*configured)(struct tp_wire_window *, uint32_t serial, void *);
	void (*changed)(struct tp_wire_window *, void *);
	void (*destroyed)(struct tp_wire_window *, void *);
	void (*request)(struct tp_wire_window *, const struct tp_wire_window_request *, void *);
	void (*grab_changed)(struct tp_wire_window *, void *);
	void (*activate)(struct tp_wire_window *, const char *app_id, void *);
	/* A toplevel, mapped or not, was activated with a token this server did
	 * not give out. True: it was the ID of a launch, and is dealt with. */
	bool (*launched)(struct tp_wire_window *, const char *token, void *);
	void (*pong)(struct tp_wire_window *, void *);
};

/* Enable after surfaces and before clients. Callbacks run on the display
 * thread. They may inspect snapshots, change policy and schedule events.
 * Dispatch and destruction of the display must wait until they return. */
bool tp_wire_shell_enable(struct tp_wire_display *, const struct tp_wire_shell_options *);
const struct tp_wire_window_state *tp_wire_window_current(const struct tp_wire_window *);
struct tp_wire_surface *tp_wire_window_surface(const struct tp_wire_window *);
/* The xdg window owning a surface, or NULL for non-window surfaces. */
struct tp_wire_window *tp_wire_surface_window(const struct tp_wire_surface *);
/* The client connection owning a window, or NULL. */
struct tp_wire_client *tp_wire_window_client(const struct tp_wire_window *);
bool tp_wire_window_configure(struct tp_wire_window *, const struct tp_wire_toplevel_configure *);
void tp_wire_window_close(struct tp_wire_window *);
int tp_wire_window_pid(const struct tp_wire_window *);
bool tp_wire_window_ping(struct tp_wire_window *);
/* Bounds are relative to the parent's window geometry. NULL clears them. */
void tp_wire_popup_bounds(struct tp_wire_window *, const struct tp_wire_shell_box *);
void tp_wire_popup_dismiss(struct tp_wire_window *);
bool tp_wire_popup_has_client(const struct tp_wire_window *, const struct tp_wire_surface *);
void tp_wire_shell_locked(struct tp_wire_display *, bool);

#endif
