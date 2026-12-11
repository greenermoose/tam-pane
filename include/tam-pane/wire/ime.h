/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_IME_H
#define TP_WIRE_IME_H

#include "tam-pane/wire/shell.h"

struct tp_wire_ime_options {
	void *data;
	/* NULL box withdraws the popup. Called on the display thread while
	 * the surface is valid. Defer dispatch and destruction until return. */
	void (*popup)(struct tp_wire_surface *, const struct tp_wire_shell_box *, void *);
};

bool tp_wire_ime_enable(struct tp_wire_display *, const struct tp_wire_ime_options *);
/* The origin is in layout coordinates and belongs to the current focus.
 * Bounds are in the same coordinate space. NULL removes the placement. */
void tp_wire_ime_geometry(struct tp_wire_surface *, int32_t x, int32_t y,
	const struct tp_wire_shell_box *bounds);

#endif
