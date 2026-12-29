/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/chord_overlay.h"
#include "tam-pane/chord.h"
#include "tam-pane/monitor.h"
#include "tam-pane/panel_draw.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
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

/* Two columns, the second moved right when the first is long. */
static void draw_pair(struct tp_canvas *cv, int y, int h, int width,
					  const char *key, const char *text, uint32_t argb) {
	int col = tp_canvas_text(cv, y, h, 2, key, argb) + 1;
	tp_canvas_text(cv, y, h, col < 3 + width ? 3 + width : col, text, argb);
}

/* The monospace font at this scale, kept for the next time. */
static struct tam_vte_font *open_font(struct tp_chord_overlay *ov,
									  double scale) {
	char err[256] = "";
	struct tam_vte_font *font =
		tp_canvas_font(&ov->fonts, TEXT_PT_TENTHS, scale, err, sizeof(err));
	if (!font && !ov->warned) {
		ov->warned = true;
		tam_log_warn("composer: %s; using the built-in font", err);
	}
	return font;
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
	panel_w = tp_canvas_snap(panel_w, scale);
	panel_h = tp_canvas_snap(panel_h, scale);
	struct tp_canvas cv;
	struct tp_hw_buffer *pb = tp_canvas_create(&cv, panel_w, panel_h, scale, font);
	if (!pb) {
		tam_vte_font_cache_release(&ov->fonts, font);
		return;
	}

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

	tp_canvas_fill(&cv, 0, 0, panel_w, panel_h, bg);
	/* 2px border */
	tp_canvas_fill(&cv, 0, 0, panel_w, 2, border);
	tp_canvas_fill(&cv, 0, panel_h - 2, panel_w, 2, border);
	tp_canvas_fill(&cv, 0, 0, 2, panel_h, border);
	tp_canvas_fill(&cv, panel_w - 2, 0, 2, panel_h, border);

	/* Header bar */
	tp_canvas_fill(&cv, 2, 2, panel_w - 4, 34, hdr_bg);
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
	tp_canvas_text(&cv, 2, 34, 0, header, fg_accent);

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
			tp_canvas_text(&cv, list_top, row_h, 2, "(no sequences defined)", fg_dim);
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
		tp_canvas_text(&cv, list_top, row_h, 2, msg, fg_dim);
	} else {
		for (int r = 0; r < avail_rows; r++) {
			size_t fi = st->scroll + (size_t)r;
			if (fi >= st->filtered_len)
				break;
			const struct tp_chord_item *it = &st->items[st->filtered[fi]];
			int ry = list_top + r * row_h;
			bool is_sel = (fi == st->selected);
			if (is_sel) {
				tp_canvas_fill(&cv, 6, ry, panel_w - 12, row_h, sel_bg);
				tp_canvas_text(&cv, ry, row_h, 0, ">", fg);
			}
			draw_pair(&cv, ry, row_h, 20, it->chord_str, it->desc,
					  is_sel ? fg : fg_dim);
		}
	}

	/* Footer hint bar */
	int fy = panel_h - footer_h;
	tp_canvas_fill(&cv, 2, fy, panel_w - 4, footer_h - 2, hdr_bg);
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

	tp_canvas_text(&cv, fy, footer_h - 2, 0, hint, fg_dim);
	tam_vte_font_cache_release(&ov->fonts, font);

	tp_scene_buffer_set_buffer(ov->scene_buf, pb);
	tp_hw_buffer_drop(pb);
	tp_scene_buffer_set_dest_size(ov->scene_buf, panel_w, panel_h);

	const struct tp_rect *whole = &s->selmon->area;
	int px = whole->x +
		tp_canvas_snap(area.x - whole->x + (area.w - panel_w) / 2, scale);
	int py = whole->y +
		tp_canvas_snap(area.y - whole->y + (area.h - panel_h) / 2, scale);
	ov->box = (struct tp_rect){px, py, panel_w, panel_h};
	tp_scene_node_set_position(ov->scene_buf, px, py, NULL, NULL);
	tp_scene_node_set_enabled(ov->scene_buf, true);
}
