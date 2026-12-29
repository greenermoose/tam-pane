/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_lua_private.h"

static void monitor_bounds(void) {
	struct tp_lua *lua = tp_lua_create();
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	const struct { const char *field; bool valid; } cases[] = {
		{"position='-32768x32768'", true}, {"position='32768,-32768'", true},
		{"position={-32768,32768}", true}, {"position={x=32768,y=-32768}", true},
		{"position='-32769x0'", false}, {"position='0,32769'", false},
		{"position={0,-32769}", false}, {"position={x=32769,y=0}", false},
		{"position='0x0junk'", false}, {"position='0x0\\0junk'", false},
		{"mode='4294967297x1080'", false}, {"mode='800x600@nan'", false},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char text[128], err[256];
		snprintf(text, sizeof(text), "tp.monitor{output='DP-1',%s}", cases[i].field);
		CHECK(tp_lua_exec_string(lua, text, strlen(text), "monitor bounds",
			TP_LUA_CONFIG_MAX_INSTRUCTIONS, TP_LUA_CONFIG_TIMEOUT_MS,
			&base, &out, err, sizeof(err)) == cases[i].valid);
	}
	tp_lua_destroy(lua);
}

void lt_test_controls_0_2_8(void) {
	monitor_bounds();
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	/* XKB + pointer settings, tp.monitor, code:N, release, mouse_bind, send_key, capture, focus dir */
	const char *cfg =
		"assert(type(tp.home) == 'string')\n"
		"assert(type(tp.config_dir) == 'string')\n"
		"tp.config{\n"
		"  kb_layout = 'us,dk',\n"
		"  kb_options = 'compose:ralt',\n"
		"  numlock_by_default = true,\n"
		"  natural_scroll = true,\n"
		"  scroll_factor = 1.5,\n"
		"}\n"
		"tp.monitor{ output = 'DP-2', mode = '1920x1080@60', position = {0, 288}, scale = 1.25, transform = 0 }\n"
		"tp.monitor{ output = '', mode = 'preferred', position = 'auto', scale = 1.0 }\n"
		"tp.bind('Meta+code:10', tp.dsp.tag('view', 1), { desc = 'Tag 1' })\n"
		"tp.bind('F9', tp.dsp.spawn('voxtype record stop'), { release = true, desc = 'Stop' })\n"
		"tp.bind('Meta+Left', tp.dsp.focus('left'))\n"
		"tp.bind('Meta+v', tp.dsp.send_key('Ctrl+v'))\n"
		"tp.bind('Print', tp.dsp.capture('grim /tmp/x.png'))\n"
		"tp.mouse_bind('Meta+mouse:273', tp.dsp.spawn('tam-menu toggle start'))\n"
		"tp.mouse_bind('Meta+Alt+mouse:273', tp.dsp.mouse_resize())\n"
		"tp.mouse_bind('Meta+mouse_up', tp.dsp.tag('back'))\n";

	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "controls_0_2_8",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(strcmp(out.kb_layout, "us,dk") == 0);
	CHECK(strcmp(out.kb_options, "compose:ralt") == 0);
	CHECK(out.numlock_by_default == true);
	CHECK(out.natural_scroll == true);
	CHECK(out.scroll_factor > 1.49f && out.scroll_factor < 1.51f);
	CHECK(tp_lua_monitor_count(lua) == 2);

	struct tp_monitor_config mc = {0};
	CHECK(tp_lua_monitor_rule(lua, "DP-2", &mc));
	CHECK(mc.has_mode && mc.mode_w == 1920 && mc.mode_h == 1080 &&
		  mc.mode_refresh_mhz == 60000);
	CHECK(mc.has_pos && !mc.pos_auto && mc.pos_x == 0 && mc.pos_y == 288);
	CHECK(mc.has_scale && mc.scale > 1.24f && mc.scale < 1.26f);

	/* Wildcard fallback */
	CHECK(tp_lua_monitor_rule(lua, "HDMI-A-9", &mc));
	CHECK(mc.mode_preferred && mc.pos_auto);

	/* Keycode, release, directional focus, send_key, capture */
	lt_action_count = 0;
	CHECK(tp_lua_handle_key_ex(lua, TP_MOD_META, TAM_KEYSYM_NO_SYMBOL, 10, false,
							   false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_TAG_VIEW &&
		  lt_last_action.tag == 1);
	CHECK(!tp_lua_handle_key_ex(lua, 0, TAM_KEYSYM_F9, 75, false, false));
	CHECK(tp_lua_handle_key_ex(lua, 0, TAM_KEYSYM_F9, 75, true, false));
	CHECK(lt_action_count == 2 && lt_last_action.kind == TP_ACT_SPAWN);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_Left, false));
	CHECK(lt_action_count == 3 && lt_last_action.kind == TP_ACT_FOCUS_DIR &&
		  lt_last_action.dir == TP_DIR_LEFT);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_action_count == 4 && lt_last_action.kind == TP_ACT_SEND_KEY &&
		  lt_last_action.mods == TP_MOD_CTRL && lt_last_action.sym == 'v');
	CHECK(tp_lua_handle_key(lua, 0, TAM_KEYSYM_Print, false));
	CHECK(lt_action_count == 5 && lt_last_action.kind == TP_ACT_CAPTURE);

	/* Mouse bindings */
	struct tp_action grab = {0};
	CHECK(tp_lua_handle_mouse(lua, TP_MOD_META, 273, false, &grab));
	CHECK(lt_action_count == 6 && lt_last_action.kind == TP_ACT_SPAWN);
	CHECK(tp_lua_handle_mouse(lua, TP_MOD_META | TP_MOD_ALT, 273, false,
							  &grab));
	CHECK(grab.kind == TP_ACT_MOUSE_RESIZE);
	CHECK(tp_lua_handle_mouse(lua, TP_MOD_META, TP_MOUSE_WHEEL_UP, false,
							  &grab));
	CHECK(lt_action_count == 7 && lt_last_action.kind == TP_ACT_TAG_BACK);

	/* tp.include optional missing + real include + atomic rollback on error */
	char dir_tmpl[] = "/tmp/tam-pane-inc-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL);
	char inc_path[256], bad_path[256];
	snprintf(inc_path, sizeof(inc_path), "%s/override.lua", dir);
	snprintf(bad_path, sizeof(bad_path), "%s/bad.lua", dir);
	FILE *f = fopen(inc_path, "w");
	CHECK(f != NULL);
	fputs("tp.config{ gaps = 14 }\n", f);
	fclose(f);
	f = fopen(bad_path, "w");
	CHECK(f != NULL);
	fputs("error('boom inside include')\n", f);
	fclose(f);

	char inc_cfg[512];
	snprintf(inc_cfg, sizeof(inc_cfg),
			 "assert(tp.include('%s/missing.lua', true) == false)\n"
			 "assert(tp.include('%s', true) == true)\n",
			 dir, inc_path);
	CHECK(tp_lua_exec_string(lua, inc_cfg, strlen(inc_cfg), "inc_ok",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(out.gap_inner == 14 && out.gap_outer == 14);

	snprintf(inc_cfg, sizeof(inc_cfg),
			 "tp.config{ gaps = 20 }\ntp.include('%s')\n", bad_path);
	CHECK(!tp_lua_exec_string(lua, inc_cfg, strlen(inc_cfg), "inc_bad",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(out.gap_inner == 14); /* rolled back */

	unlink(inc_path);
	unlink(bad_path);
	rmdir(dir);
	tp_lua_destroy(lua);
}

void lt_test_gamma_freeze_and_lock_events_0_2_16(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	lt_last_action = (struct tp_action){0};
	lt_action_count = 0;
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	const char *cfg =
		"tp.bind('Meta+Shift+G', tp.dsp.gamma(4000))\n"
		"tp.bind('Meta+Shift+H', tp.dsp.gamma('reset'))\n"
		"tp.bind('Meta+Shift+Z', tp.dsp.freeze('on'))\n"
		"tp.bind('Meta+Shift+X', tp.dsp.freeze('off'))\n"
		"tp.on('session.lock', function(ev) assert(ev.locked == true) end)\n"
		"tp.on('session.unlock', function(ev) assert(ev.locked == false) end)\n"
		"tp.on('gamma.change', function(ev)\n"
		"  assert(ev.temperature == 4000 and ev.enabled == true)\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "test_0_2_16",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'g', false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_GAMMA &&
		  lt_last_action.gamma_temp == 4000);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'h', false));
	CHECK(lt_action_count == 2 && lt_last_action.kind == TP_ACT_GAMMA &&
		  lt_last_action.gamma_temp == 6500);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'z', false));
	CHECK(lt_action_count == 3 && lt_last_action.kind == TP_ACT_FREEZE &&
		  lt_last_action.dir == 1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'x', false));
	CHECK(lt_action_count == 4 && lt_last_action.kind == TP_ACT_FREEZE &&
		  lt_last_action.dir == 0);

	CHECK(tp_lua_has_hooks(lua, TP_EVENT_SESSION_LOCK));
	CHECK(tp_lua_has_hooks(lua, TP_EVENT_SESSION_UNLOCK));
	CHECK(tp_lua_has_hooks(lua, TP_EVENT_GAMMA_CHANGE));

	struct tp_event ev = {.kind = TP_EVENT_SESSION_LOCK};
	ev.session_lock.locked = true;
	tp_lua_emit_event(lua, &ev);
	ev = (struct tp_event){.kind = TP_EVENT_SESSION_UNLOCK};
	ev.session_lock.locked = false;
	tp_lua_emit_event(lua, &ev);
	ev = (struct tp_event){.kind = TP_EVENT_GAMMA_CHANGE};
	ev.gamma.temperature = 4000;
	ev.gamma.enabled = true;
	tp_lua_emit_event(lua, &ev);

	const char *bad_gamma = "tp.bind('Meta+g', tp.dsp.gamma(100))\n";
	CHECK(!tp_lua_exec_string(lua, bad_gamma, strlen(bad_gamma), "bad_gamma",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	const char *bad_freeze = "tp.bind('Meta+z', tp.dsp.freeze('maybe'))\n";
	CHECK(!tp_lua_exec_string(lua, bad_freeze, strlen(bad_freeze), "bad_freeze",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));

	tp_lua_destroy(lua);
}

void lt_test_controls_and_borders_0_2_17(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	CHECK(base.border_color_focused[1] == 1.0f &&
		  base.border_color_focused[3] == 1.0f);
	CHECK(base.border_color_unfocused[3] == 0.0f);
	CHECK(base.window_fill_color[0] > 0.11f &&
		  base.window_fill_color[0] < 0.13f &&
		  base.window_fill_color[3] == 1.0f);

	const char *cfg =
		"tp.config({\n"
		"  border_width = 3,\n"
		"  border_color_focused = '#ff8000',\n"
		"  border_color_unfocused = '#4080c080',\n"
		"  window_fill_color = '#1a1a2e',\n"
		"})\n"
		"tp.bind('Meta+Shift+1', tp.dsp.monitor('disable', 'eDP-1'))\n"
		"tp.bind('Meta+Shift+2', tp.dsp.monitor('enable', 'eDP-1'))\n"
		"tp.bind('Meta+Shift+3', tp.dsp.pin())\n"
		"tp.bind('Meta+Shift+4', tp.dsp.pin('on'))\n"
		"tp.bind('Meta+Shift+5', tp.dsp.center())\n"
		"tp.bind('Meta+Shift+6', tp.dsp.raise())\n";
	char err[256] = {0};
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "cfg_0_2_17",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(out.border_width == 3);
	CHECK(out.border_color_focused[0] > 0.99f &&
		  out.border_color_focused[1] > 0.49f &&
		  out.border_color_focused[1] < 0.51f &&
		  out.border_color_focused[2] == 0.0f &&
		  out.border_color_focused[3] == 1.0f);
	/* #4080c080 -> alpha ~ 128/255 = 0.502, premultiplied blue ~ 0.753*0.502 */
	CHECK(out.border_color_unfocused[3] > 0.49f &&
		  out.border_color_unfocused[3] < 0.51f);
	CHECK(out.border_color_unfocused[2] > 0.36f &&
		  out.border_color_unfocused[2] < 0.39f);
	CHECK(out.window_fill_color[0] > 0.09f &&
		  out.window_fill_color[0] < 0.11f &&
		  out.window_fill_color[2] > 0.17f &&
		  out.window_fill_color[2] < 0.19f &&
		  out.window_fill_color[3] == 1.0f);

	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '1', false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_MONITOR_ENABLE &&
		  lt_last_action.dir == 0 && strcmp(lt_last_action.cmd, "eDP-1") == 0);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '2', false));
	CHECK(lt_action_count == 2 && lt_last_action.kind == TP_ACT_MONITOR_ENABLE &&
		  lt_last_action.dir == 1 && strcmp(lt_last_action.cmd, "eDP-1") == 0);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '3', false));
	CHECK(lt_action_count == 3 && lt_last_action.kind == TP_ACT_PIN &&
		  lt_last_action.dir == -1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '4', false));
	CHECK(lt_action_count == 4 && lt_last_action.kind == TP_ACT_PIN &&
		  lt_last_action.dir == 1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '5', false));
	CHECK(lt_action_count == 5 && lt_last_action.kind == TP_ACT_CENTER);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '6', false));
	CHECK(lt_action_count == 6 && lt_last_action.kind == TP_ACT_RAISE);

	const char *cfg_none =
		"tp.config({ border_color_focused = '0x00ff00ff', "
		"border_color_unfocused = 'none' })\n";
	CHECK(tp_lua_exec_string(lua, cfg_none, strlen(cfg_none), "cfg_none",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(out.border_color_focused[1] == 1.0f &&
		  out.border_color_unfocused[3] == 0.0f);

	const char *bad_col = "tp.config({ border_color_focused = '#12345' })\n";
	CHECK(!tp_lua_exec_string(lua, bad_col, strlen(bad_col), "bad_col",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	const char *bad_pin = "tp.bind('Meta+p', tp.dsp.pin('maybe'))\n";
	CHECK(!tp_lua_exec_string(lua, bad_pin, strlen(bad_pin), "bad_pin",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));

	tp_lua_destroy(lua);
}

void lt_test_r1_17_pattern_and_utf8_0_3_0(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	/* Malformed patterns after the first item must be rejected at load time. */
	static const char *const bad_patterns[] = {
		"foo[bar",
		"abc)",
		"abc(def",
		"abc%b",
		"abc%b(",
		"abc%f",
		"abc%fx",
		"abc%",
		"abc%1",
		"abc%0",
		"[a-%",
		"()foo%2",
		"((a)%1)",
		"foo[]",
	};
	for (size_t i = 0; i < sizeof(bad_patterns) / sizeof(bad_patterns[0]); i++) {
		char src[256];
		snprintf(src, sizeof(src),
				 "tp.rule({ match = { app_id = \"%s\" }, floating = true })\n",
				 bad_patterns[i]);
		err[0] = '\0';
		CHECK(!tp_lua_exec_string(lua, src, strlen(src), "bad_pat",
								  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* Valid complex patterns must still be accepted. */
	const char *good_src =
		"tp.rule({ match = { app_id = '^foot$' }, tag = 1 })\n"
		"tp.rule({ match = { app_id = 'foo[a-z]+' }, tag = 2 })\n"
		"tp.rule({ match = { app_id = '(foo)%1' }, tag = 3 })\n"
		"tp.rule({ match = { app_id = '%b()' }, tag = 4 })\n"
		"tp.rule({ match = { app_id = '%f[%a]foo' }, tag = 5 })\n"
		"tp.rule({ match = { app_id = '[]a]' }, tag = 6 })\n"
		"tp.rule({ match = { app_id = '[^]a]' }, tag = 7 })\n"
		"tp.rule({ match = { title = '^a.*\xe3\x81\x82$' }, floating = true })\n";
	err[0] = '\0';
	CHECK(tp_lua_exec_string(lua, good_src, strlen(good_src), "good_pats",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	/* UTF-8-safe subject truncation: 'a' + 86 * 3-byte 'あ' = 259 bytes.
	 * Byte 256 falls mid-codepoint; safe truncation backs up to 253 bytes
	 * (complete UTF-8), so '^a(あ)+$' still matches cleanly. */
	char utf8_title[300];
	size_t pos = 0;
	utf8_title[pos++] = 'a';
	for (int i = 0; i < 86; i++) {
		utf8_title[pos++] = (char)0xe3;
		utf8_title[pos++] = (char)0x81;
		utf8_title[pos++] = (char)0x82;
	}
	utf8_title[pos] = '\0';
	struct tp_rule_result res = {0};
	CHECK(tp_lua_eval_rules(lua, "none", utf8_title, &res));
	CHECK(res.matched && res.has_floating && res.floating);

	tp_lua_destroy(lua);
}

void lt_test_visuals_config_0_4_0(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	/* Defaults: all visual effects off. */
	CHECK(base.corner_radius == 0);
	CHECK(!base.shadow_enabled);
	CHECK(base.shadow_radius == 16);
	CHECK(base.shadow_offset_x == 0);
	CHECK(base.shadow_offset_y == 4);
	CHECK(!base.blur_enabled);
	CHECK(base.blur_radius == 8);
	CHECK(base.blur_passes == 2);
	CHECK(base.blur_panels);
	CHECK(!base.animations_enabled);
	CHECK(!base.animations_on_battery);
	CHECK(base.animation_duration_ms == 180);
	CHECK(base.animation_curve == TP_ANIM_CURVE_EASE_OUT);

	/* Valid visual settings. */
	const char *good =
		"tp.config({\n"
		"  corner_radius = 12,\n"
		"  shadow_enabled = true,\n"
		"  shadow_radius = 24,\n"
		"  shadow_offset_x = -4,\n"
		"  shadow_offset_y = 8,\n"
		"  shadow_color = '#00000080',\n"
		"  shadow_inactive_color = 'none',\n"
		"  blur_enabled = true,\n"
		"  blur_radius = 12,\n"
		"  blur_passes = 3,\n"
		"  blur_panels = false,\n"
		"  animations_enabled = true,\n"
		"  animations_on_battery = true,\n"
		"  animation_duration_ms = 240,\n"
		"  animation_curve = 'ease_in_out',\n"
		"})\n";
	CHECK(tp_lua_exec_string(lua, good, strlen(good), "visuals_good",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(out.corner_radius == 12);
	CHECK(out.shadow_enabled);
	CHECK(out.shadow_radius == 24);
	CHECK(out.shadow_offset_x == -4);
	CHECK(out.shadow_offset_y == 8);
	CHECK(out.shadow_color[3] > 0.49f && out.shadow_color[3] < 0.51f);
	CHECK(out.shadow_inactive_color[3] == 0.0f);
	CHECK(out.blur_enabled);
	CHECK(out.blur_radius == 12);
	CHECK(out.blur_passes == 3);
	CHECK(!out.blur_panels);
	CHECK(out.animations_enabled);
	CHECK(out.animations_on_battery);
	CHECK(out.animation_duration_ms == 240);
	CHECK(out.animation_curve == TP_ANIM_CURVE_EASE_IN_OUT);

	/* Out-of-range and invalid-type rejections. */
	const char *bad[] = {
		"tp.config({ corner_radius = -1 })\n",
		"tp.config({ corner_radius = 65 })\n",
		"tp.config({ shadow_enabled = 'yes' })\n",
		"tp.config({ shadow_radius = 129 })\n",
		"tp.config({ shadow_offset_x = 65 })\n",
		"tp.config({ shadow_offset_y = -65 })\n",
		"tp.config({ shadow_color = 'notacolor' })\n",
		"tp.config({ shadow_inactive_color = 123 })\n",
		"tp.config({ blur_enabled = 1 })\n",
		"tp.config({ blur_radius = -1 })\n",
		"tp.config({ blur_radius = 33 })\n",
		"tp.config({ blur_passes = 0 })\n",
		"tp.config({ blur_passes = 7 })\n",
		"tp.config({ blur_panels = 'no' })\n",
		"tp.config({ animations_enabled = 'yes' })\n",
		"tp.config({ animations_on_battery = 1 })\n",
		"tp.config({ animation_duration_ms = -1 })\n",
		"tp.config({ animation_duration_ms = 1001 })\n",
		"tp.config({ animation_duration_ms = 12.5 })\n",
		"tp.config({ animation_curve = 'bounce' })\n",
		"tp.config({ animation_curve = 42 })\n",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		err[0] = '\0';
		CHECK(!tp_lua_exec_string(lua, bad[i], strlen(bad[i]), "visuals_bad",
								  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
		CHECK(err[0] != '\0');
	}

	tp_lua_destroy(lua);
}

static struct tp_lua_window_info mock_focused_info;
static bool mock_has_focused = false;

static bool mock_focused_fn(struct tp_lua_window_info *out, void *userdata) {
	(void)userdata;
	if (!mock_has_focused || !out)
		return false;
	*out = mock_focused_info;
	return true;
}

void lt_test_focused_window(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	lt_last_action = (struct tp_action){0};
	lt_action_count = 0;
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);
	tp_lua_set_focused_fn(lua, mock_focused_fn, NULL);

	const char *cfg =
		"tp.bind('Meta+v', function()\n"
		"  local w = tp.focused_window()\n"
		"  if w and w.app_id == 'tam-last' then\n"
		"    tp.dsp.send_key('Ctrl+Shift+v')()\n"
		"  else\n"
		"    tp.dsp.send_key('Ctrl+v')()\n"
		"  end\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "focused_win",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	/* Unfocused -> nil -> Ctrl+v. */
	mock_has_focused = false;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_SEND_KEY &&
		  lt_last_action.mods == TP_MOD_CTRL && lt_last_action.sym == 'v');

	/* Focused on tam-last -> Ctrl+Shift+v. */
	mock_has_focused = true;
	snprintf(mock_focused_info.app_id, sizeof(mock_focused_info.app_id),
			 "tam-last");
	snprintf(mock_focused_info.title, sizeof(mock_focused_info.title),
			 "tam-clam");
	mock_focused_info.floating = false;
	mock_focused_info.fullscreen = false;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_action_count == 2 && lt_last_action.kind == TP_ACT_SEND_KEY &&
		  lt_last_action.mods == (TP_MOD_CTRL | TP_MOD_SHIFT) &&
		  lt_last_action.sym == 'v');

	/* Focused on chromium -> Ctrl+v. */
	snprintf(mock_focused_info.app_id, sizeof(mock_focused_info.app_id),
			 "chromium");
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_action_count == 3 && lt_last_action.kind == TP_ACT_SEND_KEY &&
		  lt_last_action.mods == TP_MOD_CTRL && lt_last_action.sym == 'v');

	/* Reload preserves focused_fn callback. */
	char dir_tmpl[] = "/tmp/tam-pane-foc-XXXXXX";
	char *dir = mkdtemp(dir_tmpl);
	CHECK(dir != NULL);
	char path[256];
	snprintf(path, sizeof(path), "%s/init.lua", dir);
	FILE *f = fopen(path, "w");
	CHECK(f != NULL);
	fputs(cfg, f);
	fclose(f);

	snprintf(mock_focused_info.app_id, sizeof(mock_focused_info.app_id),
			 "tam-last");
	CHECK(tp_lua_reload_file(&lua, path, &out, err, sizeof(err)));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_action_count == 4 && lt_last_action.kind == TP_ACT_SEND_KEY &&
		  lt_last_action.mods == (TP_MOD_CTRL | TP_MOD_SHIFT) &&
		  lt_last_action.sym == 'v');

	unlink(path);
	rmdir(dir);
	tp_lua_destroy(lua);
}
