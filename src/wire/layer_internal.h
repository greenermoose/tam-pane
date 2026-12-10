/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_LAYER_INTERNAL_H
#define TP_WIRE_LAYER_INTERNAL_H

#include "shell_internal.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"

struct tp_wire_layer_output;
struct tp_wire_layer {
	struct tp_wire_layer *next, **prev;
	struct tp_wire_layer_output *group;
	struct tp_wire_surface *surface;
	struct tp_wire_window *popup;
	struct tp_wire_layer_state current, pending;
	uint32_t inline_queue[4], *queue, ack;
	unsigned head, count, capacity;
	uint32_t id, initial_layer, version, sent_width, sent_height;
	bool initialized, sent, changed, closed;
};

const struct tp_wire_output_state *tp_wire_output_current(const struct tp_wire_output *);
struct tp_wire_display *tp_wire_output_display(const struct tp_wire_output *);
bool tp_wire_layer_attach(struct tp_wire_surface *);
bool tp_wire_layer_precommit(struct tp_wire_surface *);
void tp_wire_layer_committed(struct tp_wire_surface *);
void tp_wire_layer_output_changed(struct tp_wire_output *);
void tp_wire_layer_output_removed(struct tp_wire_output *);
void tp_wire_layer_finish(struct tp_wire_display *);
void tp_wire_layer_focus_changed(struct tp_wire_display *);
bool tp_wire_popup_layer_parent(struct tp_wire_client *, uint32_t, struct tp_wire_layer *);
void tp_wire_popup_layer_bounds(struct tp_wire_window *);

#endif
