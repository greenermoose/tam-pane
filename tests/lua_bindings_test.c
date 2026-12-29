/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_lua_private.h"

void lt_test_chord_parser(void) {
	struct tp_key_spec spec;
	char err[128] = {0};

	CHECK(tp_binding_parse_chord("Meta+Return", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_Return);

	/* Uppercase letter canonicalizes to level-0 lowercase keysym. */
	CHECK(tp_binding_parse_chord("Meta+Shift+E", &spec, err, sizeof(err)));
	CHECK(spec.mods == (TP_MOD_META | TP_MOD_SHIFT) && spec.sym == 'e');

	/* Modifier and key aliases, case-insensitivity, whitespace trimming. */
	CHECK(tp_binding_parse_chord(" super + control + mod1 + shift + Enter ",
								 &spec, err, sizeof(err)));
	CHECK(spec.mods ==
			  (TP_MOD_META | TP_MOD_CTRL | TP_MOD_ALT | TP_MOD_SHIFT) &&
		  spec.sym == TAM_KEYSYM_Return);

	CHECK(tp_binding_parse_chord("Meta+,", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_comma);
	CHECK(tp_binding_parse_chord("Meta+.", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_period);
	CHECK(tp_binding_parse_chord("Meta++", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_plus);
	CHECK(tp_binding_parse_chord("+", &spec, err, sizeof(err)));
	CHECK(spec.mods == 0 && spec.sym == TAM_KEYSYM_plus);
	CHECK(tp_binding_parse_chord("Logo+Esc", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_Escape);
	CHECK(tp_binding_parse_chord("Mod4+Space", &spec, err, sizeof(err)));
	CHECK(spec.mods == TP_MOD_META && spec.sym == TAM_KEYSYM_space);
	CHECK(tp_binding_parse_chord("XF86AudioRaiseVolume", &spec, err,
								 sizeof(err)));
	CHECK(spec.mods == 0 && spec.sym == TAM_KEYSYM_XF86AudioRaiseVolume);

	/* Invalid chords must fail cleanly with a diagnostic. */
	const char *bad[] = {
		"",		 "   ",		  "Meta+",			"+a",
		"++",	 "Meta++a",	  "Bogus+Return",	"Meta+NotARealKeySym",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		err[0] = '\0';
		CHECK(!tp_binding_parse_chord(bad[i], &spec, err, sizeof(err)));
		CHECK(err[0] != '\0');
	}
}

void lt_test_default_bindings(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	/* 17 core + 12 directional + 36 tag defaults = 65 bindings. */
	CHECK(tp_lua_binding_count(lua) == 65);
	CHECK(!tp_lua_has_unmodified_bindings(lua));

	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_Return, false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_TERMINAL);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'r', false));
	CHECK(lt_action_count == 2 && lt_last_action.kind == TP_ACT_RELOAD);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'w', false));
	CHECK(lt_last_action.kind == TP_ACT_CLOSE);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'e', false));
	CHECK(lt_last_action.kind == TP_ACT_QUIT);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'j', false));
	CHECK(lt_last_action.kind == TP_ACT_FOCUS && lt_last_action.dir == +1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'k', false));
	CHECK(lt_last_action.kind == TP_ACT_FOCUS && lt_last_action.dir == -1);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'v', false));
	CHECK(lt_last_action.kind == TP_ACT_TOGGLE_FLOAT);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'f', false));
	CHECK(lt_last_action.kind == TP_ACT_TOGGLE_FULLSCREEN);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_Tab, false));
	CHECK(lt_last_action.kind == TP_ACT_TAG_BACK);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_comma, false));
	CHECK(lt_last_action.kind == TP_ACT_MONITOR_FOCUS && lt_last_action.dir == -1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, TAM_KEYSYM_period, false));
	CHECK(lt_last_action.kind == TP_ACT_MONITOR_MOVE && lt_last_action.dir == +1);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, TAM_KEYSYM_Left, false));
	CHECK(lt_last_action.kind == TP_ACT_SWAP && lt_last_action.dir == TP_DIR_LEFT);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_CTRL, TAM_KEYSYM_Right, false));
	CHECK(lt_last_action.kind == TP_ACT_MOVE && lt_last_action.dir == TP_DIR_RIGHT);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_ALT, TAM_KEYSYM_Up, false));
	CHECK(lt_last_action.kind == TP_ACT_RESIZE && lt_last_action.dir == TP_DIR_UP &&
		  lt_last_action.step == 0);

	CHECK(tp_lua_handle_key(lua, TP_MOD_META, '3', false));
	CHECK(lt_last_action.kind == TP_ACT_TAG_VIEW && lt_last_action.tag == 3);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, '5', false));
	CHECK(lt_last_action.kind == TP_ACT_TAG_MOVE && lt_last_action.tag == 5);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_CTRL, '7', false));
	CHECK(lt_last_action.kind == TP_ACT_TAG_TOGGLE_VIEW && lt_last_action.tag == 7);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT | TP_MOD_CTRL, '9', false));
	CHECK(lt_last_action.kind == TP_ACT_TAG_TOGGLE_CLIENT &&
		  lt_last_action.tag == 9);

	/* Unbound key returns false. */
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'z', false));

	tp_lua_destroy(lua);
}

void lt_test_custom_bindings_and_callbacks(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	tp_lua_set_spawn_argv_fn(lua, lt_mock_spawn_argv);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	out = base;
	char err[256] = {0};

	const char *cfg =
		"tp.bind('Meta+Return', tp.dsp.spawn('kitty'))\n"
		"tp.bind('Meta+Alt+Down', tp.dsp.resize('down', 80))\n"
		"tp.bind('XF86AudioRaiseVolume', tp.dsp.spawn('vol-up'))\n"
		"assert(tp.unbind('Meta+v') == true)\n"
		"assert(tp.unbind('Meta+v') == false)\n"
		"tp.bind('Meta+x', function()\n"
		"  tp.dsp.tag('view', 2)()\n"
		"  tp.spawn('from-callback')\n"
		"end)\n"
		"tp.bind('Meta+y', function() error('callback boom') end)\n"
		"tp.bind('Meta+z', function() while true do end end)\n"
		"tp.bind('Meta+a', function()\n"
		"  tp.spawn{'printf', '%s\\n', \"it's; rm -rf ~ #\"}\n"
		"  local many = {}\n"
		"  for i = 1, 65 do many[i] = 'x' end\n"
		"  for _, bad in ipairs({ {}, {''}, {'a', 5}, {'a\\0b'}, many }) do\n"
		"    tp.spawn(pcall(tp.spawn, bad) and 'bad-accepted' or 'bad-rejected')\n"
		"  end\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "custom_binds",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_has_unmodified_bindings(lua));

	/* Overridden dispatcher + explicit resize step + unmodified key. */
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_Return, false));
	CHECK(lt_last_action.kind == TP_ACT_SPAWN &&
		  strcmp(lt_last_action.cmd, "kitty") == 0);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_ALT, TAM_KEYSYM_Down, false));
	CHECK(lt_last_action.kind == TP_ACT_RESIZE &&
		  lt_last_action.dir == TP_DIR_DOWN && lt_last_action.step == 80);
	CHECK(tp_lua_handle_key(lua, 0, TAM_KEYSYM_XF86AudioRaiseVolume, false));
	CHECK(lt_last_action.kind == TP_ACT_SPAWN &&
		  strcmp(lt_last_action.cmd, "vol-up") == 0);
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'v', false));

	/* Plain Lua callback invoking a dispatcher and tp.spawn. */
	lt_spawn_count = 0;
	lt_last_spawned[0] = '\0';
	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'x', false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_TAG_VIEW &&
		  lt_last_action.tag == 2);
	CHECK(lt_spawn_count == 1 && strcmp(lt_last_spawned, "from-callback") == 0);

	/* tp.spawn{...} passes each argument to the program as is, with no
	 * shell, and rejects malformed argument lists. */
	lt_reset_spawn_log();
	lt_argv_spawn_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'a', false));
	CHECK(lt_argv_spawn_count == 1);
	CHECK(strcmp(lt_last_argv, "printf|%s\n|it's; rm -rf ~ #") == 0);
	CHECK(lt_spawn_log_count == 5);
	for (int i = 0; i < lt_spawn_log_count; i++)
		CHECK(strcmp(lt_spawn_log[i], "bad-rejected") == 0);

	/* Callback runtime error and runaway loop are contained cleanly. */
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'y', false));
	uint64_t t0 = lt_now_ms();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'z', false));
	CHECK(lt_now_ms() - t0 < 500);

	/* Interpreter and bindings still work after callback aborts. */
	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'x', false));
	CHECK(lt_action_count == 1);

	/* Atomic rollback: clear_binds + error keeps previous bindings & refs. */
	size_t before_count = tp_lua_binding_count(lua);
	const char *bad_clear =
		"tp.clear_binds()\n"
		"tp.bind('Meta+q', tp.dsp.close())\n"
		"error('abort after clear')\n";
	CHECK(!tp_lua_exec_string(lua, bad_clear, strlen(bad_clear), "rollback",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(tp_lua_binding_count(lua) == before_count);
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'q', false));
	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'x', false));
	CHECK(lt_action_count == 1);

	/* Invalid dispatcher / bind calls fail cleanly. */
	const char *bad_binds[] = {
		"tp.bind('BadMod+Return', tp.dsp.close())",
		"tp.bind('Meta+Return', 123)",
		"tp.dsp.spawn('')",
		"tp.dsp.focus('sideways')",
		"tp.dsp.swap('diagonal')",
		"tp.dsp.resize('left', 0)",
		"tp.dsp.tag('view', 10)",
		"tp.dsp.tag('nope', 1)",
		"tp.dsp.monitor('jump', 'next')",
		"tp.dsp.close()()",
	};
	for (size_t i = 0; i < sizeof(bad_binds) / sizeof(bad_binds[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad_binds[i], strlen(bad_binds[i]),
								  "bad_bind", TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* clear_binds + single custom binding succeeds. */
	const char *minimal =
		"tp.clear_binds()\n"
		"tp.bind('Meta+q', tp.dsp.close())\n";
	CHECK(tp_lua_exec_string(lua, minimal, strlen(minimal), "minimal",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_binding_count(lua) == 1);
	CHECK(!tp_lua_has_unmodified_bindings(lua));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'q', false));
	CHECK(lt_last_action.kind == TP_ACT_CLOSE);

	tp_lua_destroy(lua);
}

void lt_test_event_hooks(void) {
	/* Event name round-trips and invalid names. */
	for (unsigned int i = 0; i < TP_EVENT_COUNT; i++) {
		const char *name = tp_event_kind_name((enum tp_event_kind)i);
		CHECK(name != NULL);
		enum tp_event_kind parsed = TP_EVENT_COUNT;
		CHECK(tp_event_kind_from_name(name, &parsed));
		CHECK(parsed == (enum tp_event_kind)i);
	}
	enum tp_event_kind bad_kind = TP_EVENT_COUNT;
	CHECK(tp_event_kind_name(TP_EVENT_COUNT) == NULL);
	CHECK(!tp_event_kind_from_name("window.bogus", &bad_kind));
	CHECK(!tp_event_kind_from_name("", &bad_kind));

	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	CHECK(tp_lua_hook_count(lua, TP_EVENT_COUNT) == 0);
	CHECK(!tp_lua_has_hooks(lua, TP_EVENT_WINDOW_OPEN));

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	out = base;
	char err[256] = {0};

	/* Register hooks for all 6 events, test ordering, table isolation,
	 * tp.off(id), and tp.clear_hooks(event). */
	const char *cfg =
		"local id1 = tp.on('window.open', function(ev)\n"
		"  tp.spawn(string.format('open1:%s:%s:%s:%s:%d:%d:%s:%s:%d,%d,%d,%d',\n"
		"    ev.event, ev.app_id, ev.title, ev.monitor, ev.tags, ev.tag,\n"
		"    tostring(ev.floating), tostring(ev.fullscreen), ev.x, ev.y, ev.w, ev.h))\n"
		"  ev.app_id = 'mutated'\n"
		"end)\n"
		"local id2 = tp.on('window.open', function(ev)\n"
		"  tp.spawn('open2:' .. ev.app_id)\n"
		"end)\n"
		"local id3 = tp.on('window.open', function(ev)\n"
		"  tp.spawn('open3:should-be-removed')\n"
		"end)\n"
		"assert(type(id1) == 'number' and id2 > id1 and id3 > id2)\n"
		"assert(tp.off(id3) == true)\n"
		"assert(tp.off(id3) == false)\n"
		"assert(tp.off(99999) == false)\n"
		"tp.on('window.close', function(ev)\n"
		"  tp.spawn('close:' .. ev.event .. ':' .. ev.app_id .. ':' .. ev.title)\n"
		"end)\n"
		"tp.on('window.focus', function(ev)\n"
		"  tp.spawn(string.format('focus:%s:%s:%s:%s',\n"
		"    ev.event, tostring(ev.focused), ev.app_id, ev.monitor))\n"
		"end)\n"
		"tp.on('tag.change', function(ev)\n"
		"  tp.spawn(string.format('tag:%s:%s:%d->%d:%d',\n"
		"    ev.event, ev.monitor, ev.prev_tags, ev.tags, ev.tag))\n"
		"end)\n"
		"tp.on('monitor.add', function(ev)\n"
		"  tp.spawn(string.format('madd:%s:%s:%d,%d,%d,%d:%.2f',\n"
		"    ev.event, ev.name, ev.x, ev.y, ev.w, ev.h, ev.scale))\n"
		"end)\n"
		"tp.on('monitor.remove', function(ev)\n"
		"  tp.spawn(string.format('mrem:%s:%s:%d,%d,%d,%d:%.2f',\n"
		"    ev.event, ev.name, ev.x, ev.y, ev.w, ev.h, ev.scale))\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "hooks",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_has_hooks(lua, TP_EVENT_WINDOW_OPEN));
	CHECK(tp_lua_hook_count(lua, TP_EVENT_WINDOW_OPEN) == 2);
	CHECK(tp_lua_hook_count(lua, TP_EVENT_COUNT) == 7);

	/* window.open: ordering and fresh table isolation. */
	lt_reset_spawn_log();
	struct tp_event ev = {
		.kind = TP_EVENT_WINDOW_OPEN,
		.window = {
			.app_id = "foot",
			.title = "shell",
			.monitor = "DP-1",
			.tags = tp_tag_mask(2) | tp_tag_mask(4),
			.floating = true,
			.fullscreen = false,
			.geom = {10, 20, 800, 600},
		},
	};
	CHECK(tp_lua_emit_event(lua, &ev) == 2);
	CHECK(lt_spawn_log_count == 2);
	CHECK(strcmp(lt_spawn_log[0],
				 "open1:window.open:foot:shell:DP-1:10:2:true:false:10,20,800,600") == 0);
	CHECK(strcmp(lt_spawn_log[1], "open2:foot") == 0);

	/* window.close */
	lt_reset_spawn_log();
	ev.kind = TP_EVENT_WINDOW_CLOSE;
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(lt_spawn_log_count == 1 &&
		  strcmp(lt_spawn_log[0], "close:window.close:foot:shell") == 0);

	/* window.focus (focused = true and focused = false) */
	lt_reset_spawn_log();
	ev.kind = TP_EVENT_WINDOW_FOCUS;
	ev.window.focused = true;
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(strcmp(lt_spawn_log[0], "focus:window.focus:true:foot:DP-1") == 0);

	struct tp_event ev_clear = {
		.kind = TP_EVENT_WINDOW_FOCUS,
		.window = {.monitor = "DP-1", .focused = false},
	};
	CHECK(tp_lua_emit_event(lua, &ev_clear) == 1);
	CHECK(strcmp(lt_spawn_log[1], "focus:window.focus:false::DP-1") == 0);

	/* tag.change */
	lt_reset_spawn_log();
	struct tp_event ev_tag = {
		.kind = TP_EVENT_TAG_CHANGE,
		.tag = {.monitor = "DP-1",
				.prev_tags = tp_tag_mask(1),
				.tags = tp_tag_mask(3)},
	};
	CHECK(tp_lua_emit_event(lua, &ev_tag) == 1);
	CHECK(strcmp(lt_spawn_log[0], "tag:tag.change:DP-1:1->4:3") == 0);

	/* monitor.add and monitor.remove */
	lt_reset_spawn_log();
	struct tp_event ev_mon = {
		.kind = TP_EVENT_MONITOR_ADD,
		.monitor = {.name = "HDMI-A-1", .area = {1920, 0, 1280, 720}, .scale = 1.5f},
	};
	CHECK(tp_lua_emit_event(lua, &ev_mon) == 1);
	CHECK(strcmp(lt_spawn_log[0], "madd:monitor.add:HDMI-A-1:1920,0,1280,720:1.50") == 0);
	ev_mon.kind = TP_EVENT_MONITOR_REMOVE;
	CHECK(tp_lua_emit_event(lua, &ev_mon) == 1);
	CHECK(strcmp(lt_spawn_log[1], "mrem:monitor.remove:HDMI-A-1:1920,0,1280,720:1.50") == 0);

	/* Error & watchdog isolation: throwing hook and infinite loop do not
	 * prevent subsequent hooks from running. */
	const char *iso_cfg =
		"tp.on('window.open', function() error('hook boom') end)\n"
		"tp.on('window.open', function() while true do end end)\n"
		"tp.on('window.open', function(e) tp.spawn('survived:' .. e.app_id) end)\n";
	CHECK(tp_lua_exec_string(lua, iso_cfg, strlen(iso_cfg), "iso",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	/* Reload replaced previous hooks cleanly (no duplicates from earlier cfg). */
	CHECK(tp_lua_hook_count(lua, TP_EVENT_COUNT) == 3);
	CHECK(!tp_lua_has_hooks(lua, TP_EVENT_TAG_CHANGE));

	lt_reset_spawn_log();
	uint64_t t0 = lt_now_ms();
	ev.kind = TP_EVENT_WINDOW_OPEN;
	CHECK(tp_lua_emit_event(lua, &ev) == 3);
	CHECK(lt_now_ms() - t0 < 500);
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "survived:foot") == 0);

	/* Atomic rollback: failed config keeps previous active hooks intact. */
	const char *bad_reload =
		"tp.on('tag.change', function() tp.spawn('never') end)\n"
		"error('rollback hooks')\n";
	CHECK(!tp_lua_exec_string(lua, bad_reload, strlen(bad_reload), "bad_reload",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(tp_lua_hook_count(lua, TP_EVENT_COUNT) == 3);
	CHECK(!tp_lua_has_hooks(lua, TP_EVENT_TAG_CHANGE));
	CHECK(tp_lua_has_hooks(lua, TP_EVENT_WINDOW_OPEN));

	/* tp.clear_hooks(event) and tp.clear_hooks() */
	const char *clear_cfg =
		"tp.on('window.open', function() tp.spawn('a') end)\n"
		"tp.on('tag.change', function() tp.spawn('b') end)\n"
		"tp.clear_hooks('window.open')\n";
	CHECK(tp_lua_exec_string(lua, clear_cfg, strlen(clear_cfg), "clear_one",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(!tp_lua_has_hooks(lua, TP_EVENT_WINDOW_OPEN));
	CHECK(tp_lua_hook_count(lua, TP_EVENT_TAG_CHANGE) == 1);

	/* Validation errors: unknown event, non-function, bad off arg, runtime call. */
	const char *bad_hooks[] = {
		"tp.on('nope.event', function() end)",
		"tp.on('window.open', 'not-a-fn')",
		"tp.off('not-an-int')",
		"tp.clear_hooks('nope.event')",
	};
	for (size_t i = 0; i < sizeof(bad_hooks) / sizeof(bad_hooks[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad_hooks[i], strlen(bad_hooks[i]),
								  "bad_hook", TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* Calling tp.on / tp.off / tp.clear_hooks at runtime inside a hook fails. */
	const char *rt_cfg =
		"tp.on('window.open', function()\n"
		"  local ok1 = pcall(tp.on, 'window.close', function() end)\n"
		"  local ok2 = pcall(tp.off, 1)\n"
		"  local ok3 = pcall(tp.clear_hooks)\n"
		"  tp.spawn(tostring(ok1) .. ':' .. tostring(ok2) .. ':' .. tostring(ok3))\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, rt_cfg, strlen(rt_cfg), "rt",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	lt_reset_spawn_log();
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(lt_spawn_log_count == 1 &&
		  strcmp(lt_spawn_log[0], "false:false:false") == 0);

	tp_lua_destroy(lua);
}

/* tp.on('startup', fn) is where autostart belongs: the hook may spawn,
 * and it runs when the compositor delivers the one startup event. */
void lt_test_startup_hook(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	tp_lua_set_spawn_argv_fn(lua, lt_mock_spawn_argv);
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};
	const char *cfg =
		"tp.on('startup', function(ev)\n"
		"  tp.spawn('started:' .. ev.event)\n"
		"  tp.spawn{'waybar', '-c', 'bar.json'}\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "startup",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_has_hooks(lua, TP_EVENT_STARTUP));
	lt_reset_spawn_log();
	lt_argv_spawn_count = 0;
	struct tp_event ev = {.kind = TP_EVENT_STARTUP};
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(lt_spawn_count == 1 && strcmp(lt_last_spawned, "started:startup") == 0);
	CHECK(lt_argv_spawn_count == 1 && strcmp(lt_last_argv, "waybar|-c|bar.json") == 0);
	tp_lua_destroy(lua);
}
