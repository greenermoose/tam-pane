/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_LAYER_H
#define TP_WIRE_LAYER_H

#include "tam-pane/wire/shell.h"

struct tp_wire_layer;

struct tp_wire_layer_state {
	struct tp_wire_output *output;
	const char *name;
	struct tp_wire_shell_box box;
	uint32_t layer, anchor, keyboard, width, height, serial;
	int32_t zone, margin[4]; /* top, right, bottom, left */
	bool mapped, visible;
};

struct tp_wire_layer_options {
	void *data;
	void (*created)(struct tp_wire_layer *, void *);
	void (*changed)(struct tp_wire_layer *, void *);
	void (*destroyed)(struct tp_wire_layer *, void *);
	void (*usable)(struct tp_wire_output *, const struct tp_wire_shell_box *, void *);
	void (*focus_changed)(void *);
	/* A mapped layer went from exclusive to on-demand keyboard use. Called
	 * before focus_changed, while the seat still shows who had the keys. */
	void (*yielded)(struct tp_wire_layer *, void *);
};

/* Enable after xdg-shell and before clients. Callbacks run on the display
 * thread and may inspect state and route focus. Defer dispatch and object
 * destruction until they return. */
bool tp_wire_layer_enable(struct tp_wire_display *, const struct tp_wire_layer_options *);
const struct tp_wire_layer_state *tp_wire_layer_current(const struct tp_wire_layer *);
struct tp_wire_surface *tp_wire_layer_surface(const struct tp_wire_layer *);
/* The layer-shell role owning a surface, or NULL. */
struct tp_wire_layer *tp_wire_surface_layer(const struct tp_wire_surface *);
void tp_wire_layer_selected_output(struct tp_wire_display *, struct tp_wire_output *);
void tp_wire_layer_output_enabled(struct tp_wire_output *, bool);
/* Resolve host-requested keyboard focus, including a popup chosen by the
 * host's grab policy. The host applies the result to the seat. */
struct tp_wire_surface *tp_wire_layer_keyboard_focus(struct tp_wire_display *,
	struct tp_wire_surface *requested);

#endif
