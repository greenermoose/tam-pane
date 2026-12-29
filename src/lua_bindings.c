/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lua_bindings_private.h"

static const char default_bindings_lua[] =
	"tp.bind('Meta+Return', tp.dsp.terminal())\n"
	"tp.bind('Meta+w', tp.dsp.close())\n"
	"tp.bind('Meta+Shift+e', tp.dsp.quit())\n"
	"tp.bind('Meta+Shift+r', tp.dsp.reload())\n"
	"tp.bind('Meta+j', tp.dsp.focus('next'))\n"
	"tp.bind('Meta+k', tp.dsp.focus('prev'))\n"
	"tp.bind('Meta+v', tp.dsp.toggle_float())\n"
	"tp.bind('Meta+f', tp.dsp.toggle_fullscreen())\n"
	"tp.bind('Meta+Space', tp.dsp.layout('next'))\n"
	"tp.bind('Meta+Shift+Space', tp.dsp.layout('prev'))\n"
	"tp.bind('Meta+minus', tp.dsp.scratchpad('toggle'))\n"
	"tp.bind('Meta+Shift+minus', tp.dsp.scratchpad('move'))\n"
	"tp.bind('Meta+Tab', tp.dsp.tag('back'))\n"
	"tp.bind('Meta+comma', tp.dsp.monitor('focus', 'prev'))\n"
	"tp.bind('Meta+period', tp.dsp.monitor('focus', 'next'))\n"
	"tp.bind('Meta+Shift+comma', tp.dsp.monitor('move', 'prev'))\n"
	"tp.bind('Meta+Shift+period', tp.dsp.monitor('move', 'next'))\n"
	"for _, d in ipairs({'left', 'right', 'up', 'down'}) do\n"
	"  local key = d:sub(1, 1):upper() .. d:sub(2)\n"
	"  tp.bind('Meta+Shift+' .. key, tp.dsp.swap(d))\n"
	"  tp.bind('Meta+Ctrl+' .. key, tp.dsp.move(d))\n"
	"  tp.bind('Meta+Alt+' .. key, tp.dsp.resize(d))\n"
	"end\n"
	"for i = 1, 9 do\n"
	"  local k = tostring(i)\n"
	"  tp.bind('Meta+' .. k, tp.dsp.tag('view', i))\n"
	"  tp.bind('Meta+Shift+' .. k, tp.dsp.tag('move', i))\n"
	"  tp.bind('Meta+Ctrl+' .. k, tp.dsp.tag('toggle_view', i))\n"
	"  tp.bind('Meta+Shift+Ctrl+' .. k, tp.dsp.tag('toggle_client', i))\n"
	"end\n"
	"tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
	"tp.mouse_bind('Meta+mouse:273', tp.dsp.mouse_resize())\n";

static void bind_list_clear(lua_State *L, struct tp_lua_bind_list *list) {
	if (L && list->items) {
		for (size_t i = 0; i < list->len; i++) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
		}
	}
	free(list->items);
	list->items = NULL;
	list->len = 0;
	list->cap = 0;
	list->has_unmodified = false;
}

static void bind_list_recalc_unmodified(struct tp_lua_bind_list *list) {
	list->has_unmodified = false;
	for (size_t i = 0; i < list->len; i++) {
		if (list->items[i].mods == 0) {
			list->has_unmodified = true;
			return;
		}
	}
}

static bool bind_list_clone(lua_State *L, const struct tp_lua_bind_list *src,
							struct tp_lua_bind_list *dst) {
	bind_list_clear(L, dst);
	if (src->len == 0)
		return true;

	dst->items = calloc(src->len, sizeof(*dst->items));
	if (!dst->items)
		return false;
	dst->cap = src->len;

	for (size_t i = 0; i < src->len; i++) {
		dst->items[i] = src->items[i];
		if (src->items[i].is_lua && src->items[i].lua_ref != LUA_NOREF) {
			lua_rawgeti(L, LUA_REGISTRYINDEX, src->items[i].lua_ref);
			dst->items[i].lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		} else {
			dst->items[i].lua_ref = LUA_NOREF;
		}
		dst->len = i + 1;
	}
	dst->has_unmodified = src->has_unmodified;
	return true;
}

static bool bind_list_set(lua_State *L, struct tp_lua_bind_list *list,
						  const struct tp_lua_binding *entry) {
	for (size_t i = 0; i < list->len; i++) {
		if (list->items[i].mods == entry->mods &&
			list->items[i].sym == entry->sym &&
			list->items[i].keycode == entry->keycode &&
			list->items[i].on_release == entry->on_release) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
			list->items[i] = *entry;
			if (entry->mods == 0)
				list->has_unmodified = true;
			return true;
		}
	}

	if (list->len == list->cap) {
		size_t next_cap = list->cap ? list->cap * 2 : 64;
		struct tp_lua_binding *grown =
			realloc(list->items, next_cap * sizeof(*grown));
		if (!grown)
			return false;
		list->items = grown;
		list->cap = next_cap;
	}
	list->items[list->len++] = *entry;
	if (entry->mods == 0)
		list->has_unmodified = true;
	return true;
}

static bool bind_list_remove(lua_State *L, struct tp_lua_bind_list *list,
							 uint32_t mods, tp_keysym_t sym,
							 uint32_t keycode) {
	bool any = false;
	size_t i = 0;
	while (i < list->len) {
		if (list->items[i].mods == mods && list->items[i].sym == sym &&
			list->items[i].keycode == keycode) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
			if (i + 1 < list->len)
				memmove(&list->items[i], &list->items[i + 1],
						(list->len - i - 1) * sizeof(*list->items));
			list->len--;
			any = true;
		} else {
			i++;
		}
	}
	if (any && mods == 0)
		bind_list_recalc_unmodified(list);
	return any;
}

static void mouse_list_clear(lua_State *L, struct tp_lua_mouse_list *list) {
	if (L && list->items) {
		for (size_t i = 0; i < list->len; i++) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
		}
	}
	free(list->items);
	list->items = NULL;
	list->len = 0;
	list->cap = 0;
}

static bool mouse_list_clone(lua_State *L, const struct tp_lua_mouse_list *src,
							 struct tp_lua_mouse_list *dst) {
	mouse_list_clear(L, dst);
	if (src->len == 0)
		return true;
	dst->items = calloc(src->len, sizeof(*dst->items));
	if (!dst->items)
		return false;
	dst->cap = src->len;
	for (size_t i = 0; i < src->len; i++) {
		dst->items[i] = src->items[i];
		if (src->items[i].is_lua && src->items[i].lua_ref != LUA_NOREF) {
			lua_rawgeti(L, LUA_REGISTRYINDEX, src->items[i].lua_ref);
			dst->items[i].lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
		} else {
			dst->items[i].lua_ref = LUA_NOREF;
		}
		dst->len = i + 1;
	}
	return true;
}

static bool mouse_list_set(lua_State *L, struct tp_lua_mouse_list *list,
						   const struct tp_lua_mouse_binding *entry) {
	for (size_t i = 0; i < list->len; i++) {
		if (list->items[i].mods == entry->mods &&
			list->items[i].button == entry->button) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
			list->items[i] = *entry;
			return true;
		}
	}
	if (list->len == list->cap) {
		size_t next_cap = list->cap ? list->cap * 2 : 16;
		struct tp_lua_mouse_binding *grown =
			realloc(list->items, next_cap * sizeof(*grown));
		if (!grown)
			return false;
		list->items = grown;
		list->cap = next_cap;
	}
	list->items[list->len++] = *entry;
	return true;
}

static bool mouse_list_remove(lua_State *L, struct tp_lua_mouse_list *list,
							  uint32_t mods, uint32_t button) {
	for (size_t i = 0; i < list->len; i++) {
		if (list->items[i].mods == mods && list->items[i].button == button) {
			if (list->items[i].is_lua && list->items[i].lua_ref != LUA_NOREF)
				luaL_unref(L, LUA_REGISTRYINDEX, list->items[i].lua_ref);
			if (i + 1 < list->len)
				memmove(&list->items[i], &list->items[i + 1],
						(list->len - i - 1) * sizeof(*list->items));
			list->len--;
			return true;
		}
	}
	return false;
}

/* ---- Dispatcher userdata & constructors (tp.dsp.*) ---- */

int tp_bind_lua_bind(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_binds)
		return luaL_error(L, "tp.bind can only be called while loading config");

	const char *chord = luaL_checkstring(L, 1);
	struct tp_key_spec spec;
	char err[128] = {0};
	if (!tp_binding_parse_chord(chord, &spec, err, sizeof(err)))
		return luaL_error(L, "tp.bind: %s", err);

	struct tp_lua_binding entry = {
		.mods = spec.mods,
		.sym = spec.sym,
		.keycode = spec.keycode,
		.lua_ref = LUA_NOREF,
	};

	if (!lua_isnoneornil(L, 3)) {
		if (lua_type(L, 3) != LUA_TTABLE)
			return luaL_error(L, "tp.bind: options (argument 3) must be a table");
		lua_pushnil(L);
		while (lua_next(L, 3) != 0) {
			if (lua_type(L, -2) != LUA_TSTRING)
				return luaL_error(L, "tp.bind: option keys must be strings");
			const char *k = lua_tostring(L, -2);
			if (strcmp(k, "locked") == 0) {
				if (lua_type(L, -1) != LUA_TBOOLEAN)
					return luaL_error(L, "tp.bind: locked must be a boolean");
				entry.allow_locked = lua_toboolean(L, -1) != 0;
			} else if (strcmp(k, "release") == 0) {
				if (lua_type(L, -1) != LUA_TBOOLEAN)
					return luaL_error(L, "tp.bind: release must be a boolean");
				entry.on_release = lua_toboolean(L, -1) != 0;
			} else if (strcmp(k, "desc") == 0) {
				if (lua_type(L, -1) != LUA_TSTRING)
					return luaL_error(L, "tp.bind: desc must be a string");
				snprintf(entry.desc, sizeof(entry.desc), "%s",
						 lua_tostring(L, -1));
			} else {
				tam_log_warn("tp.bind: unknown option '%s' ignored", k);
			}
			lua_pop(L, 1);
		}
	}

	struct tp_action *dsp = luaL_testudata(L, 2, TP_DSP_MT);
	if (dsp) {
		entry.is_lua = false;
		entry.action = *dsp;
	} else if (lua_isfunction(L, 2)) {
		entry.is_lua = true;
		lua_pushvalue(L, 2);
		entry.lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
	} else {
		return luaL_error(
			L, "tp.bind: expected a tp.dispatcher or function as argument 2");
	}

	if (!bind_list_set(L, &lua->staged_binds, &entry)) {
		if (entry.is_lua && entry.lua_ref != LUA_NOREF)
			luaL_unref(L, LUA_REGISTRYINDEX, entry.lua_ref);
		return luaL_error(L, "tp.bind: out of memory");
	}
	return 0;
}

int tp_bind_lua_unbind(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_binds)
		return luaL_error(L, "tp.unbind can only be called while loading config");

	const char *chord = luaL_checkstring(L, 1);
	struct tp_key_spec spec;
	char err[128] = {0};
	if (!tp_binding_parse_chord(chord, &spec, err, sizeof(err)))
		return luaL_error(L, "tp.unbind: %s", err);

	bool removed =
		bind_list_remove(L, &lua->staged_binds, spec.mods, spec.sym, spec.keycode);
	lua_pushboolean(L, removed);
	return 1;
}

int tp_bind_lua_mouse_bind(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_binds)
		return luaL_error(
			L, "tp.mouse_bind can only be called while loading config");

	const char *chord = luaL_checkstring(L, 1);
	struct tp_mouse_spec spec;
	char err[128] = {0};
	if (!tp_binding_parse_mouse(chord, &spec, err, sizeof(err)))
		return luaL_error(L, "tp.mouse_bind: %s", err);

	struct tp_lua_mouse_binding entry = {
		.mods = spec.mods,
		.button = spec.button,
		.lua_ref = LUA_NOREF,
	};

	if (!lua_isnoneornil(L, 3)) {
		if (lua_type(L, 3) != LUA_TTABLE)
			return luaL_error(L, "tp.mouse_bind: options must be a table");
		lua_pushnil(L);
		while (lua_next(L, 3) != 0) {
			if (lua_type(L, -2) != LUA_TSTRING)
				return luaL_error(L, "tp.mouse_bind: option keys must be strings");
			const char *k = lua_tostring(L, -2);
			if (strcmp(k, "locked") == 0) {
				if (lua_type(L, -1) != LUA_TBOOLEAN)
					return luaL_error(L, "tp.mouse_bind: locked must be a boolean");
				entry.allow_locked = lua_toboolean(L, -1) != 0;
			} else if (strcmp(k, "desc") == 0) {
				if (lua_type(L, -1) != LUA_TSTRING)
					return luaL_error(L, "tp.mouse_bind: desc must be a string");
				snprintf(entry.desc, sizeof(entry.desc), "%s",
						 lua_tostring(L, -1));
			}
			lua_pop(L, 1);
		}
	}

	struct tp_action *dsp = luaL_testudata(L, 2, TP_DSP_MT);
	if (dsp) {
		entry.is_lua = false;
		entry.action = *dsp;
	} else if (lua_isfunction(L, 2)) {
		entry.is_lua = true;
		lua_pushvalue(L, 2);
		entry.lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
	} else {
		return luaL_error(
			L, "tp.mouse_bind: expected a tp.dispatcher or function");
	}

	if (!mouse_list_set(L, &lua->staged_mouse_binds, &entry)) {
		if (entry.is_lua && entry.lua_ref != LUA_NOREF)
			luaL_unref(L, LUA_REGISTRYINDEX, entry.lua_ref);
		return luaL_error(L, "tp.mouse_bind: out of memory");
	}
	return 0;
}

int tp_bind_lua_mouse_unbind(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_binds)
		return luaL_error(
			L, "tp.mouse_unbind can only be called while loading config");

	const char *chord = luaL_checkstring(L, 1);
	struct tp_mouse_spec spec;
	char err[128] = {0};
	if (!tp_binding_parse_mouse(chord, &spec, err, sizeof(err)))
		return luaL_error(L, "tp.mouse_unbind: %s", err);

	bool removed =
		mouse_list_remove(L, &lua->staged_mouse_binds, spec.mods, spec.button);
	lua_pushboolean(L, removed);
	return 1;
}

int tp_bind_lua_clear_binds(lua_State *L) {
	struct tp_lua *lua = tp_lua_from_state(L);
	if (!lua || !lua->staging_binds)
		return luaL_error(
			L, "tp.clear_binds can only be called while loading config");
	bind_list_clear(L, &lua->staged_binds);
	return 0;
}

bool tp_lua_bindings_stage_begin(struct tp_lua *lua) {
	if (!bind_list_clone(lua->L, &lua->active_binds, &lua->staged_binds))
		return false;
	if (!mouse_list_clone(lua->L, &lua->active_mouse_binds,
						  &lua->staged_mouse_binds)) {
		bind_list_clear(lua->L, &lua->staged_binds);
		return false;
	}
	lua->staging_binds = true;
	return true;
}

void tp_lua_bindings_stage_commit(struct tp_lua *lua) {
	lua->staging_binds = false;
	bind_list_clear(lua->L, &lua->active_binds);
	lua->active_binds = lua->staged_binds;
	lua->staged_binds = (struct tp_lua_bind_list){0};
	mouse_list_clear(lua->L, &lua->active_mouse_binds);
	lua->active_mouse_binds = lua->staged_mouse_binds;
	lua->staged_mouse_binds = (struct tp_lua_mouse_list){0};
}

void tp_lua_bindings_stage_abort(struct tp_lua *lua) {
	lua->staging_binds = false;
	bind_list_clear(lua->L, &lua->staged_binds);
	mouse_list_clear(lua->L, &lua->staged_mouse_binds);
}

void tp_lua_bindings_finish(struct tp_lua *lua) {
	if (!lua)
		return;
	bind_list_clear(lua->L, &lua->staged_binds);
	bind_list_clear(lua->L, &lua->active_binds);
	mouse_list_clear(lua->L, &lua->staged_mouse_binds);
	mouse_list_clear(lua->L, &lua->active_mouse_binds);
	lua->staging_binds = false;
}

bool tp_lua_bindings_load_defaults(struct tp_lua *lua) {
	lua_State *L = lua->L;
	int top = lua_gettop(L);

	if (!tp_lua_bindings_stage_begin(lua))
		return false;

	int rc = luaL_loadbufferx(L, default_bindings_lua,
							  sizeof(default_bindings_lua) - 1,
							  "default_bindings", "t");
	if (rc == LUA_OK) {
		rc = tp_lua_guarded_pcall(lua, 0, 0, TP_LUA_CONFIG_MAX_INSTRUCTIONS,
								  TP_LUA_CONFIG_TIMEOUT_MS, "default_bindings");
	}
	if (rc != LUA_OK) {
		tam_log_error("failed to load default Lua bindings: %s",
					  lua_tostring(L, -1));
		tp_lua_bindings_stage_abort(lua);
		lua_settop(L, top);
		return false;
	}

	tp_lua_bindings_stage_commit(lua);
	lua_settop(L, top);
	return true;
}

void tp_lua_set_action_fn(struct tp_lua *lua, tp_lua_action_fn fn,
						  void *userdata) {
	if (!lua)
		return;
	lua->action_fn = fn;
	lua->action_userdata = userdata;
}

size_t tp_lua_find_key_binding(const struct tp_lua *lua, uint32_t mods,
							   tp_keysym_t sym, uint32_t keycode,
							   bool released, bool locked) {
	if (!lua || !lua->L)
		return SIZE_MAX;

	tam_keysym_t key = tam_keysym_to_lower(sym);
	for (size_t i = 0; i < lua->active_binds.len; i++) {
		const struct tp_lua_binding *b = &lua->active_binds.items[i];
		if (b->on_release != released || b->mods != mods)
			continue;
		bool matches = b->keycode ? b->keycode == keycode
								   : key != TP_KEYSYM_NoSymbol && b->sym == key;
		if (matches)
			return !locked || b->allow_locked ? i : SIZE_MAX;
	}
	return SIZE_MAX;
}

bool tp_lua_handle_key_ex(struct tp_lua *lua, uint32_t mods, tp_keysym_t sym,
						  uint32_t keycode, bool released, bool locked) {
	size_t idx = tp_lua_find_key_binding(lua, mods, sym, keycode, released, locked);
	return tp_lua_run_bind_index(lua, idx, locked);
}

bool tp_lua_handle_key(struct tp_lua *lua, uint32_t mods, tp_keysym_t sym,
					   bool locked) {
	return tp_lua_handle_key_ex(lua, mods, sym, 0, false, locked);
}

bool tp_lua_handle_mouse(struct tp_lua *lua, uint32_t mods, uint32_t button,
						 bool locked, struct tp_action *out_grab) {
	if (!lua || !lua->L)
		return false;
	const struct tp_lua_mouse_binding *found = NULL;
	for (size_t i = 0; i < lua->active_mouse_binds.len; i++) {
		const struct tp_lua_mouse_binding *b = &lua->active_mouse_binds.items[i];
		if (b->mods == mods && b->button == button) {
			found = b;
			break;
		}
	}
	if (!found || (locked && !found->allow_locked))
		return false;
	if (!found->is_lua) {
		if (found->action.kind == TP_ACT_MOUSE_MOVE ||
			found->action.kind == TP_ACT_MOUSE_RESIZE) {
			if (out_grab)
				*out_grab = found->action;
			return true;
		}
		if (lua->action_fn)
			lua->action_fn(&found->action, lua->action_userdata);
		return true;
	}
	lua_State *L = lua->L;
	int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, found->lua_ref);
	int rc = tp_lua_guarded_pcall(lua, 0, 0, TP_LUA_CALLBACK_MAX_INSTRUCTIONS,
								  TP_LUA_CALLBACK_TIMEOUT_MS, "mouse_binding");
	if (rc != LUA_OK) {
		const char *msg = lua_tostring(L, -1);
		tam_log_error("lua mouse binding failed: %s",
					  msg ? msg : "unknown error");
	}
	lua_settop(L, top);
	return true;
}

size_t tp_lua_binding_count(const struct tp_lua *lua) {
	return lua ? lua->active_binds.len : 0;
}

void tp_lua_for_each_bind(const struct tp_lua *lua, tp_lua_bind_iter_fn fn,
						  void *userdata) {
	if (!lua || !fn)
		return;
	for (size_t i = 0; i < lua->active_binds.len; i++) {
		const struct tp_lua_binding *b = &lua->active_binds.items[i];
		struct tp_lua_bind_info info = {
			.mods = b->mods,
			.sym = b->sym,
			.keycode = b->keycode,
			.on_release = b->on_release,
			.allow_locked = b->allow_locked,
			.is_lua = b->is_lua,
			.action = b->action,
		};
		memcpy(info.desc, b->desc, sizeof(info.desc));
		fn(&info, userdata);
	}
}

bool tp_lua_get_bind_info(const struct tp_lua *lua, size_t idx,
						  struct tp_lua_bind_info *out) {
	if (!lua || !out || idx >= lua->active_binds.len)
		return false;
	const struct tp_lua_binding *b = &lua->active_binds.items[idx];
	memset(out, 0, sizeof(*out));
	out->mods = b->mods;
	out->sym = b->sym;
	out->keycode = b->keycode;
	out->on_release = b->on_release;
	out->allow_locked = b->allow_locked;
	out->is_lua = b->is_lua;
	out->action = b->action;
	memcpy(out->desc, b->desc, sizeof(out->desc));
	return true;
}

bool tp_lua_run_bind_index(struct tp_lua *lua, size_t idx, bool locked) {
	if (!lua || !lua->L || idx >= lua->active_binds.len)
		return false;
	const struct tp_lua_binding *found = &lua->active_binds.items[idx];
	if (locked && !found->allow_locked)
		return false;
	if (!found->is_lua) {
		if (lua->action_fn)
			lua->action_fn(&found->action, lua->action_userdata);
		return true;
	}
	lua_State *L = lua->L;
	int top = lua_gettop(L);
	lua_rawgeti(L, LUA_REGISTRYINDEX, found->lua_ref);
	int rc = tp_lua_guarded_pcall(lua, 0, 0, TP_LUA_CALLBACK_MAX_INSTRUCTIONS,
								  TP_LUA_CALLBACK_TIMEOUT_MS, "binding");
	if (rc != LUA_OK) {
		const char *msg = lua_tostring(L, -1);
		tam_log_error("lua binding failed: %s", msg ? msg : "unknown error");
	}
	lua_settop(L, top);
	return true;
}

bool tp_lua_has_unmodified_bindings(const struct tp_lua *lua) {
	return lua ? lua->active_binds.has_unmodified : false;
}
