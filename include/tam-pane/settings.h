/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Settings: compiled-in defaults overlaid by ~/.config/tam-pane/init.lua
 * (plans/P2-lua.md). Everything a user may change lives here, in one
 * small value struct, rather than in a table of thousands of options.
 */
#ifndef TAM_PANE_SETTINGS_H
#define TAM_PANE_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	TP_SETTINGS_TERMINAL_MAX = 256,
	TP_SETTINGS_CURSOR_THEME_MAX = 128,
	TP_SETTINGS_KEY_MAX = 64,
	TP_SETTINGS_XKB_MAX = 64,
	TP_SETTINGS_XKB_OPTS_MAX = 256,
};

enum tp_anim_curve {
	TP_ANIM_CURVE_EASE_OUT = 0,
	TP_ANIM_CURVE_EASE_IN_OUT = 1,
	TP_ANIM_CURVE_LINEAR = 2,
};

struct tp_settings {
	int32_t gap_inner;	 /* pixels between tiled windows */
	int32_t gap_outer;	 /* pixels between windows and the monitor edge */
	int32_t border_width;
	float border_color_focused[4];   /* premultiplied RGBA; alpha 0 = disabled */
	float border_color_unfocused[4]; /* premultiplied RGBA; alpha 0 = disabled */
	/* Empty-content fill while a new window waits for its app buffer
	 * (chrome-first show). Default dark grey when unset. */
	float window_fill_color[4];
	int32_t corner_radius;           /* 0..64 logical px; 0 = sharp (plain scene) */
	bool shadow_enabled;             /* false = off (plain scene) */
	int32_t shadow_radius;           /* 0..128 logical px */
	int32_t shadow_offset_x;         /* -64..64 logical px */
	int32_t shadow_offset_y;         /* -64..64 logical px */
	float shadow_color[4];           /* premultiplied RGBA for focused shadow */
	float shadow_inactive_color[4];  /* premultiplied RGBA for unfocused shadow */
	bool blur_enabled;               /* false = off (plain scene) */
	int32_t blur_radius;             /* 0..32 logical px */
	int32_t blur_passes;             /* 1..6 Dual-Kawase iterations */
	bool blur_panels;                /* true = blur transparent layer-shell panels */
	bool animations_enabled;         /* false = off (plain scene) */
	bool animations_on_battery;      /* false = suppressed on battery power */
	int32_t animation_duration_ms;   /* 0..1000 ms; 0 = disabled */
	int animation_curve;             /* enum tp_anim_curve */
	bool focus_follows_mouse;
	bool swallow; /* replace tam-last with tiled child windows */
	char locker[TP_SETTINGS_TERMINAL_MAX];
	int32_t idle_blank_after, idle_suspend_after; /* seconds */
	char idle_suspend_command[TP_SETTINGS_TERMINAL_MAX];
	float split_ratio;	 /* first child's share for a new split */
	float width_bias;	 /* dwindle: side by side when w > h * width_bias */
	bool preserve_split;	 /* dwindle: keep each split's first orientation */
	bool smart_split;		 /* dwindle: pointer direction picks the edge */
	bool proportional_split; /* dwindle: keep same-direction runs proportional */
	int layout;				 /* default enum tp_layout_kind for new tag slots */
	float master_ratio;		 /* master-stack: initial master pane fraction */
	int master_count;		 /* master-stack: initial master window count */
	float scroller_width;	 /* scroller: default column width fraction */
	int32_t resize_step;	 /* pixels per keyboard resize step */
	char terminal[TP_SETTINGS_TERMINAL_MAX];
	char cursor_theme[TP_SETTINGS_CURSOR_THEME_MAX]; /* empty: XCURSOR_THEME */
	uint32_t cursor_size;
	int32_t repeat_rate;  /* keys per second */
	int32_t repeat_delay; /* milliseconds */
	char kb_layout[TP_SETTINGS_XKB_MAX];
	char kb_variant[TP_SETTINGS_XKB_MAX];
	char kb_model[TP_SETTINGS_XKB_MAX];
	char kb_options[TP_SETTINGS_XKB_OPTS_MAX];
	char kb_rules[TP_SETTINGS_XKB_MAX];
	bool numlock_by_default;
	bool natural_scroll;
	float scroll_factor;
	bool chord_enabled;
	bool chord_overlay_builtin;
	bool wallpaper_builtin;
	/* How long a program may take to open its window before its frame says
	 * that it is starting; 0 = always say so. */
	int32_t launch_message_after_ms;
	/* When a launch specifies a workspace tag, switch view to that tag. */
	bool launch_follow_workspace;
	char chord_key[TP_SETTINGS_KEY_MAX];
	char chord_secondary_key[TP_SETTINGS_KEY_MAX];
	char chord_cancel_key[TP_SETTINGS_KEY_MAX];
};

void tp_settings_defaults(struct tp_settings *s);

/*
 * Parse a color string ("#RRGGBB", "#RRGGBBAA", "0xRRGGBB", "0xRRGGBBAA",
 * "none", or "") into premultiplied float RGBA [0..1] for wlroots scene rects.
 * Returns false on invalid syntax.
 */
bool tp_settings_parse_color(const char *str, float out[4]);

static inline const char *tp_settings_cursor_theme(const struct tp_settings *s) {
	return s->cursor_theme[0] ? s->cursor_theme : NULL;
}

#endif
