/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_keys(struct input_run *run) {
	if (!ih_client_connect(&run->client, run->server.socket)) {
		fprintf(stderr, "headless input: cannot connect test client\n");
		return false;
	}
	for (unsigned int i = 0; i < 1000 && !ih_globals_ready(&run->client); i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(ih_globals_ready(&run->client));
	if (!ih_globals_ready(&run->client) || create_shm_buffer(&run->client) < 0) return false;
	/* presentation-time is offered (B6). Without it GTK 4 times frames
	 * from the output's refresh, and a nested output's refresh is 0:
	 * GTK divides by it and crashes. Before 0.1.14 it was missing. */
	CHECK(run->client.has_presentation);
	configure_window(&run->client, &run->client.windows[0], "input-one");
	for (unsigned int i = 0; i < 1000 && !run->client.windows[0].configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.windows[0].configured);
	if (!run->client.windows[0].configured) return false;
	for (unsigned int i = 0; i < 1000 && tp_list_empty(&run->server.clients); i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(!tp_list_empty(&run->server.clients));
	CHECK(run->client.windows[0].width > 0 && run->client.windows[0].height > 0);
	struct tp_client *split_target = tp_focused(&run->server);
	if (!split_target) return false;

	/* Surface protocol delivery: enter, preferred scale, and frame-done.
	 * Under TAM_PANE_NODES=tam scene_node owns these; under wlr,
	 * wlr_scene_surface does. Enter must land on enable/arrange (0.7.35),
	 * not only after the first present — otherwise clients like Chromium
	 * paint at scale 1 then resize. */
	{
		CHECK(tp_client_wire_surface(split_target) != NULL);
		struct tp_monitor *mon = run->server.selmon;
		CHECK(mon && mon->output);
		tp_arrange_flush(&run->server);
		for (unsigned int i = 0; i < 20 && run->client.windows[0].surface_enters == 0;
			i++) {
			if (!iht_pump(&run->client, &run->server))
				return false;
		}
		CHECK(run->client.windows[0].surface_enters >= 1);
		/* preferred_buffer_scale needs wl_compositor v6; this client binds
		 * at most v4, so scale is delivered only via fractional-scale. */

		int frames_before = ih_client_frame_done_count();
		ih_client_window_request_frame(&run->client.windows[0]);
		for (unsigned int i = 0; i < 60 && ih_client_frame_done_count() == frames_before; i++) {
			tp_hw_output_send_frame(mon->output);
			if (!iht_pump(&run->client, &run->server))
				return false;
		}
		CHECK(ih_client_frame_done_count() > frames_before);
	}
	tp_arrange_flush(&run->server);
	struct tp_rect target_box = split_target->geom;
	CHECK(target_box.w > target_box.h);
	CHECK(tp_cursor_warp(run->server.cursor, &run->pointer.base,
		target_box.x + target_box.w / 2.0 - 8.0,
		target_box.y + target_box.h / 2.0));

	/* The test xdg-surface configure handler attaches its first buffer. */
	configure_window(&run->client, &run->client.windows[1], "input-two");
	for (unsigned int i = 0; i < 1000 && !run->client.windows[1].configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.windows[1].configured);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 2; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	CHECK(run->client.windows[1].width > 0 && run->client.windows[1].height > 0);

	/* The two tiles now stand tall. Split the new right-hand tile from
	 * just above its midpoint, where the next window should land below. */
	tp_arrange_flush(&run->server);
	struct tp_client *right_tile = tp_focused(&run->server);
	if (!right_tile || right_tile == split_target) return false;
	CHECK(right_tile->geom.x > split_target->geom.x);
	target_box = right_tile->geom;
	CHECK(target_box.h > target_box.w);
	CHECK(tp_cursor_warp(run->server.cursor, &run->pointer.base,
		target_box.x + target_box.w / 2.0,
		target_box.y + target_box.h / 2.0 - 8.0));
	configure_window(&run->client, &run->client.windows[2], "split-below-center");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	tp_arrange_flush(&run->server);
	struct tp_client *bottom_tile = tp_focused(&run->server);
	if (!bottom_tile || bottom_tile == right_tile) return false;
	CHECK(bottom_tile->geom.x == right_tile->geom.x &&
		bottom_tile->geom.y > right_tile->geom.y);
	destroy_window(&run->client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	tp_focus(&run->server, right_tile);

	/* Meta+j cycles focus. The binding's J press and release must both stay
	 * inside the compositor, while the ordinary X pair reaches the client. */
	iht_send_key(&run->keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 10);
	iht_send_key(&run->keyboard, 36, WL_KEYBOARD_KEY_STATE_PRESSED, 11);
	iht_send_key(&run->keyboard, 36, WL_KEYBOARD_KEY_STATE_RELEASED, 12);
	iht_send_key(&run->keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.keyboard_focus == run->client.windows[0].surface);
	CHECK(run->client.key_events == 2);
	CHECK(run->client.keys[0] == 125 &&
		run->client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(run->client.keys[1] == 125 &&
		run->client.key_states[1] == WL_KEYBOARD_KEY_STATE_RELEASED);
	iht_send_key(&run->keyboard, 45, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	iht_send_key(&run->keyboard, 45, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 4);
	CHECK(run->client.keys[2] == 45 &&
		run->client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(run->client.keys[3] == 45 &&
		run->client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);

	/* CapsLock pairs disappear from client input; focus change clears
	 * pluripotent back to idle (KB12/KB13), so the next key types normally. */
	run->client.key_events = 0;
	run->client.seen_locked = 0;
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	tp_focus(&run->server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.keyboard_focus == run->client.windows[1].surface);
	CHECK(!run->client.caps_on_enter && !(run->client.seen_locked & TP_HW_MODIFIER_CAPS));
	CHECK(run->server.chord.mode == TP_CHORD_IDLE);
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 34);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 35);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 2 && run->client.keys[0] == KEY_A);
	CHECK(run->client.key_mods[0] == 0 && !(run->client.seen_locked & TP_HW_MODIFIER_CAPS));

	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 36);
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 37);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 38);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 39);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 41);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 0);
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 42);
	iht_send_key(&run->keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 44);
	iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 45);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 6);
	CHECK(run->client.keys[0] == KEY_LEFTMETA && run->client.keys[3] == KEY_LEFTMETA);
	CHECK(run->client.keys[1] == KEY_A && run->client.keys[2] == KEY_A);
	CHECK(run->client.key_mods[1] == TP_HW_MODIFIER_LOGO);
	CHECK(run->client.keys[4] == KEY_A && run->client.key_mods[4] == 0);
	CHECK(!(run->client.seen_locked & TP_HW_MODIFIER_CAPS));
	tp_focus(&run->server, split_target);

	/* Dispatch a terminal paste while the physical macro modifiers are
	 * still held. The synthetic key and real releases must stay distinct. */
	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 22);
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 23);
	CHECK(tp_keyboard_send_key(&run->server, TP_MOD_CTRL | TP_MOD_SHIFT, 0x76));
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 4);
	CHECK(run->client.keys[2] == KEY_V &&
		run->client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(run->client.keys[3] == KEY_V &&
		run->client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);
	CHECK(run->client.key_mods[2] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));
	CHECK(run->client.key_mods[3] == run->client.key_mods[2]);
	CHECK(run->client.depressed == (TP_HW_MODIFIER_LOGO | TP_HW_MODIFIER_ALT));
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 24);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 25);
	iht_send_key(&run->keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_PRESSED, 26);
	iht_send_key(&run->keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_RELEASED, 27);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 8 && run->client.depressed == 0);
	CHECK(run->client.keys[6] == KEY_X && run->client.key_mods[6] == 0);

	/* Macro-style release bindings keep the whole physical key pair and
	 * send exactly one paste pair, regardless of modifier release order. */
	const char macro_binds[] =
		"tp.bind('Meta+Alt+slash', tp.dsp.send_key('Ctrl+Shift+v'), { release = true })\n"
		"tp.bind('F9', function() tp.spawn('dictation-start') end)\n"
		"tp.bind('F9', function() tp.spawn('dictation-stop') end, { release = true })";
	CHECK(tp_lua_exec_string(run->server.lua, macro_binds, sizeof(macro_binds) - 1,
							 "macro-binds", 100000, 100, &run->server.settings,
							 &run->server.settings, NULL, 0));
	for (int modifiers_first = 0; modifiers_first < 2; modifiers_first++) {
		run->client.key_events = 0;
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 60);
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 61);
		iht_send_key(&run->keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 62);
		CHECK(iht_key_consumed(&run->server, KEY_SLASH));
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(run->client.key_events == 2);
		if (modifiers_first) {
			tp_focus(&run->server, right_tile);
			for (unsigned int i = 0; i < 10; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(run->client.keyboard_focus == run->client.windows[1].surface);
			CHECK(!run->client.slash_on_enter);
		} else {
			iht_send_key(&run->keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 63);
		}
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 64);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 65);
		if (modifiers_first)
			iht_send_key(&run->keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 66);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		/* Focus moved before the key-up: nothing is pasted elsewhere. */
		if (modifiers_first) {
			CHECK(run->client.key_events == 4 && run->client.depressed == 0);
			CHECK(!iht_key_consumed(&run->server, KEY_SLASH));
			continue;
		}
		int paste = 2;
		CHECK(run->client.key_events == 6 && run->client.depressed == 0);
		CHECK(run->client.keys[paste] == KEY_V &&
			  run->client.key_states[paste] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(run->client.keys[paste + 1] == KEY_V &&
			  run->client.key_states[paste + 1] == WL_KEYBOARD_KEY_STATE_RELEASED);
		CHECK(run->client.key_mods[paste] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));
		CHECK(!iht_key_consumed(&run->server, KEY_SLASH));
	}
	tp_focus(&run->server, split_target);

	/* Terminal-aware Meta+v using tp.focused_window(): sends Ctrl+Shift+v
	 * when focused on tam-last and Ctrl+v when focused on chromium. */
	const char clip_binds[] =
		"tp.bind('Meta+v', function()\n"
		"  local w = tp.focused_window()\n"
		"  if w and w.app_id == 'tam-last' then\n"
		"    tp.dsp.send_key('Ctrl+Shift+v')()\n"
		"  else\n"
		"    tp.dsp.send_key('Ctrl+v')()\n"
		"  end\n"
		"end)\n";
	CHECK(tp_lua_exec_string(run->server.lua, clip_binds, sizeof(clip_binds) - 1,
							 "clip-binds", 100000, 100, &run->server.settings,
							 &run->server.settings, NULL, 0));
	ih_client_toplevel_set_app_id(run->client.windows[0].toplevel, "tam-last");
	ih_client_toplevel_set_app_id(run->client.windows[1].toplevel, "chromium");
	ih_client_flush(&run->client);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Focus tam-last -> Meta+v synthesizes Ctrl+Shift+v. */
	tp_focus(&run->server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 100);
	iht_send_key(&run->keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	iht_send_key(&run->keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 102);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 103);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events >= 3);
	CHECK(run->client.keys[1] == KEY_V &&
		  run->client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  run->client.key_mods[1] == (TP_HW_MODIFIER_CTRL | TP_HW_MODIFIER_SHIFT));

	/* Focus chromium -> Meta+v synthesizes Ctrl+v. */
	tp_focus(&run->server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 104);
	iht_send_key(&run->keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 105);
	iht_send_key(&run->keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 106);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 107);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events >= 3);
	CHECK(run->client.keys[1] == KEY_V &&
		  run->client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  run->client.key_mods[1] == TP_HW_MODIFIER_CTRL);

	ih_client_toplevel_set_app_id(run->client.windows[0].toplevel, "tam-pane-test");
	ih_client_toplevel_set_app_id(run->client.windows[1].toplevel, "tam-pane-test");
	ih_client_flush(&run->client);
	const char restore_meta_v[] = "tp.bind('Meta+v', tp.dsp.toggle_float())\n";
	CHECK(tp_lua_exec_string(run->server.lua, restore_meta_v,
							 sizeof(restore_meta_v) - 1, "restore-meta-v",
							 100000, 100, &run->server.settings, &run->server.settings,
							 NULL, 0));
	tp_focus(&run->server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Both plain slash and slash pressed before the modifiers pass through. */
	for (int late_modifiers = 0; late_modifiers < 2; late_modifiers++) {
		run->client.key_events = 0;
		iht_send_key(&run->keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 67);
		if (late_modifiers) {
			iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 68);
			iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 69);
		}
		iht_send_key(&run->keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 70);
		if (late_modifiers) {
			iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 71);
			iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 72);
		}
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		int release = late_modifiers ? 3 : 1;
		CHECK(run->client.key_events == (late_modifiers ? 6u : 2u));
		CHECK(run->client.keys[0] == KEY_SLASH &&
			  run->client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(run->client.keys[release] == KEY_SLASH &&
			  run->client.key_states[release] == WL_KEYBOARD_KEY_STATE_RELEASED);
	}

	tp_lua_set_spawn_fn(run->server.lua, iht_record_hook_spawn);
	iht_hook_event_count = 0;
	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 73);
	CHECK(iht_hook_event_count == 1 && iht_has_hook_event("dictation-start"));
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 74);
	CHECK(iht_hook_event_count == 2 && iht_has_hook_event("dictation-stop"));
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events == 0);

	/* KB03: one release binding and one code:N binding, each run once by the
	 * held chord, the built chord and the menu. code:57 is KEY_N. */
	const char route_binds[] =
		"tp.bind('Meta+m', function() tp.spawn('route-release') end,"
		" { release = true, desc = 'qqrel' })\n"
		"tp.bind('Meta+code:57', function() tp.spawn('route-code') end,"
		" { desc = 'qqcode' })";
	CHECK(tp_lua_exec_string(run->server.lua, route_binds, sizeof(route_binds) - 1,
							 "route-binds", 100000, 100, &run->server.settings,
							 &run->server.settings, NULL, 0));
	static const struct {
		uint32_t key;
		const char *event;
		uint32_t filter[5];
	} routes[] = {
		{KEY_M, "route-release", {KEY_Q, KEY_Q, KEY_R, KEY_E, KEY_L}},
		{KEY_N, "route-code", {KEY_Q, KEY_Q, KEY_C, KEY_O, KEY_D}},
	};
	for (size_t r = 0; r < 2; r++) {
		iht_hook_event_count = 0;
		iht_chord(&run->keyboard, routes[r].key, false, false);
		CHECK(iht_hook_event_count == 1 && iht_has_hook_event(routes[r].event));

		iht_hook_event_count = 0;
		iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
		iht_tap_key(&run->keyboard, KEY_LEFTMETA);
		iht_tap_key(&run->keyboard, routes[r].key);
		iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
		CHECK(iht_hook_event_count == 1 && iht_has_hook_event(routes[r].event));

		iht_hook_event_count = 0;
		iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
		iht_tap_key(&run->keyboard, KEY_LEFTSHIFT);
		iht_tap_key(&run->keyboard, KEY_LEFTSHIFT);
		for (size_t k = 0; k < 5; k++)
			iht_tap_key(&run->keyboard, routes[r].filter[k]);
		iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
		CHECK(iht_hook_event_count == 1 && iht_has_hook_event(routes[r].event));
		CHECK(!tp_chord_is_composing(&run->server.chord));
	}

	/* A lone release binding is dropped when focus moves before the key-up. */
	iht_hook_event_count = 0;
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 75);
	iht_send_key(&run->keyboard, KEY_M, WL_KEYBOARD_KEY_STATE_PRESSED, 76);
	tp_focus(&run->server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	iht_send_key(&run->keyboard, KEY_M, WL_KEYBOARD_KEY_STATE_RELEASED, 77);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 78);
	CHECK(iht_hook_event_count == 0 && !iht_key_consumed(&run->server, KEY_M));

	/* A press and release pair still finishes, or dictation would stay on. */
	iht_hook_event_count = 0;
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 79);
	tp_focus(&run->server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 80);
	CHECK(iht_hook_event_count == 2 && iht_has_hook_event("dictation-stop"));

	/* An unbound built chord reaches the application with balanced events. */
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	run->client.key_events = 0;
	iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
	iht_tap_key(&run->keyboard, KEY_LEFTMETA);
	iht_tap_key(&run->keyboard, KEY_B);
	iht_tap_key(&run->keyboard, KEY_CAPSLOCK);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.key_events >= 2 && run->client.key_events % 2 == 0);
	CHECK(run->client.depressed == 0);

	return true;
}
