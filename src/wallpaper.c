/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/wallpaper.h"
#include "font8x16.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_vte_font.h>
#include "tam-pane/platform/native.h"

/*
 * Large Tamlinux tree (tamarack) from tamlinux/ASCII-ART (6 rows x 8 cols):
 *
 *    /\
 *   /\/\
 *  ///\\\
 * ///\/\\\
 * /  ||  \
 *    ||
 */
static const char *const TREE_LINES[TP_WALLPAPER_ROWS] = {
	"   /\\   ",
	"  /\\/\\  ",
	" ///\\\\\\ ",
	"///\\/\\\\\\",
	"/  ||  \\",
	"   ||   ",
};

struct tp_wallpaper {
	struct tam_vte_font_cache fonts;
	bool warned;
};

struct tp_monitor_wallpaper {
	struct tp_scene_node *scene_buf;
	struct tp_rect usable;
	double scale;
	int pt_tenths;
	bool has_buffer;
};

struct tp_wp_pixel_buf {
	struct tp_hw_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void wp_pixel_buf_destroy(struct tp_hw_buffer *buffer) {
	struct tp_wp_pixel_buf *pb = tp_container_of(buffer, pb, base);
	tp_hw_buffer_finish(buffer);
	free(pb->pixels);
	free(pb);
}

static bool wp_pixel_buf_begin_data_ptr_access(struct tp_hw_buffer *wlr_buf,
											   uint32_t flags, void **data,
											   uint32_t *format,
											   size_t *stride) {
	if (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	struct tp_wp_pixel_buf *pb = tp_container_of(wlr_buf, pb, base);
	*data = pb->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = pb->stride;
	return true;
}

static void wp_pixel_buf_end_data_ptr_access(struct tp_hw_buffer *wlr_buf) {
	(void)wlr_buf;
}

static const struct tp_hw_buffer_impl wp_pixel_buf_impl = {
	.destroy = wp_pixel_buf_destroy,
	.begin_data_ptr_access = wp_pixel_buf_begin_data_ptr_access,
	.end_data_ptr_access = wp_pixel_buf_end_data_ptr_access,
};

static struct tp_wp_pixel_buf *wp_pixel_buf_create(int w, int h) {
	if (w <= 0 || h <= 0)
		return NULL;
	struct tp_wp_pixel_buf *pb = calloc(1, sizeof(*pb));
	if (!pb)
		return NULL;
	pb->stride = (size_t)w * 4;
	pb->pixels = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
	if (!pb->pixels) {
		free(pb);
		return NULL;
	}
	tp_hw_buffer_init(&pb->base, &wp_pixel_buf_impl, w, h);
	return pb;
}

const char *tp_wallpaper_line(int row) {
	if (row < 0 || row >= TP_WALLPAPER_ROWS)
		return NULL;
	return TREE_LINES[row];
}

int tp_wallpaper_pt_tenths(int usable_h) {
	if (usable_h <= 0)
		return 240;
	/* Target ~20% of usable height across 6 rows, rounded to whole points. */
	int pt = (int)lround((double)usable_h * 0.20 / (double)TP_WALLPAPER_ROWS * 0.6);
	if (pt < 16)
		pt = 16;
	if (pt > 64)
		pt = 64;
	return pt * 10;
}

/* Premultiplied ARGB8888 pixel from opaque color and 8-bit glyph coverage. */
static uint32_t premul_cover(uint32_t rgb, unsigned cover) {
	if (cover == 0)
		return 0;
	unsigned r = (((rgb >> 16) & 0xffu) * cover + 127u) / 255u;
	unsigned g = (((rgb >> 8) & 0xffu) * cover + 127u) / 255u;
	unsigned b = ((rgb & 0xffu) * cover + 127u) / 255u;
	return (cover << 24) | (r << 16) | (g << 8) | b;
}

static void draw_glyph_mask(uint32_t *pixels, int w, int h, int x0, int y0,
							int cell_w, int cell_h, const uint8_t *mask,
							uint32_t rgb) {
	for (int gy = 0; gy < cell_h; gy++) {
		int py = y0 + gy;
		if (py < 0 || py >= h)
			continue;
		uint32_t *row = pixels + (size_t)py * (size_t)w;
		for (int gx = 0; gx < cell_w; gx++) {
			int px = x0 + gx;
			if (px < 0 || px >= w)
				continue;
			uint8_t cover = mask[(size_t)gy * (size_t)cell_w + (size_t)gx];
			if (cover)
				row[px] = premul_cover(rgb, cover);
		}
	}
}

static void draw_glyph_bitmap(uint32_t *pixels, int w, int h, int x0, int y0,
							  int scale, uint32_t cp, uint32_t rgb) {
	const uint8_t *rows =
		tp_font8x8[(cp < 0x20 || cp > 0x7E ? '?' : cp) - 0x20];
	uint32_t argb = 0xFF000000u | (rgb & 0x00FFFFFFu);
	for (int by = 0; by < 16; by++) {
		uint8_t bits = rows[by / 2];
		for (int bx = 0; bx < 8; bx++) {
			if (!(bits & (0x80u >> bx)))
				continue;
			for (int sy = 0; sy < scale; sy++) {
				int py = y0 + by * scale + sy;
				if (py < 0 || py >= h)
					continue;
				uint32_t *dst = pixels + (size_t)py * (size_t)w;
				for (int sx = 0; sx < scale; sx++) {
					int px = x0 + bx * scale + sx;
					if (px >= 0 && px < w)
						dst[px] = argb;
				}
			}
		}
	}
}

void tp_wallpaper_render_pixels(struct tam_vte_font *font, uint32_t *pixels,
								int w, int h, int cell_w, int cell_h,
								int bitmap_scale) {
	if (!pixels || w <= 0 || h <= 0 || cell_w <= 0 || cell_h <= 0)
		return;
	memset(pixels, 0, (size_t)w * (size_t)h * sizeof(uint32_t));
	for (int r = 0; r < TP_WALLPAPER_ROWS; r++) {
		const char *line = TREE_LINES[r];
		int y0 = r * cell_h;
		for (int c = 0; c < TP_WALLPAPER_COLS && line[c]; c++) {
			char ch = line[c];
			if (ch == ' ')
				continue;
			uint32_t rgb = (ch == '|') ? TP_WALLPAPER_TRUNK_ARGB
									   : TP_WALLPAPER_LEAF_ARGB;
			int x0 = c * cell_w;
			if (font) {
				const struct tam_vte_glyph *g =
					tam_vte_font_glyph(font, (uint32_t)(unsigned char)ch, 1);
				if (g && g->mask)
					draw_glyph_mask(pixels, w, h, x0, y0, cell_w, cell_h,
									g->mask, rgb);
			} else {
				draw_glyph_bitmap(pixels, w, h, x0, y0,
								  bitmap_scale > 0 ? bitmap_scale : 1,
								  (uint32_t)(unsigned char)ch, rgb);
			}
		}
	}
}

static struct tam_vte_font *open_font(struct tp_wallpaper *wp, int pt_tenths,
									  double scale) {
	struct tam_vte_font_key key = {
		.pt_tenths = pt_tenths,
		.dpi = (int)lround(96.0 * scale),
	};
	const char *path = tam_vte_font_find(NULL);
	char err[256] = "no monospace font is installed";
	struct tam_vte_font *font = NULL;
	if (path) {
		snprintf(key.path, sizeof(key.path), "%s", path);
		font = tam_vte_font_cache_acquire(&wp->fonts, &key, err, sizeof(err));
	}
	if (!font && !wp->warned) {
		wp->warned = true;
		tam_log_warn("wallpaper: %s; using the built-in font", err);
	}
	return font;
}

static int snap(int offset, double scale) {
	for (int i = 0; i < 16 && offset - i >= 0; i++) {
		double px = (offset - i) * scale;
		if (fabs(px - round(px)) < 0.001)
			return offset - i;
	}
	return offset;
}

bool tp_wallpaper_init(struct tp_server *s) {
	if (!s)
		return false;
	struct tp_wallpaper *wp = calloc(1, sizeof(*wp));
	if (!wp)
		return false;
	tam_vte_font_cache_init(&wp->fonts);
	s->wallpaper = wp;
	return true;
}

void tp_wallpaper_monitor_destroy(struct tp_monitor *m) {
	if (!m || !m->wallpaper)
		return;
	if (m->wallpaper->scene_buf)
		tp_scene_node_destroy(m->wallpaper->scene_buf);
	free(m->wallpaper);
	m->wallpaper = NULL;
}

void tp_wallpaper_finish(struct tp_server *s) {
	if (!s || !s->wallpaper)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) tp_wallpaper_monitor_destroy(m);
	tam_vte_font_cache_free(&s->wallpaper->fonts);
	free(s->wallpaper);
	s->wallpaper = NULL;
}

void tp_wallpaper_monitor_update(struct tp_monitor *m) {
	if (!m || !m->server || !m->server->wallpaper)
		return;
	struct tp_server *s = m->server;
	struct tp_wallpaper *wp = s->wallpaper;

	if (m->disabled || !s->settings.wallpaper_builtin) {
		if (m->wallpaper && m->wallpaper->scene_buf)
			tp_scene_node_set_enabled(m->wallpaper->scene_buf, false);
		return;
	}

	struct tp_rect area = m->usable;
	if (area.w <= 0 || area.h <= 0)
		area = m->area;
	if (area.w <= 0 || area.h <= 0) {
		if (m->wallpaper && m->wallpaper->scene_buf)
			tp_scene_node_set_enabled(m->wallpaper->scene_buf, false);
		return;
	}

	if (!m->wallpaper) {
		m->wallpaper = calloc(1, sizeof(*m->wallpaper));
		if (!m->wallpaper)
			return;
		m->wallpaper->scene_buf = tp_scene_buffer_anchor(
			s, TP_LAYER_BACKGROUND, TP_SCENE_ANCHOR_BEFORE, NULL);
		if (!m->wallpaper->scene_buf) {
			free(m->wallpaper);
			m->wallpaper = NULL;
			return;
		}
		tp_scene_node_set_input_enabled(m->wallpaper->scene_buf, false);
		tp_scene_node_set_enabled(m->wallpaper->scene_buf, false);
	}

	struct tp_monitor_wallpaper *mw = m->wallpaper;
	double scale = (m->output && m->output->scale > 0.0f)
					   ? (double)m->output->scale
					   : 1.0;
	int pt_tenths = tp_wallpaper_pt_tenths(area.h);

	bool same_metrics = mw->has_buffer && mw->pt_tenths == pt_tenths &&
						fabs(mw->scale - scale) < 0.001 &&
						mw->usable.x == area.x && mw->usable.y == area.y &&
						mw->usable.w == area.w && mw->usable.h == area.h;
	if (same_metrics) {
		tp_scene_node_set_enabled(mw->scene_buf, true);
		return;
	}

	struct tam_vte_font *font = open_font(wp, pt_tenths, scale);
	int bitmap_scale = pt_tenths / 120;
	if (bitmap_scale < 1)
		bitmap_scale = 1;
	int cell_w = font ? font->cell_w : 8 * bitmap_scale;
	int cell_h = font ? font->cell_h : 16 * bitmap_scale;
	int buf_w = TP_WALLPAPER_COLS * cell_w;
	int buf_h = TP_WALLPAPER_ROWS * cell_h;
	double drawn_scale = font ? scale : 1.0;
	int logical_w = (int)lround((double)buf_w / drawn_scale);
	int logical_h = (int)lround((double)buf_h / drawn_scale);
	if (logical_w < 1)
		logical_w = 1;
	if (logical_h < 1)
		logical_h = 1;

	struct tp_wp_pixel_buf *pb = wp_pixel_buf_create(buf_w, buf_h);
	if (!pb) {
		tam_vte_font_cache_release(&wp->fonts, font);
		return;
	}
	tp_wallpaper_render_pixels(font, pb->pixels, buf_w, buf_h, cell_w, cell_h,
							   bitmap_scale);
	tam_vte_font_cache_release(&wp->fonts, font);

	tp_scene_buffer_set_buffer(mw->scene_buf, &pb->base);
	tp_hw_buffer_drop(&pb->base);
	tp_scene_buffer_set_dest_size(mw->scene_buf, logical_w, logical_h);

	int px = m->area.x +
			 snap(area.x - m->area.x + (area.w - logical_w) / 2, scale);
	int py = m->area.y +
			 snap(area.y - m->area.y + (area.h - logical_h) / 2, scale);
	tp_scene_node_set_position(mw->scene_buf, px, py, NULL, NULL);
	tp_scene_node_set_enabled(mw->scene_buf, true);

	mw->usable = area;
	mw->scale = scale;
	mw->pt_tenths = pt_tenths;
	mw->has_buffer = true;
}

void tp_wallpaper_update_all(struct tp_server *s) {
	if (!s || !s->wallpaper)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) tp_wallpaper_monitor_update(m);
}
