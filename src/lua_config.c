/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lua_private.h"

int32_t tp_lua_check_int(lua_State *L, int idx, const char *ctx, int32_t lo,
						 int32_t hi) {
	if (lua_type(L, idx) != LUA_TNUMBER || !lua_isinteger(L, idx))
		luaL_error(L, "%s: expected integer", ctx);
	lua_Integer v = lua_tointeger(L, idx);
	/* lua_pushfstring knows %I (lua_Integer), not %lld. */
	if (v < lo || v > hi)
		luaL_error(L, "%s: %I out of range [%d, %d]", ctx, v, (int)lo,
				   (int)hi);
	return (int32_t)v;
}

static int32_t check_int_range(lua_State *L, int idx, const char *key,
							   int32_t lo, int32_t hi) {
	char ctx[64];
	snprintf(ctx, sizeof(ctx), "tp.config.%s", key);
	return tp_lua_check_int(L, idx, ctx, lo, hi);
}

static float check_float_range(lua_State *L, int idx, const char *key,
							   float lo, float hi) {
	if (lua_type(L, idx) != LUA_TNUMBER)
		luaL_error(L, "tp.config.%s: expected number", key);
	lua_Number v = lua_tonumber(L, idx);
	if (isnan(v) || v < (lua_Number)lo || v > (lua_Number)hi) {
		/* lua_pushfstring has no precision; format the bounds here. */
		char range[64];
		snprintf(range, sizeof(range), "[%.2f, %.2f]", (double)lo, (double)hi);
		luaL_error(L, "tp.config.%s: value out of range %s", key, range);
	}
	return (float)v;
}

static bool check_bool(lua_State *L, int idx, const char *key) {
	if (lua_type(L, idx) != LUA_TBOOLEAN)
		luaL_error(L, "tp.config.%s: expected boolean", key);
	return lua_toboolean(L, idx) != 0;
}

static void check_string_buf(lua_State *L, int idx, const char *key,
							 bool allow_empty, char *dst, size_t dst_size) {
	if (lua_type(L, idx) != LUA_TSTRING)
		luaL_error(L, "tp.config.%s: expected string", key);
	size_t len = 0;
	const char *s = lua_tolstring(L, idx, &len);
	if (!allow_empty && len == 0)
		luaL_error(L, "tp.config.%s: must not be empty", key);
	if (len >= dst_size)
		luaL_error(L, "tp.config.%s: string too long (max %d bytes)", key,
				   (int)(dst_size - 1));
	memcpy(dst, s, len + 1);
}

/* Empty, a plain command name, or an absolute path. A relative path would
 * depend on the folder the compositor was started from. */
static bool is_command(const char *command) {
	return command[0] == '/' || !strchr(command, '/');
}

int tp_cfg_lua_idle_power(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging)
		return luaL_error(L, "tp.idle_power can only be called while loading config");
	luaL_checktype(L, 1, LUA_TTABLE);
	struct tp_settings *s = lua->staging;
	lua_pushnil(L);
	while (lua_next(L, 1) != 0) {
		luaL_checktype(L, -2, LUA_TSTRING);
		const char *key = lua_tostring(L, -2);
		/* wl_event_source_timer_update takes a signed int in milliseconds. */
		if (strcmp(key, "blank_after") == 0)
			s->idle_blank_after = tp_lua_check_int(L, -1, key, 0, INT_MAX / 1000);
		else if (strcmp(key, "suspend_after") == 0)
			s->idle_suspend_after = tp_lua_check_int(L, -1, key, 0, INT_MAX / 1000);
		else if (strcmp(key, "suspend_command") == 0) {
			check_string_buf(L, -1, key, true, s->idle_suspend_command,
							 sizeof(s->idle_suspend_command));
			if (!is_command(s->idle_suspend_command))
				return luaL_error(L,
								  "tp.idle_power: expected a command name or an absolute path");
		} else
			return luaL_error(L, "tp.idle_power: unknown key %s", key);
		lua_pop(L, 1);
	}
	return 0;
}

static void check_color(lua_State *L, int idx, const char *key, float dst[4]) {
	if (lua_type(L, idx) != LUA_TSTRING)
		luaL_error(L, "tp.config.%s: expected string", key);
	if (!tp_settings_parse_color(lua_tostring(L, idx), dst))
		luaL_error(L, "tp.config.%s: expected '#RRGGBB[AA]', "
					  "'0xRRGGBB[AA]', or 'none'", key);
}

int tp_cfg_lua_config(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging)
		return luaL_error(L, "tp.config can only be called while loading config");

	luaL_checktype(L, 1, LUA_TTABLE);
	struct tp_settings *s = lua->staging;

	/* Apply shorthand 'gaps' first so gap_inner / gap_outer can override it. */
	lua_getfield(L, 1, "gaps");
	if (!lua_isnil(L, -1)) {
		int32_t g = check_int_range(L, -1, "gaps", 0, 256);
		s->gap_inner = g;
		s->gap_outer = g;
	}
	lua_pop(L, 1);

	lua_pushnil(L);
	while (lua_next(L, 1) != 0) {
		if (lua_type(L, -2) != LUA_TSTRING)
			return luaL_error(L, "tp.config: keys must be strings");
		const char *key = lua_tostring(L, -2);

		if (strcmp(key, "gaps") == 0) {
			/* already handled */
		} else if (strcmp(key, "gap_inner") == 0) {
			s->gap_inner = check_int_range(L, -1, key, 0, 256);
		} else if (strcmp(key, "gap_outer") == 0) {
			s->gap_outer = check_int_range(L, -1, key, 0, 256);
		} else if (strcmp(key, "focus_follows_mouse") == 0) {
			luaL_checktype(L, -1, LUA_TBOOLEAN);
			s->focus_follows_mouse = lua_toboolean(L, -1);
		} else if (strcmp(key, "border_width") == 0) {
			s->border_width = check_int_range(L, -1, key, 0, 16);
		} else if (strcmp(key, "border_color_focused") == 0) {
			check_color(L, -1, key, s->border_color_focused);
		} else if (strcmp(key, "border_color_unfocused") == 0) {
			check_color(L, -1, key, s->border_color_unfocused);
		} else if (strcmp(key, "window_fill_color") == 0) {
			check_color(L, -1, key, s->window_fill_color);
		} else if (strcmp(key, "corner_radius") == 0) {
			s->corner_radius = check_int_range(L, -1, key, 0, 64);
		} else if (strcmp(key, "shadow_enabled") == 0) {
			s->shadow_enabled = check_bool(L, -1, key);
		} else if (strcmp(key, "shadow_radius") == 0) {
			s->shadow_radius = check_int_range(L, -1, key, 0, 128);
		} else if (strcmp(key, "shadow_offset_x") == 0) {
			s->shadow_offset_x = check_int_range(L, -1, key, -64, 64);
		} else if (strcmp(key, "shadow_offset_y") == 0) {
			s->shadow_offset_y = check_int_range(L, -1, key, -64, 64);
		} else if (strcmp(key, "shadow_color") == 0) {
			check_color(L, -1, key, s->shadow_color);
		} else if (strcmp(key, "shadow_inactive_color") == 0) {
			check_color(L, -1, key, s->shadow_inactive_color);
		} else if (strcmp(key, "blur_enabled") == 0) {
			s->blur_enabled = check_bool(L, -1, key);
		} else if (strcmp(key, "blur_radius") == 0) {
			s->blur_radius = check_int_range(L, -1, key, 0, 32);
		} else if (strcmp(key, "blur_passes") == 0) {
			s->blur_passes = check_int_range(L, -1, key, 1, 6);
		} else if (strcmp(key, "blur_panels") == 0) {
			s->blur_panels = check_bool(L, -1, key);
		} else if (strcmp(key, "animations_enabled") == 0) {
			s->animations_enabled = check_bool(L, -1, key);
		} else if (strcmp(key, "animations_on_battery") == 0) {
			s->animations_on_battery = check_bool(L, -1, key);
		} else if (strcmp(key, "animation_duration_ms") == 0) {
			s->animation_duration_ms = check_int_range(L, -1, key, 0, 1000);
		} else if (strcmp(key, "animation_curve") == 0) {
			if (lua_type(L, -1) != LUA_TSTRING)
				return luaL_error(L, "tp.config.animation_curve: expected string");
			int curve = 0;
			if (!tp_visuals_parse_curve(lua_tostring(L, -1), &curve))
				return luaL_error(
					L, "tp.config.animation_curve: expected 'ease_out', "
					   "'ease_in_out', or 'linear'");
			s->animation_curve = curve;
		} else if (strcmp(key, "launch_message_after_ms") == 0) {
			s->launch_message_after_ms = check_int_range(L, -1, key, 0, 60000);
		} else if (strcmp(key, "launch_follow_workspace") == 0) {
			s->launch_follow_workspace = check_bool(L, -1, key);
		} else if (strcmp(key, "swallow") == 0) {
			s->swallow = check_bool(L, -1, key);
		} else if (strcmp(key, "locker") == 0) {
			check_string_buf(L, -1, key, true, s->locker, sizeof(s->locker));
			if (!is_command(s->locker))
				return luaL_error(L,
								  "tp.config.locker: expected a command name or an absolute path");
		} else if (strcmp(key, "split_ratio") == 0) {
			s->split_ratio = check_float_range(L, -1, key, 0.05f, 0.95f);
		} else if (strcmp(key, "width_bias") == 0) {
			s->width_bias = check_float_range(L, -1, key, 0.1f, 10.0f);
		} else if (strcmp(key, "preserve_split") == 0) {
			s->preserve_split = check_bool(L, -1, key);
		} else if (strcmp(key, "smart_split") == 0) {
			s->smart_split = check_bool(L, -1, key);
		} else if (strcmp(key, "proportional_split") == 0) {
			s->proportional_split = check_bool(L, -1, key);
		} else if (strcmp(key, "layout") == 0) {
			if (lua_type(L, -1) != LUA_TSTRING)
				return luaL_error(L, "tp.config.layout: expected string");
			enum tp_layout_kind kind;
			if (!tp_layout_kind_from_name(lua_tostring(L, -1), &kind))
				return luaL_error(
					L, "tp.config.layout: expected 'dwindle', 'master', "
					   "'scroller', or 'monocle'");
			s->layout = (int)kind;
		} else if (strcmp(key, "master_ratio") == 0) {
			s->master_ratio = check_float_range(L, -1, key, 0.10f, 0.90f);
		} else if (strcmp(key, "master_count") == 0) {
			s->master_count = check_int_range(L, -1, key, 1, 8);
		} else if (strcmp(key, "scroller_width") == 0) {
			s->scroller_width = check_float_range(L, -1, key, 0.15f, 1.0f);
		} else if (strcmp(key, "resize_step") == 0) {
			s->resize_step = check_int_range(L, -1, key, 1, 500);
		} else if (strcmp(key, "terminal") == 0) {
			check_string_buf(L, -1, key, false, s->terminal,
							 sizeof(s->terminal));
		} else if (strcmp(key, "cursor_theme") == 0) {
			check_string_buf(L, -1, key, true, s->cursor_theme,
							 sizeof(s->cursor_theme));
		} else if (strcmp(key, "cursor_size") == 0) {
			s->cursor_size = (uint32_t)check_int_range(L, -1, key, 1, 256);
		} else if (strcmp(key, "repeat_rate") == 0) {
			s->repeat_rate = check_int_range(L, -1, key, 1, 200);
		} else if (strcmp(key, "repeat_delay") == 0) {
			s->repeat_delay = check_int_range(L, -1, key, 1, 5000);
		} else if (strcmp(key, "kb_layout") == 0) {
			check_string_buf(L, -1, key, true, s->kb_layout,
							 sizeof(s->kb_layout));
		} else if (strcmp(key, "kb_variant") == 0) {
			check_string_buf(L, -1, key, true, s->kb_variant,
							 sizeof(s->kb_variant));
		} else if (strcmp(key, "kb_model") == 0) {
			check_string_buf(L, -1, key, true, s->kb_model,
							 sizeof(s->kb_model));
		} else if (strcmp(key, "kb_options") == 0) {
			check_string_buf(L, -1, key, true, s->kb_options,
							 sizeof(s->kb_options));
		} else if (strcmp(key, "kb_rules") == 0) {
			check_string_buf(L, -1, key, true, s->kb_rules,
							 sizeof(s->kb_rules));
		} else if (strcmp(key, "numlock_by_default") == 0) {
			s->numlock_by_default = check_bool(L, -1, key);
		} else if (strcmp(key, "natural_scroll") == 0) {
			s->natural_scroll = check_bool(L, -1, key);
		} else if (strcmp(key, "scroll_factor") == 0) {
			s->scroll_factor = check_float_range(L, -1, key, 0.05f, 10.0f);
		} else if (strcmp(key, "chord_enabled") == 0) {
			s->chord_enabled = check_bool(L, -1, key);
		} else if (strcmp(key, "chord_overlay_builtin") == 0) {
			s->chord_overlay_builtin = check_bool(L, -1, key);
		} else if (strcmp(key, "wallpaper_builtin") == 0) {
			s->wallpaper_builtin = check_bool(L, -1, key);
		} else if (strcmp(key, "chord_key") == 0) {
			check_string_buf(L, -1, key, false, s->chord_key,
							 sizeof(s->chord_key));
		} else if (strcmp(key, "chord_secondary_key") == 0) {
			check_string_buf(L, -1, key, false, s->chord_secondary_key,
							 sizeof(s->chord_secondary_key));
		} else if (strcmp(key, "chord_cancel_key") == 0) {
			check_string_buf(L, -1, key, false, s->chord_cancel_key,
							 sizeof(s->chord_cancel_key));
		} else {
			tam_log_warn("lua: unknown setting '%s' ignored", key);
		}

		lua_pop(L, 1); /* pop value, keep key for lua_next */
	}

	return 0;
}

enum { POSITION_LIMIT = 32768 };

static bool parse_component(const char **text, int min, int max, int32_t *out) {
	char *end;
	errno = 0;
	long value = strtol(*text, &end, 10);
	if (end == *text || errno == ERANGE || value < min || value > max)
		return false;
	*text = end;
	*out = (int32_t)value;
	return true;
}

static bool parse_position(const char *s, struct tp_monitor_config *cfg) {
	if (!parse_component(&s, -POSITION_LIMIT, POSITION_LIMIT, &cfg->pos_x) ||
		(*s != 'x' && *s != ','))
		return false;
	s++;
	return parse_component(&s, -POSITION_LIMIT, POSITION_LIMIT, &cfg->pos_y) && !*s;
}

static bool parse_mode_string(const char *str, struct tp_monitor_config *cfg) {
	if (!str || !*str)
		return false;
	if (strcmp(str, "preferred") == 0) {
		cfg->has_mode = true;
		cfg->mode_preferred = true;
		return true;
	}
	if (!parse_component(&str, 1, INT32_MAX, &cfg->mode_w) || *str != 'x')
		return false;
	str++;
	if (!parse_component(&str, 1, INT32_MAX, &cfg->mode_h))
		return false;
	if (*str) {
		if (*str++ != '@')
			return false;
		char *end;
		double hz = strtod(str, &end);
		if (*end || !(hz > 0 && hz <= 1000))
			return false;
		cfg->mode_refresh_mhz = (int32_t)(hz * 1000.0 + 0.5);
	}
	cfg->has_mode = true;
	return true;
}

int tp_cfg_lua_monitor(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_monitors)
		return luaL_error(L, "tp.monitor can only be called while loading config");
	luaL_checktype(L, 1, LUA_TTABLE);

	struct tp_monitor_config cfg = {0};
	bool has_output = false;

	lua_pushnil(L);
	while (lua_next(L, 1) != 0) {
		if (lua_type(L, -2) != LUA_TSTRING)
			return luaL_error(L, "tp.monitor: keys must be strings");
		if (lua_type(L, -1) == LUA_TSTRING && lua_rawlen(L, -1) != strlen(lua_tostring(L, -1)))
			return luaL_error(L, "tp.monitor: embedded NUL in value");
		const char *key = lua_tostring(L, -2);
		if (strcmp(key, "output") == 0) {
			check_string_buf(L, -1, "tp.monitor.output", true, cfg.output,
							 sizeof(cfg.output));
			has_output = true;
		} else if (strcmp(key, "mode") == 0) {
			if (lua_type(L, -1) != LUA_TSTRING)
				return luaL_error(L, "tp.monitor.mode: expected string");
			if (!parse_mode_string(lua_tostring(L, -1), &cfg))
				return luaL_error(
					L, "tp.monitor.mode: expected 'preferred' or 'WxH[@Hz]'");
		} else if (strcmp(key, "position") == 0) {
			if (lua_type(L, -1) == LUA_TSTRING) {
				const char *ps = lua_tostring(L, -1);
				if (strcmp(ps, "auto") == 0) {
					cfg.has_pos = true;
					cfg.pos_auto = true;
				} else {
					if (!parse_position(ps, &cfg))
						return luaL_error(L, "tp.monitor.position: expected XxY or X,Y in [-32768, 32768]");
					cfg.has_pos = true;
				}
			} else if (lua_type(L, -1) == LUA_TTABLE) {
				lua_getfield(L, -1, "x");
				if (lua_isnil(L, -1)) {
					lua_pop(L, 1);
					lua_geti(L, -1, 1);
				}
				int32_t x = tp_lua_check_int(L, -1, "tp.monitor.position.x",
											 -POSITION_LIMIT, POSITION_LIMIT);
				lua_pop(L, 1);
				lua_getfield(L, -1, "y");
				if (lua_isnil(L, -1)) {
					lua_pop(L, 1);
					lua_geti(L, -1, 2);
				}
				int32_t y = tp_lua_check_int(L, -1, "tp.monitor.position.y",
											 -POSITION_LIMIT, POSITION_LIMIT);
				lua_pop(L, 1);
				cfg.has_pos = true;
				cfg.pos_auto = false;
				cfg.pos_x = x;
				cfg.pos_y = y;
			} else {
				return luaL_error(
					L, "tp.monitor.position: expected string or table");
			}
		} else if (strcmp(key, "scale") == 0) {
			if (lua_type(L, -1) == LUA_TSTRING &&
				strcmp(lua_tostring(L, -1), "auto") == 0) {
				cfg.has_scale = false;
			} else {
				cfg.scale = check_float_range(L, -1, "tp.monitor.scale", 0.5f,
											  8.0f);
				cfg.has_scale = true;
			}
		} else if (strcmp(key, "transform") == 0) {
			cfg.transform =
				check_int_range(L, -1, "tp.monitor.transform", 0, 7);
			cfg.has_transform = true;
		} else if (strcmp(key, "enabled") == 0) {
			cfg.enabled = check_bool(L, -1, "tp.monitor.enabled");
			cfg.has_enabled = true;
		} else if (strcmp(key, "disabled") == 0) {
			cfg.enabled = !check_bool(L, -1, "tp.monitor.disabled");
			cfg.has_enabled = true;
		} else {
			tam_log_warn("tp.monitor: unknown key '%s' ignored", key);
		}
		lua_pop(L, 1);
	}
	if (!has_output)
		return luaL_error(L, "tp.monitor: 'output' is required");
	if (!tp_cfg_monitor_list_set(&lua->staged_monitors, &cfg))
		return luaL_error(L, "tp.monitor: out of memory");
	return 0;
}

int tp_cfg_lua_clear_monitors(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_monitors)
		return luaL_error(
			L, "tp.clear_monitors can only be called while loading config");
	tp_cfg_monitor_list_clear(&lua->staged_monitors);
	return 0;
}
