/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_lua_private.h"

/* A pathological pattern used to run in C for hours, past the watchdog. */
static void on_hang_alarm(int sig) {
	(void)sig;
	static const char msg[] = "test_lua: hung in Lua pattern matching\n";
	if (write(2, msg, sizeof(msg) - 1) < 0) {
	}
	_exit(1);
}

/* Work that Lua does inside C library calls stays within the limits:
 * memory is capped, and pattern matching obeys the wall-clock deadline. */
void lt_test_memory_and_pattern_limits(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	/* Doubling a string reaches 64 MiB in 26 steps: refused, reported as
	 * the memory limit, and the state still works afterwards. */
	const char *grow = "local s = 'x'\nwhile true do s = s .. s end\n";
	CHECK(!tp_lua_exec_string(lua, grow, strlen(grow), "grow",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(strstr(err, "memory limit") != NULL);
	const char *big_rep = "local s = string.rep('x', 1 << 30)\n";
	CHECK(!tp_lua_exec_string(lua, big_rep, strlen(big_rep), "rep",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(strstr(err, "memory limit") != NULL);

	signal(SIGALRM, on_hang_alarm);
	alarm(20);
	const char *cfg =
		"local subject = string.rep('a', 255)\n"
		"tp.bind('Meta+p', function()\n"
		"  string.find(subject, '.-.-.-.-.-.-b')\n"
		"  tp.spawn('not-reached')\n"
		"end)\n"
		"tp.bind('Meta+g', function()\n"
		"  local n = select(2, string.rep('ab', 100000):gsub('a', 'c'))\n"
		"  tp.spawn('gsub:' .. n)\n"
		"end)\n"
		"tp.rule{ match = { title = '.-.-.-.-.-.-b' }, floating = true }\n"
		"tp.rule{ match = { title = 'TAIL' }, tag = 2 }\n"
		"tp.rule{ match = { title = 'a$' }, tag = 3 }\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "limits",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	/* A runaway pattern in a callback stops at the 100 ms deadline. */
	lt_reset_spawn_log();
	uint64_t t0 = lt_now_ms();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'p', false));
	CHECK(lt_now_ms() - t0 < 1000);
	CHECK(lt_spawn_count == 0);

	/* Long legitimate matching within the deadline still runs. */
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'g', false));
	CHECK(lt_spawn_count == 1 && strcmp(lt_last_spawned, "gsub:100000") == 0);

	/* Rules: the runaway rule is cut off and does not match. Subjects are
	 * cut to TP_LUA_RULE_SUBJECT_MAX bytes, so a long title's tail is not
	 * seen but its first 255 bytes are. */
	char title[4096];
	memset(title, 'a', sizeof(title) - 5);
	memcpy(title + sizeof(title) - 5, "TAIL", 5);
	struct tp_rule_result res;
	t0 = lt_now_ms();
	CHECK(tp_lua_eval_rules(lua, "app", title, &res));
	CHECK(lt_now_ms() - t0 < 1000);
	CHECK(!res.has_floating);
	CHECK(res.has_tags && res.tags == tp_tag_mask(3));
	alarm(0);
	tp_lua_destroy(lua);
}

void lt_test_window_rules(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	out = base;
	char err[256] = {0};

	/* Initially no rules; eval fast-path returns false. */
	struct tp_rule_result res;
	CHECK(tp_lua_rule_count(lua) == 0);
	CHECK(!tp_lua_eval_rules(lua, "foot", "shell", &res));
	CHECK(!res.matched);

	/* Pattern matching, composition, later-rule precedence, remove_rule,
	 * array & keyed size/position, center, tag vs tags, monitor, floating. */
	const char *cfg =
		"local r1 = tp.rule{\n"
		"  match = { app_id = '^foot$' },\n"
		"  tag = 2,\n"
		"  size = { 800, 500 },\n"
		"}\n"
		"local r2 = tp.rule{\n"
		"  match = { app_id = '^foot$', title = 'float%-%d+' },\n"
		"  floating = true,\n"
		"  position = { 40, 60 },\n"
		"  monitor = 'DP-2',\n"
		"}\n"
		"local r_drop = tp.rule{\n"
		"  match = { app_id = '^foot$' },\n"
		"  tag = 9,\n"
		"}\n"
		"assert(r1 == 1 and r2 == 2 and r_drop == 3)\n"
		"assert(tp.remove_rule(r_drop) == true)\n"
		"assert(tp.remove_rule(999) == false)\n"
		"tp.rule{\n"
		"  match = { title = '^Dialog:' },\n"
		"  tags = { 1, 3, 5 },\n"
		"  floating = false,\n"
		"  size = { w = 640, h = 480 },\n"
		"  position = 'center',\n"
		"}\n"
		"tp.rule{\n"
		"  match = { app_id = 'pavu.*' },\n"
		"  floating = true,\n"
		"  position = { x = -10, y = 25 },\n"
		"}\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "rules_cfg",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_rule_count(lua) == 4);

	/* Rule 1 only: app_id='foot', title='shell'. */
	CHECK(tp_lua_eval_rules(lua, "foot", "shell", &res));
	CHECK(res.matched);
	CHECK(res.has_tags && res.tags == tp_tag_mask(2));
	CHECK(!res.has_floating);
	CHECK(res.has_size && res.width == 800 && res.height == 500);
	CHECK(res.pos_mode == TP_RULE_POS_NONE);
	CHECK(!res.has_monitor);

	/* Rules 1 + 2 compose: tag & size from r1, floating/pos/monitor from r2. */
	CHECK(tp_lua_eval_rules(lua, "foot", "float-42", &res));
	CHECK(res.matched);
	CHECK(res.has_tags && res.tags == tp_tag_mask(2));
	CHECK(res.has_floating && res.floating == true);
	CHECK(res.has_size && res.width == 800 && res.height == 500);
	CHECK(res.pos_mode == TP_RULE_POS_COORDS && res.x == 40 && res.y == 60);
	CHECK(res.has_monitor && strcmp(res.monitor, "DP-2") == 0);

	/* Rule 3: multi-tag bitmask, floating=false, keyed size, position='center'. */
	CHECK(tp_lua_eval_rules(lua, "other", "Dialog: Save", &res));
	CHECK(res.matched);
	CHECK(res.has_tags &&
		  res.tags == (tp_tag_mask(1) | tp_tag_mask(3) | tp_tag_mask(5)));
	CHECK(res.has_floating && res.floating == false);
	CHECK(res.has_size && res.width == 640 && res.height == 480);
	CHECK(res.pos_mode == TP_RULE_POS_CENTER);

	/* Rule 4: keyed position with negative x, NULL title handled safely. */
	CHECK(tp_lua_eval_rules(lua, "pavucontrol", NULL, &res));
	CHECK(res.matched);
	CHECK(res.has_floating && res.floating == true);
	CHECK(res.pos_mode == TP_RULE_POS_COORDS && res.x == -10 && res.y == 25);

	/* Non-matching window returns false (NULL app_id & title safe). */
	CHECK(!tp_lua_eval_rules(lua, "firefox", "Home", &res));
	CHECK(!res.matched);
	CHECK(!tp_lua_eval_rules(lua, NULL, NULL, &res));

	/* Atomic rollback: failed config keeps previous 4 active rules intact. */
	const char *bad_reload =
		"tp.rule{ match = { app_id = 'firefox' }, tag = 4 }\n"
		"error('rollback rules')\n";
	CHECK(!tp_lua_exec_string(lua, bad_reload, strlen(bad_reload), "bad_rules",
							  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							  sizeof(err)));
	CHECK(tp_lua_rule_count(lua) == 4);
	CHECK(!tp_lua_eval_rules(lua, "firefox", "Home", &res));
	CHECK(tp_lua_eval_rules(lua, "foot", "shell", &res));

	/* User shadowing global string.find does not break rule matching. */
	const char *shadow_cfg =
		"string.find = function() error('shadowed') end\n"
		"tp.rule{ match = { app_id = '^kitty$' }, tag = 3 }\n";
	CHECK(tp_lua_exec_string(lua, shadow_cfg, strlen(shadow_cfg), "shadow",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_eval_rules(lua, "kitty", "term", &res));
	CHECK(res.has_tags && res.tags == tp_tag_mask(3));

	/* tp.clear_rules() empties staged rules. */
	const char *clear_cfg =
		"tp.rule{ match = { app_id = 'a' }, tag = 1 }\n"
		"tp.clear_rules()\n";
	CHECK(tp_lua_exec_string(lua, clear_cfg, strlen(clear_cfg), "clear_rules",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(tp_lua_rule_count(lua) == 0);

	/* Validation errors: bad specs, malformed Lua patterns, conflicts. */
	const char *bad_rules[] = {
		"tp.rule('not-a-table')",
		"tp.rule{ tag = 1 }",
		"tp.rule{ match = {}, tag = 1 }",
		"tp.rule{ match = { app_id = '' }, tag = 1 }",
		"tp.rule{ match = { appid = 'foot' }, tag = 1 }",
		"tp.rule{ match = { app_id = '[unclosed' }, tag = 1 }",
		"tp.rule{ match = { title = '%b' }, tag = 1 }",
		"tp.rule{ match = { app_id = 'foot' } }",
		"tp.rule{ match = { app_id = 'foot' }, tag = 0 }",
		"tp.rule{ match = { app_id = 'foot' }, tag = 10 }",
		"tp.rule{ match = { app_id = 'foot' }, tags = 2 }",
		"tp.rule{ match = { app_id = 'foot' }, tags = {} }",
		"tp.rule{ match = { app_id = 'foot' }, tags = { 1, 10 } }",
		"tp.rule{ match = { app_id = 'foot' }, tag = 1, tags = { 2 } }",
		"tp.rule{ match = { app_id = 'foot' }, floating = 'yes' }",
		"tp.rule{ match = { app_id = 'foot' }, size = { 32, 200 } }",
		"tp.rule{ match = { app_id = 'foot' }, size = { 200 } }",
		"tp.rule{ match = { app_id = 'foot' }, size = { 200, h = 200 } }",
		"tp.rule{ match = { app_id = 'foot' }, position = 'top-left' }",
		"tp.rule{ match = { app_id = 'foot' }, position = { 10 } }",
		"tp.rule{ match = { app_id = 'foot' }, monitor = '' }",
		"tp.rule{ match = { app_id = 'foot' }, float = true }",
		"tp.remove_rule('bad')",
	};
	for (size_t i = 0; i < sizeof(bad_rules) / sizeof(bad_rules[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad_rules[i], strlen(bad_rules[i]),
								  "bad_rule", TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* Calling tp.rule / tp.remove_rule / tp.clear_rules at runtime fails. */
	const char *rt_cfg =
		"tp.on('window.open', function()\n"
		"  local ok1 = pcall(tp.rule, { match = { app_id = 'a' }, tag = 1 })\n"
		"  local ok2 = pcall(tp.remove_rule, 1)\n"
		"  local ok3 = pcall(tp.clear_rules)\n"
		"  tp.spawn(tostring(ok1) .. ':' .. tostring(ok2) .. ':' .. tostring(ok3))\n"
		"end)\n";
	CHECK(tp_lua_exec_string(lua, rt_cfg, strlen(rt_cfg), "rt_rules",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	struct tp_event ev = { .kind = TP_EVENT_WINDOW_OPEN };
	lt_reset_spawn_log();
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(lt_spawn_log_count == 1 &&
		  strcmp(lt_spawn_log[0], "false:false:false") == 0);

	tp_lua_destroy(lua);
}

void lt_test_live_reload(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	char dir[] = "/tmp/tam-pane-reload-test.XXXXXX";
	CHECK(mkdtemp(dir) != NULL);
	char cfg_path[256], fifo_path[256], missing_path[256];
	snprintf(cfg_path, sizeof(cfg_path), "%s/init.lua", dir);
	snprintf(fifo_path, sizeof(fifo_path), "%s/pipe", dir);
	snprintf(missing_path, sizeof(missing_path), "%s/missing.lua", dir);
	CHECK(mkfifo(fifo_path, 0600) == 0);

	struct tp_settings cur;
	tp_settings_defaults(&cur);
	char err[256] = {0};

	/* 1) Initial reload loads settings, custom binding, hook, rule, and global. */
	const char *v1 =
		"my_global = 'from_v1'\n"
		"tp.config{ gap_inner = 18, gap_outer = 24, repeat_rate = 50, swallow = false }\n"
		"tp.bind('Meta+x', function()\n"
		"  tp.spawn('v1:' .. tostring(my_global))\n"
		"end)\n"
		"tp.bind('Meta+Shift+y', function()\n"
		"  tp.dsp.reload()()\n"
		"end)\n"
		"tp.on('window.open', function(ev) tp.spawn('h1:' .. ev.app_id) end)\n"
		"tp.rule{ match = { app_id = '^alpha$' }, tag = 4, floating = true, swallow = false }\n";
	CHECK(lt_write_text(cfg_path, v1));
	CHECK(tp_lua_reload_file(&lua, cfg_path, &cur, err, sizeof(err)));
	CHECK(cur.gap_inner == 18 && cur.gap_outer == 24 && cur.repeat_rate == 50);
	CHECK(cur.swallow == false);
	struct tp_rule_result rr_sw;
	CHECK(tp_lua_eval_rules(lua, "alpha", "", &rr_sw) && rr_sw.has_swallow &&
		  rr_sw.swallow == false);
	CHECK(tp_lua_binding_count(lua) == 67);
	CHECK(tp_lua_hook_count(lua, TP_EVENT_WINDOW_OPEN) == 1);
	CHECK(tp_lua_rule_count(lua) == 1);

	/* Spawn and action handlers survived the swap. */
	lt_reset_spawn_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'x', false));
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "v1:from_v1") == 0);
	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'y', false));
	CHECK(lt_action_count == 1 && lt_last_action.kind == TP_ACT_RELOAD);

	/* 2) Second reload replaces config cleanly from fresh defaults:
	 * removed gap_outer reverts to default (8), removed Meta+x is gone,
	 * stale my_global is nil, old hook/rule replaced. */
	const char *v2 =
		"tp.config{ gap_inner = 4 }\n"
		"tp.bind('Meta+z', function()\n"
		"  tp.spawn('v2:' .. tostring(my_global))\n"
		"end)\n"
		"tp.on('window.open', function(ev) tp.spawn('h2:' .. ev.app_id) end)\n"
		"tp.rule{ match = { app_id = '^beta$' }, tag = 2 }\n";
	CHECK(lt_write_text(cfg_path, v2));
	CHECK(tp_lua_reload_file(&lua, cfg_path, &cur, err, sizeof(err)));
	struct tp_settings defs;
	tp_settings_defaults(&defs);
	CHECK(cur.gap_inner == 4);
	CHECK(cur.gap_outer == defs.gap_outer);
	CHECK(cur.repeat_rate == defs.repeat_rate);
	CHECK(tp_lua_binding_count(lua) == 66);
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'x', false));
	lt_reset_spawn_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'z', false));
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "v2:nil") == 0);
	struct tp_rule_result rr;
	CHECK(!tp_lua_eval_rules(lua, "alpha", "", &rr));
	CHECK(tp_lua_eval_rules(lua, "beta", "", &rr) && rr.has_tags &&
		  rr.tags == tp_tag_mask(2));
	struct tp_event ev = {.kind = TP_EVENT_WINDOW_OPEN};
	snprintf(ev.window.app_id, sizeof(ev.window.app_id), "foot");
	lt_reset_spawn_log();
	CHECK(tp_lua_emit_event(lua, &ev) == 1);
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "h2:foot") == 0);

	/* 3) Broken reloads fail atomically and preserve v2 completely. */
	const char *broken[] = {
		"tp.config{ gaps = ",
		"tp.config{ gaps = 99 }\nerror('reload-boom')\n",
		"tp.config{ gap_inner = -5 }\n",
		"tp.bind('Bogus+a', tp.dsp.close())\n",
		"tp.rule{ match = { app_id = '[broken' }, tag = 1 }\n",
		"while true do end\n",
		"\x1bLua\x55\x00",
	};
	for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); i++) {
		CHECK(lt_write_text(cfg_path, broken[i]));
		err[0] = '\0';
		CHECK(!tp_lua_reload_file(&lua, cfg_path, &cur, err, sizeof(err)));
		CHECK(err[0] != '\0');
		CHECK(cur.gap_inner == 4);
		CHECK(cur.gap_outer == defs.gap_outer);
		CHECK(tp_lua_binding_count(lua) == 66);
		CHECK(tp_lua_rule_count(lua) == 1);
		CHECK(tp_lua_hook_count(lua, TP_EVENT_WINDOW_OPEN) == 1);
	}

	/* Missing file and FIFO fail cleanly without blocking or losing v2. */
	err[0] = '\0';
	CHECK(!tp_lua_reload_file(&lua, missing_path, &cur, err, sizeof(err)));
	CHECK(strstr(err, "not found") != NULL);
	CHECK(cur.gap_inner == 4);

	err[0] = '\0';
	CHECK(!tp_lua_reload_file(&lua, fifo_path, &cur, err, sizeof(err)));
	CHECK(strstr(err, "not a regular file") != NULL);
	CHECK(cur.gap_inner == 4);

	/* v2 binding and hook still work after all failed reloads. */
	lt_reset_spawn_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'z', false));
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "v2:nil") == 0);

	unlink(cfg_path);
	unlink(fifo_path);
	rmdir(dir);
	tp_lua_destroy(lua);
}

static char lock_log[8][128];
static size_t lock_log_count;

static void reset_lock_log(void) { lock_log_count = 0; }

static void mock_lock(const char *cmd, void *userdata) {
	(void)userdata;
	if (lock_log_count < 8)
		snprintf(lock_log[lock_log_count++], 128, "sh:%s", cmd);
}

static void mock_lock_argv(const char *const argv[], void *userdata) {
	(void)userdata;
	if (lock_log_count >= 8)
		return;
	char *dst = lock_log[lock_log_count++];
	size_t pos = (size_t)snprintf(dst, 128, "argv:");
	for (size_t i = 0; argv[i] && pos + 2 < 128; i++)
		pos += (size_t)snprintf(dst + pos, 128 - pos, "%s%s", i ? "|" : "",
								argv[i]);
}

void lt_test_lock_and_binding_gate(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_spawn_fn(lua, lt_mock_spawn);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);
	tp_lua_set_lock_fn(lua, mock_lock, NULL);
	tp_lua_set_lock_argv_fn(lua, mock_lock_argv, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	const char *cfg =
		"tp.bind('Meta+a', function() tp.spawn('normal-a') end)\n"
		"tp.bind('Meta+b', function() tp.spawn('locked-b') end, { locked = true })\n"
		"tp.bind('Meta+c', function() tp.spawn('explicit-unlocked-c') end, { locked = false })\n"
		"tp.bind('Meta+l', function() tp.lock{'hyprlock', '--immediate'} end)\n"
		"tp.bind('Meta+Shift+l', function() tp.lock('swaylock -f') end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "lock_gate",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	/* Unlocked: all three bindings fire. */
	lt_reset_spawn_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'a', false));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'b', false));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'c', false));
	CHECK(lt_spawn_log_count == 3);

	/* Locked: only { locked = true } fires; normal and explicit-false are gated. */
	lt_reset_spawn_log();
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'a', true));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'b', true));
	CHECK(!tp_lua_handle_key(lua, TP_MOD_META, 'c', true));
	CHECK(lt_spawn_log_count == 1 && strcmp(lt_spawn_log[0], "locked-b") == 0);

	/* tp.lock argv and string forms invoke the lock handlers. */
	reset_lock_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'l', false));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'l', false));
	CHECK(lock_log_count == 2);
	CHECK(strcmp(lock_log[0], "argv:hyprlock|--immediate") == 0);
	CHECK(strcmp(lock_log[1], "sh:swaylock -f") == 0);

	/* Validation errors: bad options table, non-boolean locked, tp.lock at load. */
	const char *bad[] = {
		"tp.bind('Meta+q', function() end, 'not-a-table')",
		"tp.bind('Meta+q', function() end, { locked = 'yes' })",
		"tp.lock('hyprlock')",
		"tp.lock{'hyprlock'}",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad[i], strlen(bad[i]), "bad_lock",
								  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* Lock handlers survive tp_lua_reload_file. */
	char dir[] = "/tmp/tam-pane-lock-reload.XXXXXX";
	CHECK(mkdtemp(dir) != NULL);
	char cfg_path[256];
	snprintf(cfg_path, sizeof(cfg_path), "%s/init.lua", dir);
	CHECK(lt_write_text(cfg_path,
					 "tp.bind('Meta+l', function() tp.lock{'locker'} end)\n"));
	CHECK(tp_lua_reload_file(&lua, cfg_path, &out, err, sizeof(err)));
	reset_lock_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'l', false));
	CHECK(lock_log_count == 1 && strcmp(lock_log[0], "argv:locker") == 0);
	unlink(cfg_path);
	rmdir(dir);

	tp_lua_destroy(lua);
}

static char capture_log[8][128];
static size_t capture_log_count;

static void reset_capture_log(void) { capture_log_count = 0; }

static void mock_capture(const char *cmd, void *userdata) {
	(void)userdata;
	if (capture_log_count < 8)
		snprintf(capture_log[capture_log_count++], 128, "sh:%s", cmd);
}

static void mock_capture_argv(const char *const argv[], void *userdata) {
	(void)userdata;
	if (capture_log_count >= 8)
		return;
	char *dst = capture_log[capture_log_count++];
	size_t pos = (size_t)snprintf(dst, 128, "argv:");
	for (size_t i = 0; argv[i] && pos + 2 < 128; i++)
		pos += (size_t)snprintf(dst + pos, 128 - pos, "%s%s", i ? "|" : "",
								argv[i]);
}

void lt_test_capture_launcher(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_capture_fn(lua, mock_capture, NULL);
	tp_lua_set_capture_argv_fn(lua, mock_capture_argv, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	char err[256] = {0};

	const char *cfg =
		"tp.bind('Meta+s', function() tp.capture{'grim', '/tmp/shot.png'} end)\n"
		"tp.bind('Meta+Shift+s', function() tp.capture('grim out.png') end)\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "capture_cfg",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));

	reset_capture_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 's', false));
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 's', false));
	CHECK(capture_log_count == 2);
	CHECK(strcmp(capture_log[0], "argv:grim|/tmp/shot.png") == 0);
	CHECK(strcmp(capture_log[1], "sh:grim out.png") == 0);

	/* tp.capture refused at config load and rejects empty args. */
	const char *bad[] = {
		"tp.capture('grim')",
		"tp.capture{'grim'}",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad[i], strlen(bad[i]), "bad_capture",
								  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	/* Capture handlers survive tp_lua_reload_file. */
	char dir[] = "/tmp/tam-pane-cap-reload.XXXXXX";
	CHECK(mkdtemp(dir) != NULL);
	char cfg_path[256];
	snprintf(cfg_path, sizeof(cfg_path), "%s/init.lua", dir);
	CHECK(lt_write_text(cfg_path,
					 "tp.bind('Meta+s', function() tp.capture{'grim'} end)\n"));
	CHECK(tp_lua_reload_file(&lua, cfg_path, &out, err, sizeof(err)));
	reset_capture_log();
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 's', false));
	CHECK(capture_log_count == 1 && strcmp(capture_log[0], "argv:grim") == 0);
	unlink(cfg_path);
	rmdir(dir);

	tp_lua_destroy(lua);
}

void lt_test_layouts_and_scratchpad(void) {
	struct tp_lua *lua = tp_lua_create();
	CHECK(lua != NULL);
	tp_lua_set_action_fn(lua, lt_mock_action, NULL);

	struct tp_settings base, out;
	tp_settings_defaults(&base);
	out = base;
	char err[256] = {0};

	/* Valid layout config + dispatchers + scratchpad rule */
	const char *cfg =
		"tp.config{\n"
		"  layout = 'scroller',\n"
		"  master_ratio = 0.65,\n"
		"  master_count = 2,\n"
		"  scroller_width = 0.75,\n"
		"}\n"
		"tp.bind('Meta+m', tp.dsp.layout('set', 'master'))\n"
		"tp.bind('Meta+Shift+m', tp.dsp.layout('nmaster', 1))\n"
		"tp.rule{ match = { app_id = '^notes$' }, scratchpad = true }\n";
	CHECK(tp_lua_exec_string(lua, cfg, strlen(cfg), "layout_cfg",
							 TP_LUA_CONFIG_MAX_INSTRUCTIONS,
							 TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
							 sizeof(err)));
	CHECK(out.layout == 2); /* TP_LAYOUT_SCROLLER */
	CHECK(out.master_ratio > 0.64f && out.master_ratio < 0.66f);
	CHECK(out.master_count == 2);
	CHECK(out.scroller_width > 0.74f && out.scroller_width < 0.76f);

	/* Default bindings: Meta+Space, Meta+Shift+Space, Meta+minus, Meta+Shift+minus */
	lt_action_count = 0;
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_space, false));
	CHECK(lt_action_count == 1 &&
		  lt_last_action.kind == TP_ACT_LAYOUT_CYCLE && lt_last_action.dir == 1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, TAM_KEYSYM_space,
							false));
	CHECK(lt_action_count == 2 &&
		  lt_last_action.kind == TP_ACT_LAYOUT_CYCLE && lt_last_action.dir == -1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, TAM_KEYSYM_minus, false));
	CHECK(lt_action_count == 3 &&
		  lt_last_action.kind == TP_ACT_SCRATCHPAD_TOGGLE);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, TAM_KEYSYM_minus,
							false));
	CHECK(lt_action_count == 4 &&
		  lt_last_action.kind == TP_ACT_SCRATCHPAD_MOVE);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META, 'm', false));
	CHECK(lt_action_count == 5 &&
		  lt_last_action.kind == TP_ACT_LAYOUT_SET && lt_last_action.dir == 1);
	CHECK(tp_lua_handle_key(lua, TP_MOD_META | TP_MOD_SHIFT, 'm', false));
	CHECK(lt_action_count == 6 &&
		  lt_last_action.kind == TP_ACT_LAYOUT_NMASTER &&
		  lt_last_action.dir == 1);

	/* Scratchpad rule evaluation */
	struct tp_rule_result r = {0};
	CHECK(tp_lua_eval_rules(lua, "notes", "scratch", &r));
	CHECK(r.matched && r.has_scratchpad && r.scratchpad);

	/* Invalid config and dispatcher arguments rejected */
	const char *bad[] = {
		"tp.config{ layout = 'grid' }",
		"tp.config{ master_ratio = 0.01 }",
		"tp.config{ master_count = 0 }",
		"tp.config{ scroller_width = 1.5 }",
		"tp.dsp.layout('set', 'bogus')",
		"tp.dsp.layout('nmaster', 0)",
		"tp.dsp.scratchpad('drop')",
		"tp.rule{ match = { app_id = 'a' }, scratchpad = 'yes' }",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		CHECK(!tp_lua_exec_string(lua, bad[i], strlen(bad[i]), "bad_layout",
								  TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, &base, &out, err,
								  sizeof(err)));
	}

	tp_lua_destroy(lua);
}
