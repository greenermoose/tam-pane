/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_hooks(struct input_run *run) {
	/*
	 * Lua 0.1.0 + 0.1.1 integration: load a real init.lua setting custom gaps,
	 * custom bindings, unbinding a default, and plain Lua callbacks (including
	 * a runaway callback guarded by the watchdog); then verify a runaway
	 * init.lua rolls back both settings and bindings atomically.
	 */
	CHECK(run->server.lua != NULL);
	CHECK(mkdtemp(run->lua_dir) != NULL);
	snprintf(run->lua_cfg, sizeof(run->lua_cfg), "%s/init.lua", run->lua_dir);
	FILE *lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_inner = 20, gap_outer = 30 }\n"
			  "tp.unbind('Meta+v')\n"
			  "tp.bind('Meta+q', function() tp.dsp.toggle_float()() end)\n"
			  "tp.bind('Meta+b', function() while true do end end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	CHECK(run->server.settings.gap_inner == 20);
	CHECK(run->server.settings.gap_outer == 30);
	tp_arrange(run->c1->mon);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.x == run->c1->mon->usable.x + 30);
	CHECK(run->c1->geom.y == run->c1->mon->usable.y + 30);
	CHECK(run->c1->geom.w == run->c1->mon->usable.w - 60);
	CHECK(run->c1->geom.h == run->c1->mon->usable.h - 60);

	/* Meta+v was unbound so it no longer toggles floating; Meta+q callback
	 * invokes tp.dsp.toggle_float()() and does toggle floating. */
	tp_focus(&run->server, run->c1);
	CHECK(!run->c1->floating);
	iht_chord(&run->keyboard, KEY_V, false, false);
	CHECK(!run->c1->floating);
	iht_chord(&run->keyboard, KEY_Q, false, false);
	CHECK(run->c1->floating);
	/* Runaway Lua callback on Meta+b is cut off cleanly; compositor stays live. */
	iht_chord(&run->keyboard, KEY_B, false, false);
	iht_chord(&run->keyboard, KEY_Q, false, false);
	CHECK(!run->c1->floating);

	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 99 }\n"
			  "tp.clear_binds()\n"
			  "while true do end\n",
			  lf);
		fclose(lf);
	}
	CHECK(!tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
							&run->server.settings));
	CHECK(run->server.settings.gap_outer == 30);
	/* Bindings rolled back too: Meta+q still toggles floating. */
	iht_chord(&run->keyboard, KEY_Q, false, false);
	CHECK(run->c1->floating);

	/*
	 * Lua 0.1.2 integration: deferred event hooks for window.open,
	 * window.close, window.focus, tag.change, monitor.add, monitor.remove,
	 * dispatcher invocation from a hook, and runaway hook watchdog cutoff.
	 */
	tp_lua_set_spawn_fn(run->server.lua, iht_record_hook_spawn);
	iht_hook_event_count = 0;
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('window.open', function(ev)\n"
			  "  tp.spawn('open:' .. ev.app_id .. ':' .. ev.title .. ':' .. ev.monitor)\n"
			  "  if ev.title == 'auto-float' then tp.dsp.toggle_float()() end\n"
			  "end)\n"
			  "tp.on('window.close', function(ev)\n"
			  "  tp.spawn('close:' .. ev.title)\n"
			  "end)\n"
			  "tp.on('window.focus', function(ev)\n"
			  "  tp.spawn('focus:' .. tostring(ev.focused) .. ':' .. ev.title)\n"
			  "end)\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  tp.spawn(string.format('tag:%s:%d->%d:%d', ev.monitor, ev.prev_tags, ev.tags, ev.tag))\n"
			  "end)\n"
			  "tp.on('monitor.add', function(ev)\n"
			  "  tp.spawn(string.format('madd:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n"
			  "tp.on('monitor.remove', function(ev)\n"
			  "  tp.spawn(string.format('mrem:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));

	/* Open a window titled 'auto-float': deferred window.open fires before
	 * window.focus and safely toggles floating via tp.dsp.toggle_float()(). */
	struct test_window hook_win;
	configure_window(&run->client, &hook_win, "auto-float");
	for (unsigned int i = 0; i < 100 && !hook_win.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	int idx_open = iht_find_hook_event("open:tam-pane-test:auto-float:");
	int idx_focus = iht_find_hook_event("focus:true:auto-float");
	CHECK(idx_open >= 0);
	CHECK(idx_focus > idx_open);
	struct tp_client *hook_c = tp_focused(&run->server);
	CHECK(hook_c != NULL && hook_c->floating);

	/* Tag change fires tag.change and focus clear (empty tag 5), then
	 * Meta+Tab returns to previous tag and restores focus. */
	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_5, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	int idx_tag = iht_find_hook_event("tag:");
	int idx_unfocus = iht_find_hook_event("focus:false:");
	CHECK(idx_tag >= 0);
	CHECK(idx_unfocus > idx_tag);
	CHECK(iht_has_hook_event("tag:") && strstr(iht_hook_events[idx_tag], ":5") != NULL);

	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_TAB, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("tag:"));
	CHECK(iht_has_hook_event("focus:true:auto-float"));

	/* Closing hook_win fires window.close before window.focus. */
	iht_hook_event_count = 0;
	destroy_window(&hook_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	int idx_close = iht_find_hook_event("close:auto-float");
	CHECK(idx_close >= 0);

	/* Adding and removing a headless output fires monitor.add / monitor.remove. */
	iht_hook_event_count = 0;
	struct tp_hw_output *o4 = tp_headless_add_output(run->headless, 640, 480);
	CHECK(o4 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("madd:HEADLESS-4:640x480"));

	/* A window tiled on a removed monitor stays in its kept layout until
	 * it closes; closing it drops it there too, so the kept layout never
	 * holds a freed window. */
	struct tp_monitor *m4 = o4->data;
	struct tp_monitor *keep_selmon = run->server.selmon;
	struct tp_client *keep_focus = tp_focused(&run->server);
	tp_monitor_focus(&run->server, m4);
	struct test_window parked_win;
	CHECK(tp_desktop_select(m4, 9, false));
	configure_window(&run->client, &parked_win, "parked-tile");
	for (unsigned int i = 0; i < 100 && !parked_win.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *parked_c = tp_focused(&run->server);
	CHECK(parked_c != NULL && parked_c->mon == m4 && !parked_c->floating);
	CHECK(tp_layout_contains(tp_monitor_layout(m4), parked_c));

	iht_hook_event_count = 0;
	tp_hw_output_destroy(o4);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("mrem:HEADLESS-4:640x480"));
	struct tp_parked_monitor *p4 = tp_monitor_parked_find(&run->server, "HEADLESS-4");
	CHECK(p4 != NULL);
	bool p4_held = false;
	for (unsigned int i = 0; p4 && i < TP_TAG_SLOTS; i++)
		p4_held |= tp_layout_contains(&p4->layouts[i], parked_c);
	CHECK(p4_held);
	destroy_window(&parked_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	p4 = tp_monitor_parked_find(&run->server, "HEADLESS-4");
	CHECK(p4 != NULL);
	if (p4)
		CHECK(tp_layout_count(&p4->layouts[9]) == 0);
	tp_monitor_focus(&run->server, keep_selmon);
	if (keep_focus)
		tp_focus(&run->server, keep_focus);
	iht_hook_event_count = 0;

	/* Runaway while true do end in a hook is cut off by the watchdog and the
	 * compositor keeps handling subsequent input. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('tag.change', function() while true do end end)\n"
			  "tp.on('tag.change', function() tp.spawn('after-watchdog') end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("after-watchdog"));
	CHECK(tp_tagview_current(&run->server.selmon->view) == tp_tag_mask(4));

	/* A hook whose action emits its own event again (tag.change switching
	 * tags) must not hang the event loop: the cascade is cut after
	 * TP_EVENT_CASCADE_MAX rounds and the compositor keeps handling input. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("local n = 0\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  n = n + 1\n"
			  "  tp.spawn('loop:' .. n)\n"
			  "  tp.dsp.tag('view', ev.tag == 6 and 7 or 6)()\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	iht_hook_event_count = 0;
	signal(SIGALRM, iht_on_hang_alarm);
	alarm(10);
	iht_chord(&run->keyboard, KEY_6, false, false);
	for (unsigned int i = 0; i < 200; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	alarm(0);
	CHECK(iht_has_hook_event("loop:1"));
	CHECK(iht_hook_event_count >= 2);
	CHECK(iht_hook_event_count <= TP_EVENT_CASCADE_MAX + 1);
	CHECK(run->server.events.len == 0);
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- no hooks\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	iht_chord(&run->keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_tagview_current(&run->server.selmon->view) == tp_tag_mask(4));

	/*
	 * Lua window rules (0.1.3): floating/size/position, tag routing without
	 * stealing focus, multi-tag, multi-monitor, unknown-monitor fallback,
	 * and window.open observing rule-applied state.
	 */
	iht_chord(&run->keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_tagview_current(&run->server.selmon->view) == tp_tag_mask(1));

	struct tp_hw_output *o5 = tp_headless_add_output(run->headless, 800, 600);
	CHECK(o5 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	run->mon_primary = run->server.selmon;
	struct tp_monitor *mon_second = tp_monitor_by_name(&run->server, "HEADLESS-5");
	CHECK(run->mon_primary != NULL && mon_second != NULL && run->mon_primary != mon_second);

	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.rule{\n"
			  "  match = { app_id = '^rule%-float$' },\n"
			  "  floating = true,\n"
			  "  size = { 500, 320 },\n"
			  "  position = { 40, 50 },\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { title = '^RuleTag2$' },\n"
			  "  tag = 2,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-multi$' },\n"
			  "  tags = { 1, 3 },\n"
			  "  floating = false,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-mon2$' },\n"
			  "  monitor = 'HEADLESS-5',\n"
			  "  floating = true,\n"
			  "  size = { 300, 200 },\n"
			  "  position = 'center',\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-badmon$' },\n"
			  "  monitor = 'NO-SUCH-MON',\n"
			  "  floating = true,\n"
			  "}\n"
			  "tp.on('window.open', function(ev)\n"
			  "  tp.spawn(string.format('ropen:%s:%s:%d:%s:%dx%d+%d+%d',\n"
			  "    ev.app_id, ev.monitor, ev.tag, tostring(ev.floating),\n"
			  "    ev.w, ev.h, ev.x, ev.y))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	CHECK(tp_lua_rule_count(run->server.lua) == 5);

	/* 1) Floating + size + position rule on primary monitor. */
	iht_hook_event_count = 0;
	struct test_window rw_float;
	configure_window_app(&run->client, &rw_float, "rule-float", "FloatWin");
	for (unsigned int i = 0; i < 100 && !rw_float.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *c_float = tp_focused(&run->server);
	CHECK(c_float != NULL && c_float->floating);
	CHECK(c_float->geom.w == 500 && c_float->geom.h == 320);
	CHECK(c_float->geom.x == run->mon_primary->usable.x + 40);
	CHECK(c_float->geom.y == run->mon_primary->usable.y + 50);
	char expected_ropen[128];
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-float:%s:1:true:500x320+%d+%d",
			 run->mon_primary->output->name,
			 run->mon_primary->usable.x + 40, run->mon_primary->usable.y + 50);
	CHECK(iht_has_hook_event(expected_ropen));

	/* 2) Title rule routes window to tag 2 without stealing focus on tag 1. */
	struct test_window rw_tag2;
	configure_window_app(&run->client, &rw_tag2, "tam-pane-test", "RuleTag2");
	for (unsigned int i = 0; i < 100 && !rw_tag2.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_focused(&run->server) == c_float);
	iht_chord(&run->keyboard, KEY_2, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *c_tag2 = tp_focused(&run->server);
	CHECK(c_tag2 != NULL && c_tag2 != c_float);
	CHECK(c_tag2->tags == tp_tag_mask(2) && tp_client_visible(c_tag2));
	iht_chord(&run->keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* 3) Multi-tag rule { 1, 3 } with floating = false. */
	struct test_window rw_multi;
	configure_window_app(&run->client, &rw_multi, "rule-multi", "Multi");
	for (unsigned int i = 0; i < 100 && !rw_multi.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *c_multi = tp_focused(&run->server);
	CHECK(c_multi != NULL && !c_multi->floating);
	CHECK(c_multi->tags == (tp_tag_mask(1) | tp_tag_mask(3)));

	/* 4) Monitor rule places centered floating window on HEADLESS-5 without
	 * stealing focus from run->mon_primary. */
	iht_hook_event_count = 0;
	struct test_window rw_mon2;
	configure_window_app(&run->client, &rw_mon2, "rule-mon2", "Mon2");
	for (unsigned int i = 0; i < 100 && !rw_mon2.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->server.selmon == run->mon_primary);
	CHECK(tp_focused(&run->server) == c_multi);
	int32_t exp_cx = mon_second->usable.x + (mon_second->usable.w - 300) / 2;
	int32_t exp_cy = mon_second->usable.y + (mon_second->usable.h - 200) / 2;
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-mon2:HEADLESS-5:1:true:300x200+%d+%d", exp_cx, exp_cy);
	CHECK(iht_has_hook_event(expected_ropen));

	/* 5) Unknown monitor falls back to active monitor while applying other fields. */
	struct test_window rw_badmon;
	configure_window_app(&run->client, &rw_badmon, "rule-badmon", "BadMon");
	for (unsigned int i = 0; i < 100 && !rw_badmon.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *c_badmon = tp_focused(&run->server);
	CHECK(c_badmon != NULL && c_badmon->mon == run->mon_primary && c_badmon->floating);

	destroy_window(&rw_badmon);
	destroy_window(&rw_mon2);
	destroy_window(&rw_multi);
	destroy_window(&rw_tag2);
	destroy_window(&rw_float);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* ---- 0.1.4 Live configuration reload ---- */
	tp_server_set_config_path(&run->server, run->lua_cfg);

	CHECK(tp_desktop_select(run->mon_primary, 9, false));
	/* Map a tiled window on run->mon_primary so we can observe live gap relayout. */
	struct test_window rw_live;
	configure_window_app(&run->client, &rw_live, "live-tile", "LiveTile");
	for (unsigned int i = 0; i < 100 && !rw_live.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *c_live = tp_focused(&run->server);
	CHECK(c_live != NULL && !c_live->floating);
	int32_t orig_w = c_live->geom.w;

	const char pending_reload[] =
		"tp.bind('F9', function() tp.spawn('obsolete-release') end, { release = true })";
	CHECK(tp_lua_exec_string(run->server.lua, pending_reload, sizeof(pending_reload) - 1,
							 "pending-reload", 100000, 100, &run->server.settings,
							 &run->server.settings, NULL, 0));
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 290);
	CHECK(iht_key_consumed(&run->server, KEY_F9));

	/* 1) Write updated config and trigger Meta+Shift+R (default reload bind). */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{\n"
			  "  gap_inner = 20,\n"
			  "  gap_outer = 34,\n"
			  "  width_bias = 1.5,\n"
			  "  preserve_split = true,\n"
			  "  proportional_split = true,\n"
			  "  repeat_rate = 45,\n"
			  "  repeat_delay = 250,\n"
			  "}\n"
			  "tp.bind('Meta+u', function() tp.spawn('reloaded-u') end)\n"
			  "tp.bind('Meta+Shift+u', function() tp.dsp.reload()() end)\n"
			  "tp.rule{ match = { app_id = '^post%-reload$' }, floating = true, size = { 420, 260 } }\n",
			  lf);
		fclose(lf);
	}
	iht_chord(&run->keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	iht_hook_event_count = 0;
	run->client.key_events = 0;
	iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 291);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_hook_event_count == 0 && run->client.key_events == 0);
	CHECK(!iht_key_consumed(&run->server, KEY_F9));

	CHECK(run->server.settings.gap_inner == 20 && run->server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == run->mon_primary->usable.w - 68);
	CHECK(c_live->geom.w != orig_w);
	CHECK(run->mon_primary->layouts[1].dwindle.preserve_split == true);
	CHECK(run->mon_primary->layouts[1].dwindle.proportional_split == true);
	CHECK(run->mon_primary->layouts[1].dwindle.width_bias > 1.49f &&
		  run->mon_primary->layouts[1].dwindle.width_bias < 1.51f);
	CHECK(run->keyboard.repeat_info.rate == 45 &&
		  run->keyboard.repeat_info.delay == 250);
	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("reloaded-u"));
	CHECK(tp_lua_rule_count(run->server.lua) == 1);

	/* 2) Broken config via Meta+Shift+R keeps last good config untouched. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 2 }\nerror('bad-live-reload')\n", lf);
		fclose(lf);
	}
	iht_chord(&run->keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == run->mon_primary->usable.w - 68);
	CHECK(run->keyboard.repeat_info.rate == 45);
	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(iht_has_hook_event("reloaded-u"));

	/* 3) Deferred reload from inside a Lua callback (Meta+Shift+U) works
	 * safely without re-entrancy issues and reverts omitted settings. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 10 }\n"
			  "tp.bind('Meta+y', function() tp.spawn('reloaded-y') end)\n",
			  lf);
		fclose(lf);
	}
	iht_chord(&run->keyboard, KEY_U, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->server.settings.gap_outer == 10);
	CHECK(c_live->geom.w == run->mon_primary->usable.w - 20);
	CHECK(run->mon_primary->layouts[1].dwindle.preserve_split == false);
	CHECK(run->keyboard.repeat_info.rate == 25 &&
		  run->keyboard.repeat_info.delay == 600);
	iht_hook_event_count = 0;
	iht_chord(&run->keyboard, KEY_U, false, false);
	iht_chord(&run->keyboard, KEY_Y, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(!iht_has_hook_event("reloaded-u"));
	CHECK(iht_has_hook_event("reloaded-y"));

	destroy_window(&rw_live);
	CHECK(tp_desktop_select(run->mon_primary, 1, false));
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	tp_hw_output_destroy(o5);
	/* Give later single-view protocol tests an unused tag on the peer. */
	CHECK(tp_desktop_select(run->m3, 9, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Compositor keys (0.1.9), handled in C before Lua and clients. With no
	 * session (nested, headless) Ctrl+Alt+F-keys pass through; with one,
	 * they switch VT and are consumed. */
	run->server.change_vt = NULL;
	iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 300);
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 301);
	iht_send_key(&run->keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_PRESSED, 302);
	CHECK(!iht_key_consumed(&run->server, KEY_F3));
	iht_send_key(&run->keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_RELEASED, 303);
	run->server.change_vt = iht_mock_change_vt;
	iht_last_vt = 0;
	iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 304);
	CHECK(iht_last_vt == 2);
	CHECK(iht_key_consumed(&run->server, KEY_F2));
	iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 305);
	CHECK(!iht_key_consumed(&run->server, KEY_F2));
	iht_send_key(&run->keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_PRESSED, 306);
	CHECK(iht_last_vt == 12);
	iht_send_key(&run->keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_RELEASED, 307);
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 308);
	iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 309);
	/* Plain F2 is an ordinary key. */
	iht_last_vt = 0;
	iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 310);
	CHECK(iht_last_vt == 0 && !iht_key_consumed(&run->server, KEY_F2));
	iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 311);

	/* The emergency quit works even when the config removed every
	 * binding. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.clear_binds()\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
						   &run->server.settings));
	CHECK(tp_lua_binding_count(run->server.lua) == 0);
	run->server.quit_requested = false;
	iht_chord_mod(&run->keyboard, KEY_E, true, false, false); /* Meta+Shift+E: unbound */
	CHECK(!run->server.quit_requested);
	iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 320);
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 321);
	iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 322);
	CHECK(!run->server.quit_requested); /* Ctrl+Alt+Backspace alone is not it */
	iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 323);
	iht_send_key(&run->keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 324);
	iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 325);
	CHECK(run->server.quit_requested);
	CHECK(iht_key_consumed(&run->server, KEY_BACKSPACE));
	iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 326);
	iht_send_key(&run->keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 327);
	iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 328);
	iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 329);
	run->server.quit_requested = false; /* This test continues on the same server. */

	return true;
}
