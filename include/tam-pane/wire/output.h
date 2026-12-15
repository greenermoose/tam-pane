/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_OUTPUT_H
#define TP_WIRE_OUTPUT_H

#include "tam-pane/wire/server.h"

struct tp_wire_output;

/* Pixel mode, millimetres, and compositor logical coordinates.
 * Scale is the integer buffer scale advertised on wl_output. Strings
 * are copied. Name is unique and immutable while the output is live. */
struct tp_wire_output_state {
	const char *name, *description, *make, *model;
	int32_t width, height, refresh_mhz;
	int32_t mm_width, mm_height, subpixel, transform, scale;
	int32_t x, y, logical_width, logical_height;
};

const struct tp_wire_output_state *tp_wire_output_current(
	const struct tp_wire_output *);
struct tp_wire_output *tp_wire_output_create(struct tp_wire_display *,
	const struct tp_wire_output_state *);
bool tp_wire_output_update(struct tp_wire_output *,
	const struct tp_wire_output_state *);
/* Invalidates the host handle. Resolve outstanding presentation samples
 * for the output before removal. Client resources remain releasable. */
void tp_wire_output_remove(struct tp_wire_output *);

#endif
