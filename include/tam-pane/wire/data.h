/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_DATA_H
#define TP_WIRE_DATA_H

#include "tam-pane/wire/server.h"

struct tp_wire_surface;

struct tp_wire_data_options {
	bool (*allow_drag)(struct tp_wire_surface *origin, void *);
	/* NULL hides the icon. Offsets are logical pixels from the pointer.
	 * Callbacks run on the display thread and may inspect surface state.
	 * Dispatch and lifecycle changes must wait until the callback returns. */
	void (*icon)(struct tp_wire_surface *, int32_t x, int32_t y, void *);
	/* Runs on the display thread, with the same restrictions as icon. */
	void (*drag_changed)(bool active, void *);
	void *data;
};

/* Enable once, after the seat and before accepting clients. */
bool tp_wire_data_enable(struct tp_wire_display *, const struct tp_wire_data_options *);
/* Replace the clipboard selection with a compositor-owned UTF-8 buffer. */
bool tp_wire_data_set_clipboard_text(struct tp_wire_display *, const char *text, size_t len);

#endif
