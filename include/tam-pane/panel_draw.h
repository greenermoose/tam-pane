/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Text and boxes drawn by the compositor itself: the composer's panel and
 * the message in the frame of a program that is still starting. */
#ifndef TAM_PANE_PANEL_DRAW_H
#define TAM_PANE_PANEL_DRAW_H

#include <stdint.h>
#include <tam_vte_font.h>

struct tp_hw_buffer;

/* Laid out in logical pixels and drawn in the display's own, so nothing is
 * enlarged afterwards. */
struct tp_canvas {
	uint32_t *px; /* premultiplied ARGB8888, w * h */
	int w, h;
	double scale;
	struct tam_vte_font *font; /* NULL: the built-in bitmap font */
	int cell_w, cell_h;
};

/* The monospace font at this size (tenths of a point) and scale, or NULL with
 * a reason in err. Give it back with tam_vte_font_cache_release. */
struct tam_vte_font *tp_canvas_font(struct tam_vte_font_cache *fonts,
	int pt_tenths, double scale, char *err, size_t err_size);

/* A cleared canvas for a box of w by h logical pixels, and the buffer that
 * owns its pixels. Without a font the scale is 1, because the bitmap font has
 * one size. NULL when out of memory. */
struct tp_hw_buffer *tp_canvas_create(struct tp_canvas *cv, int w, int h,
	double scale, struct tam_vte_font *font);

void tp_canvas_fill(struct tp_canvas *cv, int x, int y, int w, int h,
	uint32_t argb);

/* Draw s from column col of a row whose logical box is y to y + h. Returns
 * the column after the last character. */
int tp_canvas_text(struct tp_canvas *cv, int y, int h, int col, const char *s,
	uint32_t argb);

/* The nearest offset at or before this one that is a whole number of the
 * display's pixels, so that the drawing is not resampled. */
int tp_canvas_snap(int offset, double scale);

#endif
