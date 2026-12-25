/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_IME_H
#define TP_WIRE_IME_H

#include "tam-pane/wire/shell.h"
#include <stddef.h>

enum {
	TP_WIRE_IME_INSERT_MAX = 40000,
	TP_WIRE_IME_PIECE_MAX = 4000,
};

enum tp_wire_ime_insert_result {
	TP_WIRE_IME_INSERTED,
	TP_WIRE_IME_NO_EDITOR,
	TP_WIRE_IME_NO_FOCUS,
	TP_WIRE_IME_INVALID,
	TP_WIRE_IME_SENSITIVE,
	TP_WIRE_IME_TERMINAL_MULTILINE,
	TP_WIRE_IME_FOCUS_CHANGED,
	TP_WIRE_IME_COMPOSING,
	TP_WIRE_IME_LOCKED,
};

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
const char *tp_wire_ime_insert_result_name(enum tp_wire_ime_insert_result);
/* Insert valid UTF-8 (at most TP_WIRE_IME_INSERT_MAX bytes) directly into the
 * enabled text input on expected_focus (or any focused surface when NULL). */
enum tp_wire_ime_insert_result tp_wire_ime_insert(struct tp_wire_display *,
	const struct tp_wire_surface *expected_focus, const char *text, size_t len);
/* Same as tp_wire_ime_insert, optionally allowing multiline commits when the
 * focused client has terminal content purpose and handles them as paste. */
enum tp_wire_ime_insert_result tp_wire_ime_insert_ex(struct tp_wire_display *,
	const struct tp_wire_surface *expected_focus, const char *text, size_t len,
	bool allow_terminal_multiline);

#endif
