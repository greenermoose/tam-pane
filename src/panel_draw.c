/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/panel_draw.h"
#include "font8x16.h"
#include "tam-pane/platform/native.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam_uni.h>

struct tp_pixel_buf {
	struct tp_hw_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void pixel_buf_destroy(struct tp_hw_buffer *buffer) {
	struct tp_pixel_buf *pb = tp_container_of(buffer, pb, base);
	tp_hw_buffer_finish(buffer);
	free(pb->pixels);
	free(pb);
}

static bool pixel_buf_begin_data_ptr_access(struct tp_hw_buffer *wlr_buf,
											uint32_t flags, void **data,
											uint32_t *format, size_t *stride) {
	if (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	struct tp_pixel_buf *pb = tp_container_of(wlr_buf, pb, base);
	*data = pb->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = pb->stride;
	return true;
}

static void pixel_buf_end_data_ptr_access(struct tp_hw_buffer *wlr_buf) {
	(void)wlr_buf;
}

static const struct tp_hw_buffer_impl pixel_buf_impl = {
	.destroy = pixel_buf_destroy,
	.begin_data_ptr_access = pixel_buf_begin_data_ptr_access,
	.end_data_ptr_access = pixel_buf_end_data_ptr_access,
};

static struct tp_pixel_buf *pixel_buf_create(int w, int h) {
	if (w <= 0 || h <= 0)
		return NULL;
	struct tp_pixel_buf *pb = calloc(1, sizeof(*pb));
	if (!pb)
		return NULL;
	pb->stride = (size_t)w * 4;
	pb->pixels = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
	if (!pb->pixels) {
		free(pb);
		return NULL;
	}
	tp_hw_buffer_init(&pb->base, &pixel_buf_impl, w, h);
	return pb;
}

static int to_px(const struct tp_canvas *cv, int logical) {
	return (int)lround(logical * cv->scale);
}

void tp_canvas_fill(struct tp_canvas *cv, int x, int y, int w, int h,
					  uint32_t argb) {
	int x0 = to_px(cv, x), y0 = to_px(cv, y);
	int x1 = to_px(cv, x + w), y1 = to_px(cv, y + h);
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > cv->w ? cv->w : x1;
	y1 = y1 > cv->h ? cv->h : y1;
	for (int yy = y0; yy < y1; yy++) {
		uint32_t *row = cv->px + (size_t)yy * (size_t)cv->w;
		for (int xx = x0; xx < x1; xx++)
			row[xx] = argb;
	}
}

/* Lay an opaque color over one premultiplied pixel with 8-bit coverage. */
static uint32_t blend(uint32_t dst, uint32_t src, unsigned cover) {
	uint32_t out = 0;
	for (int shift = 0; shift < 32; shift += 8) {
		unsigned d = (dst >> shift) & 0xff, c = (src >> shift) & 0xff;
		out |= ((c * cover + d * (255 - cover) + 127) / 255) << shift;
	}
	return out;
}

static void draw_mask(struct tp_canvas *cv, int x, int y, const uint8_t *mask,
					  uint32_t argb) {
	for (int gy = 0; gy < cv->cell_h; gy++) {
		if (y + gy < 0 || y + gy >= cv->h)
			continue;
		uint32_t *row = cv->px + (size_t)(y + gy) * (size_t)cv->w;
		for (int gx = 0; gx < cv->cell_w; gx++) {
			uint8_t cover = mask[gy * cv->cell_w + gx];
			if (cover && x + gx >= 0 && x + gx < cv->w)
				row[x + gx] = blend(row[x + gx], argb, cover);
		}
	}
}

static void draw_bitmap(struct tp_canvas *cv, int x, int y, uint32_t cp,
						uint32_t argb) {
	uint8_t mask[16 * 8];
	const uint8_t *rows =
		tp_font8x8[(cp < 0x20 || cp > 0x7E ? '?' : cp) - 0x20];
	for (int i = 0; i < 16 * 8; i++)
		mask[i] = rows[i / 16] & (0x80u >> (i % 8)) ? 255 : 0;
	draw_mask(cv, x, y, mask, argb);
}

int tp_canvas_text(struct tp_canvas *cv, int y, int h, int col, const char *s,
					 uint32_t argb) {
	const int left = to_px(cv, 12);
	const int cols = (cv->w - 2 * left) / cv->cell_w;
	const int top = (to_px(cv, y) + to_px(cv, y + h) - cv->cell_h) / 2;
	size_t len = strlen(s);
	for (; len && col < cols; col++) {
		uint32_t cp;
		size_t used = tam_utf8_decode(s, len, &cp);
		s += used;
		len -= used;
		int x = left + col * cv->cell_w;
		if (!cv->font) {
			draw_bitmap(cv, x, top, cp, argb);
			continue;
		}
		const struct tam_vte_glyph *g =
			cp < 0x20 ? NULL : tam_vte_font_glyph(cv->font, cp, 1);
		if (g && g->mask)
			draw_mask(cv, x, top, g->mask, argb);
	}
	return col;
}

struct tam_vte_font *tp_canvas_font(struct tam_vte_font_cache *fonts,
									int pt_tenths, double scale, char *err,
									size_t err_size) {
	struct tam_vte_font_key key = {
		.pt_tenths = pt_tenths,
		.dpi = (int)lround(96 * scale),
	};
	const char *path = tam_vte_font_find(NULL);
	if (!path) {
		snprintf(err, err_size, "no monospace font is installed");
		return NULL;
	}
	snprintf(key.path, sizeof(key.path), "%s", path);
	return tam_vte_font_cache_acquire(fonts, &key, err, err_size);
}

struct tp_hw_buffer *tp_canvas_create(struct tp_canvas *cv, int w, int h,
									  double scale, struct tam_vte_font *font) {
	/* The bitmap font has one size, so the display enlarges it. */
	const double drawn = font ? scale : 1.0;
	*cv = (struct tp_canvas){
		.w = (int)lround(w * drawn),
		.h = (int)lround(h * drawn),
		.scale = drawn,
		.font = font,
		.cell_w = font ? font->cell_w : 8,
		.cell_h = font ? font->cell_h : 16,
	};
	struct tp_pixel_buf *pb = pixel_buf_create(cv->w, cv->h);
	if (!pb)
		return NULL;
	cv->px = pb->pixels;
	return &pb->base;
}

int tp_canvas_snap(int offset, double scale) {
	for (int i = 0; i < 16 && offset - i >= 0; i++) {
		double px = (offset - i) * scale;
		if (fabs(px - round(px)) < 0.001)
			return offset - i;
	}
	return offset;
}
