/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/lua.h"
#include "tam-pane/settings.h"
#include "tam-pane/wallpaper.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam_vte_font.h>

static int failed = 0;

#define CHECK(cond)                                                          \
	do {                                                                     \
		if (!(cond)) {                                                       \
			fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
			failed++;                                                        \
		}                                                                    \
	} while (0)

static void test_art_matches_ascii_art(void) {
	/* Verify exact 6x8 Large tree from tamlinux/ASCII-ART. */
	static const char expected[TP_WALLPAPER_ROWS][TP_WALLPAPER_COLS + 1] = {
		"   /\\   ",
		"  /\\/\\  ",
		" ///\\\\\\ ",
		"///\\/\\\\\\",
		"/  ||  \\",
		"   ||   ",
	};
	for (int r = 0; r < TP_WALLPAPER_ROWS; r++) {
		const char *line = tp_wallpaper_line(r);
		CHECK(line != NULL);
		if (line) {
			CHECK(strlen(line) == TP_WALLPAPER_COLS);
			CHECK(strcmp(line, expected[r]) == 0);
		}
	}
	CHECK(tp_wallpaper_line(-1) == NULL);
	CHECK(tp_wallpaper_line(TP_WALLPAPER_ROWS) == NULL);
}

static void test_sizing(void) {
	CHECK(tp_wallpaper_pt_tenths(0) == 240);
	CHECK(tp_wallpaper_pt_tenths(400) == 160);
	CHECK(tp_wallpaper_pt_tenths(1080) >= 200 && tp_wallpaper_pt_tenths(1080) <= 260);
	CHECK(tp_wallpaper_pt_tenths(2160) > tp_wallpaper_pt_tenths(1080));
	CHECK(tp_wallpaper_pt_tenths(8000) == 640);
}

static void check_rendered_tree(struct tam_vte_font *font, int cell_w,
								int cell_h, int bitmap_scale) {
	int w = TP_WALLPAPER_COLS * cell_w;
	int h = TP_WALLPAPER_ROWS * cell_h;
	uint32_t *px = calloc((size_t)w * (size_t)h, sizeof(uint32_t));
	CHECK(px != NULL);
	if (!px)
		return;

	tp_wallpaper_render_pixels(font, px, w, h, cell_w, cell_h, bitmap_scale);

	size_t leaf_px = 0, trunk_px = 0, corner_nonempty = 0;
	for (int y = 0; y < h; y++) {
		int row = y / cell_h;
		for (int x = 0; x < w; x++) {
			int col = x / cell_w;
			uint32_t c = px[(size_t)y * (size_t)w + (size_t)x];
			unsigned a = (c >> 24) & 0xffu;
			unsigned r = (c >> 16) & 0xffu;
			unsigned g = (c >> 8) & 0xffu;
			unsigned b = c & 0xffu;
			if (row == 0 && col == 0 && c != 0)
				corner_nonempty++;
			if (a == 0)
				continue;
			/* Premultiplied channels must never exceed alpha and must stay subdued. */
			CHECK(r <= a && g <= a && b <= a);
			CHECK(r < 128 && g < 128 && b < 128);
			if (row == 5 && (col == 3 || col == 4)) {
				if (r > g && g > b)
					trunk_px++;
			} else if (row == 0 && (col == 3 || col == 4)) {
				if (g > r && g > b)
					leaf_px++;
			}
		}
	}
	CHECK(corner_nonempty == 0);
	CHECK(leaf_px > 0);
	CHECK(trunk_px > 0);
	free(px);
}

static void test_rendering(void) {
	/* Built-in bitmap fallback. */
	check_rendered_tree(NULL, 16, 32, 2);

	/* Real monospace TrueType font when installed. */
	const char *path = tam_vte_font_find(NULL);
	if (path) {
		struct tam_vte_font font;
		char err[128] = "";
		if (tam_vte_font_open(&font, path, 22.0f, 96, err, sizeof(err)) == 0) {
			check_rendered_tree(&font, font.cell_w, font.cell_h, 1);
			tam_vte_font_close(&font);
		}
	}
}

static void test_settings_and_lua(void) {
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	CHECK(base.wallpaper_builtin == true);

	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	if (!lua)
		return;
	const char *code = "tp.config{ wallpaper_builtin = false }";
	char err[128] = "";
	CHECK(tp_lua_exec_string(lua, code, strlen(code), "wallpaper", 100000,
							 1000, &base, &out, err, sizeof(err)));
	CHECK(out.wallpaper_builtin == false);
	tp_lua_destroy(lua);
}

int main(void) {
	test_art_matches_ascii_art();
	test_sizing();
	test_rendering();
	test_settings_and_lua();
	if (failed) {
		fprintf(stderr, "test_wallpaper: %d check(s) failed\n", failed);
		return 1;
	}
	puts("test_wallpaper: ok");
	return 0;
}
