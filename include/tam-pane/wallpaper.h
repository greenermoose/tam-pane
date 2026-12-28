/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Built-in backdrop wallpaper: renders the subdued Large Tamlinux tree
 * (tamarack) on each enabled monitor below all windows and layer-shell
 * BACKGROUND clients.
 */
#ifndef TAM_PANE_WALLPAPER_H
#define TAM_PANE_WALLPAPER_H

#include <stdbool.h>
#include <stdint.h>

struct tam_vte_font;
struct tp_monitor;
struct tp_server;
struct tp_wallpaper;
struct tp_monitor_wallpaper;

enum {
	TP_WALLPAPER_ROWS = 6,
	TP_WALLPAPER_COLS = 8,
};

/* Subdued Tamarack green leaves and subdued warm tan trunk (ARGB8888). */
#define TP_WALLPAPER_LEAF_ARGB 0xFF364A2Au
#define TP_WALLPAPER_TRUNK_ARGB 0xFF584B3Bu

bool tp_wallpaper_init(struct tp_server *s);
void tp_wallpaper_finish(struct tp_server *s);
void tp_wallpaper_monitor_update(struct tp_monitor *m);
void tp_wallpaper_monitor_destroy(struct tp_monitor *m);
void tp_wallpaper_update_all(struct tp_server *s);

/* Pure helpers exposed for unit tests. */
int tp_wallpaper_pt_tenths(int usable_h);
const char *tp_wallpaper_line(int row);
void tp_wallpaper_render_pixels(struct tam_vte_font *font, uint32_t *pixels,
								int w, int h, int cell_w, int cell_h,
								int bitmap_scale);

#endif
