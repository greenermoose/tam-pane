/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/chord_overlay.h"
#include "font8x16.h"
#include "tam-pane/chord.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_uni.h>
#include <tam_vte_font.h>
#include "tam-pane/platform/native.h"

/* Text size in tenths of a point. */
enum { TEXT_PT_TENTHS = 110 };

struct tp_chord_overlay {
	struct tp_scene_node *scene_buf;
	struct tp_rect box;
	struct tam_vte_font_cache fonts;
	bool warned;
};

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

/* The panel is laid out in logical pixels and drawn in the display's own, so
 * nothing is enlarged afterwards. */
struct canvas {
	uint32_t *px;
	int w, h;
	double scale;
	struct tam_vte_font *font; /* NULL: the built-in bitmap font */
	int cell_w, cell_h;
};

static int to_px(const struct canvas *cv, int logical) {
	return (int)lround(logical * cv->scale);
}

static void fill_rect(struct canvas *cv, int x, int y, int w, int h,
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

static void draw_mask(struct canvas *cv, int x, int y, const uint8_t *mask,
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

static void draw_bitmap(struct canvas *cv, int x, int y, uint32_t cp,
						uint32_t argb) {
	uint8_t mask[16 * 8];
	const uint8_t *rows =
		tp_font8x8[(cp < 0x20 || cp > 0x7E ? '?' : cp) - 0x20];
	for (int i = 0; i < 16 * 8; i++)
		mask[i] = rows[i / 16] & (0x80u >> (i % 8)) ? 255 : 0;
	draw_mask(cv, x, y, mask, argb);
}

/* Draw s from column col of a row whose logical box is y to y + h. Returns
 * the column after the last character. */
static int draw_text(struct canvas *cv, int y, int h, int col, const char *s,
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

/* Two columns, the second moved right when the first is long. */
static void draw_pair(struct canvas *cv, int y, int h, int width,
					  const char *key, const char *text, uint32_t argb) {
	int col = draw_text(cv, y, h, 2, key, argb) + 1;
	draw_text(cv, y, h, col < 3 + width ? 3 + width : col, text, argb);
}

/* The monospace font at this scale, kept for the next time. */
static struct tam_vte_font *open_font(struct tp_chord_overlay *ov,
									  double scale) {
	struct tam_vte_font_key key = {
		.pt_tenths = TEXT_PT_TENTHS,
		.dpi = (int)lround(96 * scale),
	};
	const char *path = tam_vte_font_find(NULL);
	char err[256] = "no monospace font is installed";
	struct tam_vte_font *font = NULL;
	if (path) {
		snprintf(key.path, sizeof(key.path), "%s", path);
		font = tam_vte_font_cache_acquire(&ov->fonts, &key, err, sizeof(err));
	}
	if (!font && !ov->warned) {
		ov->warned = true;
		tam_log_warn("composer: %s; using the built-in font", err);
	}
	return font;
}

/* The nearest offset at or before this one that is a whole number of the
 * display's pixels, so that the drawing is not resampled. */
static int snap(int offset, double scale) {
	for (int i = 0; i < 16 && offset - i >= 0; i++) {
		double px = (offset - i) * scale;
		if (fabs(px - round(px)) < 0.001)
			return offset - i;
	}
	return offset;
}

bool tp_chord_overlay_init(struct tp_server *s) {
	if (!s)
		return false;
	struct tp_chord_overlay *ov = calloc(1, sizeof(*ov));
	if (!ov)
		return false;
	ov->scene_buf = tp_scene_buffer_anchor(s, TP_LAYER_OVERLAY,
		TP_SCENE_ANCHOR_AFTER, NULL);
	if (!ov->scene_buf) {
		free(ov);
		return false;
	}
	tp_scene_node_set_enabled(ov->scene_buf, false);
	tam_vte_font_cache_init(&ov->fonts);
	s->chord_overlay = ov;
	return true;
}

void tp_chord_overlay_finish(struct tp_server *s) {
	if (!s || !s->chord_overlay)
		return;
	if (s->chord_overlay->scene_buf)
		tp_scene_node_destroy(s->chord_overlay->scene_buf);
	tam_vte_font_cache_free(&s->chord_overlay->fonts);
	free(s->chord_overlay);
	s->chord_overlay = NULL;
}

bool tp_chord_overlay_box(const struct tp_server *s, struct tp_rect *box) {
	const struct tp_chord_overlay *ov = s ? s->chord_overlay : NULL;
	if (!ov || !tp_scene_node_enabled(ov->scene_buf))
		return false;
	if (box)
		*box = ov->box;
	return true;
}

void tp_chord_overlay_update(struct tp_server *s) {
	if (!s || !s->chord_overlay || !s->chord_overlay->scene_buf)
		return;
	struct tp_chord_overlay *ov = s->chord_overlay;

	if (s->locked || s->frozen || !s->settings.chord_overlay_builtin ||
		!tp_chord_is_composing(&s->chord) || !s->selmon) {
		tp_scene_node_set_enabled(ov->scene_buf, false);
		return;
	}

	const struct tp_chord_state *st = &s->chord;
	struct tp_rect area = s->selmon->usable;
	if (area.w <= 0 || area.h <= 0)
		area = s->selmon->area;

	int panel_w = 640;
	int panel_h = 340;
	if (area.w > 40 && panel_w > area.w - 32)
		panel_w = area.w - 32;
	if (area.h > 40 && panel_h > area.h - 32)
		panel_h = area.h - 32;
	if (panel_w < 240)
		panel_w = 240;
	if (panel_h < 140)
		panel_h = 140;

	const struct tp_hw_output *output = s->selmon->output;
	const double scale = output && output->scale > 0 ? output->scale : 1.0;
	struct tam_vte_font *font = open_font(ov, scale);
	/* The bitmap font has one size, so the display enlarges it. */
	const double drawn = font ? scale : 1.0;
	panel_w = snap(panel_w, scale);
	panel_h = snap(panel_h, scale);
	struct canvas cv = {
		.w = (int)lround(panel_w * drawn),
		.h = (int)lround(panel_h * drawn),
		.scale = drawn,
		.font = font,
		.cell_w = font ? font->cell_w : 8,
		.cell_h = font ? font->cell_h : 16,
	};
	struct tp_pixel_buf *pb = pixel_buf_create(cv.w, cv.h);
	if (!pb) {
		tam_vte_font_cache_release(&ov->fonts, font);
		return;
	}
	cv.px = pb->pixels;

	/* Colors (premultiplied ARGB8888) */
	const uint32_t bg = 0xF0181A20u;
	const uint32_t hdr_bg = 0xFF21252Bu;
	const uint32_t sel_bg = 0xFF2C3646u;
	const uint32_t border =
		(st->mode == TP_CHORD_PLURIPOTENT) ? 0xFFE5C07Bu :
		(st->mode == TP_CHORD_SEQUENCE)    ? 0xFF98C379u : 0xFF56B6C2u;
	const uint32_t fg = 0xFFE6EDF3u;
	const uint32_t fg_dim = 0xFF9DA5B4u;
	const uint32_t fg_accent = border;

	fill_rect(&cv, 0, 0, panel_w, panel_h, bg);
	/* 2px border */
	fill_rect(&cv, 0, 0, panel_w, 2, border);
	fill_rect(&cv, 0, panel_h - 2, panel_w, 2, border);
	fill_rect(&cv, 0, 0, 2, panel_h, border);
	fill_rect(&cv, panel_w - 2, 0, 2, panel_h, border);

	/* Header bar */
	fill_rect(&cv, 2, 2, panel_w - 4, 34, hdr_bg);
	char header[160];
	if (st->mode == TP_CHORD_SEQUENCE) {
		if (st->seq_len > 0)
			snprintf(header, sizeof(header), "SEQUENCE: %s _", st->seq_prefix);
		else
			snprintf(header, sizeof(header), "SEQUENCE: _");
	} else if (st->mods != 0 || st->sym != TP_KEYSYM_NoSymbol) {
		char cbuf[64];
		tp_chord_format(st->mods, st->sym, cbuf, sizeof(cbuf));
		snprintf(header, sizeof(header), "CHORD: %s%s", cbuf,
				 st->sym == TP_KEYSYM_NoSymbol ? "_" : "");
	} else if (st->filter_len > 0) {
		snprintf(header, sizeof(header), "COMMAND FILTER: %s_", st->filter);
	} else if (st->mode == TP_CHORD_PLURIPOTENT) {
		snprintf(header, sizeof(header), "CHORD COMPOSER / CAPS LOCK");
	} else {
		snprintf(header, sizeof(header), "CHORD COMPOSER");
	}
	draw_text(&cv, 2, 34, 0, header, fg_accent);

	/* Command or sequence rows */
	int list_top = 44;
	int row_h = 20;
	int footer_h = 30;
	int avail_rows = (panel_h - list_top - footer_h) / row_h;
	if (avail_rows > TP_CHORD_VISIBLE_ROWS)
		avail_rows = TP_CHORD_VISIBLE_ROWS;
	if (avail_rows < 1)
		avail_rows = 1;

	if (st->mode == TP_CHORD_SEQUENCE) {
		if (st->seq_next_len == 0) {
			draw_text(&cv, list_top, row_h, 2, "(no sequences defined)", fg_dim);
		} else {
			for (int r = 0; r < avail_rows; r++) {
				size_t si = (size_t)r;
				if (si >= st->seq_next_len)
					break;
				const struct tp_chord_seq_next *sn = &st->seq_next[si];
				int ry = list_top + r * row_h;
				char label[128];
				/* The bitmap font has only ASCII, so it needs the ID. */
				if (font && sn->action_id[0] && sn->title[0])
					snprintf(label, sizeof(label), "%s", sn->title);
				else
					tp_chord_seq_next_label(sn, label, sizeof(label));
				draw_pair(&cv, ry, row_h, 12, sn->key_str, label, fg);
			}
		}
	} else if (st->filtered_len == 0) {
		const char *msg =
			(st->mods != 0 || st->sym != TP_KEYSYM_NoSymbol)
				? "(no compositor binding -- Chord key will send to app)"
				: "(no matching commands)";
		draw_text(&cv, list_top, row_h, 2, msg, fg_dim);
	} else {
		for (int r = 0; r < avail_rows; r++) {
			size_t fi = st->scroll + (size_t)r;
			if (fi >= st->filtered_len)
				break;
			const struct tp_chord_item *it = &st->items[st->filtered[fi]];
			int ry = list_top + r * row_h;
			bool is_sel = (fi == st->selected);
			if (is_sel) {
				fill_rect(&cv, 6, ry, panel_w - 12, row_h, sel_bg);
				draw_text(&cv, ry, row_h, 0, ">", fg);
			}
			draw_pair(&cv, ry, row_h, 20, it->chord_str, it->desc,
					  is_sel ? fg : fg_dim);
		}
	}

	/* Footer hint bar */
	int fy = panel_h - footer_h;
	fill_rect(&cv, 2, fy, panel_w - 4, footer_h - 2, hdr_bg);
	tp_keysym_t confirm_sym =
		st->confirm_with_secondary ? st->secondary_sym : st->chord_sym;
	char key[32];
	if (confirm_sym == TP_KEYSYM_Caps_Lock)
		snprintf(key, sizeof(key), "CapsLock");
	else if (st->confirm_with_secondary && confirm_sym == TP_KEYSYM_Alt_R)
		snprintf(key, sizeof(key), "Tap Right Alt");
	else
		tp_chord_format(0, confirm_sym, key, sizeof(key));
	char hint[128];
	if (st->mode == TP_CHORD_SEQUENCE) {
		const char *back_label = st->seq_len > 0 ? "back" : "composer";
		if (confirm_sym == TP_KEYSYM_NoSymbol)
			snprintf(hint, sizeof(hint), "Esc: cancel | Backspace: %s",
					 back_label);
		else
			snprintf(hint, sizeof(hint), "Esc/%s: cancel | Backspace: %s",
					 key, back_label);
	} else {
		const char *action = st->sym != TP_KEYSYM_NoSymbol ? "send" :
							 tp_chord_menu_ready(st) ? "run" : "cancel";
		bool untouched = st->mods == 0 && st->sym == TP_KEYSYM_NoSymbol &&
						 st->filter_len == 0 && !st->menu_navigated;
		if (confirm_sym == TP_KEYSYM_NoSymbol)
			snprintf(hint, sizeof(hint), "Use chord_cancel to close");
		else
			snprintf(hint, sizeof(hint), "%s: %s | %s", key, action,
					 st->mode == TP_CHORD_PLURIPOTENT
						 ? "Enter: seq | Mod: chord | A-Z: CAPS"
					 : st->mods != 0
						 ? "Type chord key | Mod: toggle"
					 : untouched
						 ? "Enter: seq | Up/Dn: menu | Type: filter"
						 : "Up/Dn: menu | Type: filter");
	}

	draw_text(&cv, fy, footer_h - 2, 0, hint, fg_dim);
	tam_vte_font_cache_release(&ov->fonts, font);

	tp_scene_buffer_set_buffer(ov->scene_buf, &pb->base);
	tp_hw_buffer_drop(&pb->base);
	tp_scene_buffer_set_dest_size(ov->scene_buf, panel_w, panel_h);

	const struct tp_rect *whole = &s->selmon->area;
	int px = whole->x +
		snap(area.x - whole->x + (area.w - panel_w) / 2, scale);
	int py = whole->y +
		snap(area.y - whole->y + (area.h - panel_h) / 2, scale);
	ov->box = (struct tp_rect){px, py, panel_w, panel_h};
	tp_scene_node_set_position(ov->scene_buf, px, py, NULL, NULL);
	tp_scene_node_set_enabled(ov->scene_buf, true);
}
