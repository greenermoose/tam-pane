/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lua_bindings_private.h"

static int push_dispatcher(lua_State *L, const struct tp_action *act) {
	struct tp_action *ud = lua_newuserdatauv(L, sizeof(*ud), 0);
	*ud = *act;
	luaL_setmetatable(L, TP_DSP_MT);
	return 1;
}

static enum tp_dir check_cardinal_dir(lua_State *L, int idx, const char *fn) {
	const char *s = luaL_checkstring(L, idx);
	if (strcmp(s, "left") == 0)
		return TP_DIR_LEFT;
	if (strcmp(s, "right") == 0)
		return TP_DIR_RIGHT;
	if (strcmp(s, "up") == 0)
		return TP_DIR_UP;
	if (strcmp(s, "down") == 0)
		return TP_DIR_DOWN;
	return (enum tp_dir)luaL_error(
		L, "tp.dsp.%s: expected 'left', 'right', 'up', or 'down'", fn);
}

static int check_cycle_dir(lua_State *L, int idx, const char *fn) {
	const char *s = luaL_checkstring(L, idx);
	if (strcmp(s, "next") == 0)
		return +1;
	if (strcmp(s, "prev") == 0)
		return -1;
	return luaL_error(L, "tp.dsp.%s: expected 'next' or 'prev'", fn);
}

static int l_dsp_spawn(lua_State *L) {
	size_t len = 0;
	const char *cmd = luaL_checklstring(L, 1, &len);
	if (len == 0)
		return luaL_error(L, "tp.dsp.spawn: command must not be empty");
	struct tp_action act = {.kind = TP_ACT_SPAWN};
	if (!lua_isnoneornil(L, 2)) {
		luaL_checktype(L, 2, LUA_TBOOLEAN);
		act.append_target = lua_toboolean(L, 2);
	}
	if (len >= sizeof(act.cmd))
		return luaL_error(L, "tp.dsp.spawn: command too long (max %d bytes)",
						  (int)(sizeof(act.cmd) - 1));
	memcpy(act.cmd, cmd, len + 1);
	return push_dispatcher(L, &act);
}

static int l_dsp_terminal(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_TERMINAL};
	return push_dispatcher(L, &act);
}

static int l_dsp_close(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_CLOSE};
	return push_dispatcher(L, &act);
}

static int l_dsp_quit(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_QUIT};
	return push_dispatcher(L, &act);
}

static int l_dsp_focus(lua_State *L) {
	const char *s = luaL_checkstring(L, 1);
	struct tp_action act = {0};
	if (strcmp(s, "next") == 0) {
		act.kind = TP_ACT_FOCUS;
		act.dir = +1;
	} else if (strcmp(s, "prev") == 0) {
		act.kind = TP_ACT_FOCUS;
		act.dir = -1;
	} else if (strcmp(s, "left") == 0) {
		act.kind = TP_ACT_FOCUS_DIR;
		act.dir = TP_DIR_LEFT;
	} else if (strcmp(s, "right") == 0) {
		act.kind = TP_ACT_FOCUS_DIR;
		act.dir = TP_DIR_RIGHT;
	} else if (strcmp(s, "up") == 0) {
		act.kind = TP_ACT_FOCUS_DIR;
		act.dir = TP_DIR_UP;
	} else if (strcmp(s, "down") == 0) {
		act.kind = TP_ACT_FOCUS_DIR;
		act.dir = TP_DIR_DOWN;
	} else {
		return luaL_error(
			L, "tp.dsp.focus: expected 'next', 'prev', 'left', 'right', 'up', or 'down'");
	}
	return push_dispatcher(L, &act);
}

static int l_dsp_send_key(lua_State *L) {
	const char *chord = luaL_checkstring(L, 1);
	struct tp_key_spec spec;
	char err[128] = {0};
	if (!tp_binding_parse_chord(chord, &spec, err, sizeof(err)) ||
		spec.sym == TP_KEYSYM_NoSymbol)
		return luaL_error(L, "tp.dsp.send_key: %s",
						  err[0] ? err : "expected modifier+keysym chord");
	struct tp_action act = {
		.kind = TP_ACT_SEND_KEY,
		.mods = spec.mods,
		.sym = spec.sym,
	};
	return push_dispatcher(L, &act);
}

static int l_dsp_capture(lua_State *L) {
	size_t len = 0;
	const char *cmd = luaL_checklstring(L, 1, &len);
	if (len == 0)
		return luaL_error(L, "tp.dsp.capture: command must not be empty");
	struct tp_action act = {.kind = TP_ACT_CAPTURE};
	if (len >= sizeof(act.cmd))
		return luaL_error(L, "tp.dsp.capture: command too long (max %d bytes)",
						  (int)(sizeof(act.cmd) - 1));
	memcpy(act.cmd, cmd, len + 1);
	return push_dispatcher(L, &act);
}

static int l_dsp_mouse_move(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_MOUSE_MOVE};
	if (!lua_isnoneornil(L, 1)) {
		size_t len;
		const char *background = luaL_checklstring(L, 1, &len);
		if (len >= sizeof(act.cmd))
			return luaL_error(L, "tp.dsp.mouse_move: background command too long");
		memcpy(act.cmd, background, len + 1);
	}
	return push_dispatcher(L, &act);
}

static int l_dsp_mouse_resize(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_MOUSE_RESIZE};
	return push_dispatcher(L, &act);
}

static int l_dsp_swap(lua_State *L) {
	struct tp_action act = {
		.kind = TP_ACT_SWAP,
		.dir = (int)check_cardinal_dir(L, 1, "swap"),
	};
	return push_dispatcher(L, &act);
}

static int l_dsp_move(lua_State *L) {
	struct tp_action act = {
		.kind = TP_ACT_MOVE,
		.dir = (int)check_cardinal_dir(L, 1, "move"),
	};
	return push_dispatcher(L, &act);
}

static int l_dsp_resize(lua_State *L) {
	struct tp_action act = {
		.kind = TP_ACT_RESIZE,
		.dir = (int)check_cardinal_dir(L, 1, "resize"),
		.step = 0,
	};
	if (!lua_isnoneornil(L, 2)) {
		if (lua_type(L, 2) != LUA_TNUMBER || !lua_isinteger(L, 2))
			return luaL_error(L, "tp.dsp.resize: step must be an integer");
		lua_Integer step = lua_tointeger(L, 2);
		if (step < 1 || step > 500)
			return luaL_error(L, "tp.dsp.resize: step out of range [1, 500]");
		act.step = (int32_t)step;
	}
	return push_dispatcher(L, &act);
}

static int l_dsp_toggle_float(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_TOGGLE_FLOAT};
	return push_dispatcher(L, &act);
}

static int l_dsp_toggle_fullscreen(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_TOGGLE_FULLSCREEN};
	return push_dispatcher(L, &act);
}

static int l_dsp_tag(lua_State *L) {
	const char *op = luaL_checkstring(L, 1);
	struct tp_action act = {0};
	if (strcmp(op, "back") == 0) {
		act.kind = TP_ACT_TAG_BACK;
		return push_dispatcher(L, &act);
	}
	if (strcmp(op, "view") == 0) {
		act.kind = TP_ACT_TAG_VIEW;
	} else if (strcmp(op, "toggle_view") == 0) {
		act.kind = TP_ACT_TAG_TOGGLE_VIEW;
	} else if (strcmp(op, "move") == 0) {
		act.kind = TP_ACT_TAG_MOVE;
	} else if (strcmp(op, "toggle_client") == 0) {
		act.kind = TP_ACT_TAG_TOGGLE_CLIENT;
	} else {
		return luaL_error(
			L, "tp.dsp.tag: expected 'view', 'toggle_view', 'move', "
			   "'toggle_client', or 'back'");
	}
	act.tag = (unsigned int)tp_lua_check_int(L, 2, "tp.dsp.tag", 1,
											 (int32_t)TP_TAG_COUNT);
	return push_dispatcher(L, &act);
}

static int l_dsp_monitor(lua_State *L) {
	const char *op = luaL_checkstring(L, 1);
	struct tp_action act = {0};
	if (strcmp(op, "enable") == 0 || strcmp(op, "disable") == 0) {
		size_t len = 0;
		const char *target = luaL_checklstring(L, 2, &len);
		if (len == 0 || len >= sizeof(act.cmd))
			return luaL_error(L, "tp.dsp.monitor: invalid output name");
		act.kind = TP_ACT_MONITOR_ENABLE;
		act.dir = strcmp(op, "enable") == 0 ? 1 : 0;
		memcpy(act.cmd, target, len + 1);
		return push_dispatcher(L, &act);
	}
	if (strcmp(op, "focus") == 0)
		act.kind = TP_ACT_MONITOR_FOCUS;
	else if (strcmp(op, "move") == 0)
		act.kind = TP_ACT_MONITOR_MOVE;
	else
		return luaL_error(
			L, "tp.dsp.monitor: expected 'focus', 'move', 'enable', or 'disable'");
	act.dir = check_cycle_dir(L, 2, "monitor");
	return push_dispatcher(L, &act);
}

static int l_dsp_reload(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_RELOAD};
	return push_dispatcher(L, &act);
}

static int l_dsp_layout(lua_State *L) {
	const char *op = luaL_checkstring(L, 1);
	struct tp_action act = {0};
	if (strcmp(op, "set") == 0) {
		const char *name = luaL_checkstring(L, 2);
		enum tp_layout_kind kind;
		if (!tp_layout_kind_from_name(name, &kind))
			return luaL_error(
				L, "tp.dsp.layout: expected 'dwindle', 'master', 'scroller', "
				   "or 'monocle'");
		act.kind = TP_ACT_LAYOUT_SET;
		act.dir = (int)kind;
		return push_dispatcher(L, &act);
	}
	if (strcmp(op, "next") == 0) {
		act.kind = TP_ACT_LAYOUT_CYCLE;
		act.dir = 1;
		return push_dispatcher(L, &act);
	}
	if (strcmp(op, "prev") == 0) {
		act.kind = TP_ACT_LAYOUT_CYCLE;
		act.dir = -1;
		return push_dispatcher(L, &act);
	}
	if (strcmp(op, "nmaster") == 0) {
		int32_t d = tp_lua_check_int(L, 2, "tp.dsp.layout", -8, 8);
		if (d == 0)
			return luaL_error(L, "tp.dsp.layout: nmaster delta must be non-zero");
		act.kind = TP_ACT_LAYOUT_NMASTER;
		act.dir = (int)d;
		return push_dispatcher(L, &act);
	}
	return luaL_error(
		L, "tp.dsp.layout: expected 'set', 'next', 'prev', or 'nmaster'");
}

static int l_dsp_scratchpad(lua_State *L) {
	const char *op = luaL_checkstring(L, 1);
	struct tp_action act = {0};
	if (strcmp(op, "toggle") == 0)
		act.kind = TP_ACT_SCRATCHPAD_TOGGLE;
	else if (strcmp(op, "move") == 0)
		act.kind = TP_ACT_SCRATCHPAD_MOVE;
	else
		return luaL_error(L, "tp.dsp.scratchpad: expected 'toggle' or 'move'");
	return push_dispatcher(L, &act);
}

static int l_dsp_gamma(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_GAMMA};
	if (lua_type(L, 1) == LUA_TSTRING) {
		const char *s = lua_tostring(L, 1);
		if (strcmp(s, "reset") == 0 || strcmp(s, "off") == 0) {
			act.gamma_temp = TP_GAMMA_TEMP_IDENTITY;
			return push_dispatcher(L, &act);
		}
		return luaL_error(
			L, "tp.dsp.gamma: expected Kelvin (%d..%d) or 'reset'",
			TP_GAMMA_TEMP_MIN, TP_GAMMA_TEMP_MAX);
	}
	int32_t k = tp_lua_check_int(L, 1, "tp.dsp.gamma", TP_GAMMA_TEMP_MIN,
								 TP_GAMMA_TEMP_MAX);
	act.gamma_temp = (uint32_t)k;
	return push_dispatcher(L, &act);
}

static int l_dsp_freeze(lua_State *L) {
	const char *mode = luaL_checkstring(L, 1);
	struct tp_action act = {.kind = TP_ACT_FREEZE};
	if (strcmp(mode, "on") == 0)
		act.dir = 1;
	else if (strcmp(mode, "off") == 0)
		act.dir = 0;
	else
		return luaL_error(L, "tp.dsp.freeze: expected 'on' or 'off'");
	return push_dispatcher(L, &act);
}

static int l_dsp_pin(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_PIN, .dir = -1};
	if (!lua_isnoneornil(L, 1)) {
		const char *mode = luaL_checkstring(L, 1);
		if (strcmp(mode, "on") == 0)
			act.dir = 1;
		else if (strcmp(mode, "off") == 0)
			act.dir = 0;
		else if (strcmp(mode, "toggle") == 0)
			act.dir = -1;
		else
			return luaL_error(L, "tp.dsp.pin: expected 'on', 'off', or 'toggle'");
	}
	return push_dispatcher(L, &act);
}

static int l_dsp_center(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_CENTER};
	return push_dispatcher(L, &act);
}

static int l_dsp_raise(lua_State *L) {
	struct tp_action act = {.kind = TP_ACT_RAISE};
	return push_dispatcher(L, &act);
}

static int l_dsp_call(lua_State *L) {
	struct tp_action *act = luaL_checkudata(L, 1, TP_DSP_MT);
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || lua->staging || lua->staging_binds)
		return luaL_error(L, "dispatcher cannot run while loading config");
	if (!lua->action_fn)
		return luaL_error(L, "dispatcher has no active compositor target");
	lua->action_fn(act, lua->action_userdata);
	return 0;
}

static int l_dsp_tostring(lua_State *L) {
	struct tp_action *act = luaL_checkudata(L, 1, TP_DSP_MT);
	lua_pushfstring(L, "tp.dispatcher(%d)", (int)act->kind);
	return 1;
}

/* ---- tp.bind / tp.unbind / tp.clear_binds ---- */

static const luaL_Reg dsp_funcs[] = {
	{"spawn", l_dsp_spawn},
	{"terminal", l_dsp_terminal},
	{"close", l_dsp_close},
	{"quit", l_dsp_quit},
	{"focus", l_dsp_focus},
	{"send_key", l_dsp_send_key},
	{"capture", l_dsp_capture},
	{"mouse_move", l_dsp_mouse_move},
	{"mouse_resize", l_dsp_mouse_resize},
	{"swap", l_dsp_swap},
	{"move", l_dsp_move},
	{"resize", l_dsp_resize},
	{"toggle_float", l_dsp_toggle_float},
	{"toggle_fullscreen", l_dsp_toggle_fullscreen},
	{"tag", l_dsp_tag},
	{"monitor", l_dsp_monitor},
	{"reload", l_dsp_reload},
	{"layout", l_dsp_layout},
	{"scratchpad", l_dsp_scratchpad},
	{"gamma", l_dsp_gamma},
	{"freeze", l_dsp_freeze},
	{"pin", l_dsp_pin},
	{"center", l_dsp_center},
	{"raise", l_dsp_raise},
	{NULL, NULL},
};

void tp_lua_bindings_open(lua_State *L) {
	/* Dispatcher metatable. */
	luaL_newmetatable(L, TP_DSP_MT);
	lua_pushcfunction(L, l_dsp_call);
	lua_setfield(L, -2, "__call");
	lua_pushcfunction(L, l_dsp_tostring);
	lua_setfield(L, -2, "__tostring");
	lua_pop(L, 1);

	/* tp.bind, tp.unbind, tp.clear_binds, tp.mouse_bind, tp.mouse_unbind, tp.dsp. */
	lua_pushcfunction(L, tp_bind_lua_bind);
	lua_setfield(L, -2, "bind");
	lua_pushcfunction(L, tp_bind_lua_unbind);
	lua_setfield(L, -2, "unbind");
	lua_pushcfunction(L, tp_bind_lua_clear_binds);
	lua_setfield(L, -2, "clear_binds");
	lua_pushcfunction(L, tp_bind_lua_mouse_bind);
	lua_setfield(L, -2, "mouse_bind");
	lua_pushcfunction(L, tp_bind_lua_mouse_unbind);
	lua_setfield(L, -2, "mouse_unbind");

	luaL_newlib(L, dsp_funcs);
	lua_setfield(L, -2, "dsp");
}
