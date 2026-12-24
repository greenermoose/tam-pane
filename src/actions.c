/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/actions.h"
#include "tam-pane/ipc.h"
#include "tam-pane/lua.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_keymap.h>

uint32_t tp_actions_mods_to_tp(uint32_t amods) {
	uint32_t tp = 0;
	if (amods & TAM_ACTION_MOD_META)
		tp |= TP_MOD_META;
	if (amods & TAM_ACTION_MOD_CTRL)
		tp |= TP_MOD_CTRL;
	if (amods & TAM_ACTION_MOD_ALT)
		tp |= TP_MOD_ALT;
	if (amods & TAM_ACTION_MOD_SHIFT)
		tp |= TP_MOD_SHIFT;
	return tp;
}

uint32_t tp_actions_mods_from_tp(uint32_t tp_mods) {
	uint32_t amods = 0;
	if (tp_mods & TP_MOD_META)
		amods |= TAM_ACTION_MOD_META;
	if (tp_mods & TP_MOD_CTRL)
		amods |= TAM_ACTION_MOD_CTRL;
	if (tp_mods & TP_MOD_ALT)
		amods |= TAM_ACTION_MOD_ALT;
	if (tp_mods & TP_MOD_SHIFT)
		amods |= TAM_ACTION_MOD_SHIFT;
	return amods;
}

bool tp_actions_entry_is_compositor(const struct tam_action_entry *e) {
	if (!e || e->disabled || !e->context)
		return false;
	return strcmp(e->context, "desktop") == 0 ||
		   strcmp(e->context, "editor") == 0;
}

bool tp_actions_entry_fires_on_release(const struct tam_action_entry *e) {
	return e && e->kind == TAM_ACTION_TEXT;
}

void tp_actions_init(struct tp_actions *a) {
	if (!a)
		return;
	memset(a, 0, sizeof(*a));
	if (tam_actions_load_sources(NULL, 0, &a->set, NULL) == 0 && a->set) {
		tam_actions_sha256_hex(a->set, a->sha256);
	}
}

void tp_actions_finish(struct tp_actions *a) {
	if (!a)
		return;
	tam_actions_free(a->set);
	free(a->conflicts);
	memset(a, 0, sizeof(*a));
}

static void format_diag(const struct tam_action_diag *d, char *buf,
						size_t cap) {
	if (!buf || cap == 0)
		return;
	const char *file = d->file[0] ? d->file : "<actions>";
	if (d->other_file[0]) {
		snprintf(buf, cap, "%s:%u: %s (conflicts with %s:%u)", file, d->line,
				 d->message[0] ? d->message
							   : tam_actions_diag_code_name(d->code),
				 d->other_file, d->other_line);
	} else if (d->line > 0) {
		snprintf(buf, cap, "%s:%u: %s", file, d->line,
				 d->message[0] ? d->message
							   : tam_actions_diag_code_name(d->code));
	} else {
		snprintf(buf, cap, "%s: %s", file,
				 d->message[0] ? d->message
							   : tam_actions_diag_code_name(d->code));
	}
}

static void report_diags(const struct tam_action_diag_list *diags, char *err,
						 size_t err_size) {
	bool wrote_err = false;
	for (size_t i = 0; i < diags->count; i++) {
		const struct tam_action_diag *d = &diags->items[i];
		char msg[768];
		format_diag(d, msg, sizeof(msg));
		if (d->level == TAM_ACTION_DIAG_ERROR) {
			tam_log_error("actions: %s", msg);
			if (!wrote_err && err && err_size > 0) {
				snprintf(err, err_size, "%s", msg);
				wrote_err = true;
			}
		} else {
			tam_log_warn("actions: %s", msg);
		}
	}
}

bool tp_actions_stage_default(const char *prefix, tam_actions_t **out_set,
							  char *err, size_t err_size) {
	if (!out_set)
		return false;
	*out_set = NULL;
	struct tam_action_diag_list diags = {0};
	int rc = tam_actions_load_default(prefix, out_set, &diags);
	report_diags(&diags, err, err_size);
	if (rc != 0 && err && err_size > 0 && !err[0])
		snprintf(err, err_size, "failed to load action files");
	tam_action_diag_list_free(&diags);
	return rc == 0;
}

bool tp_actions_stage_dirs(const char *sys_dir, const char *local_dir,
						   const char *user_file, tam_actions_t **out_set,
						   char *err, size_t err_size) {
	if (!out_set)
		return false;
	*out_set = NULL;
	struct tam_action_diag_list diags = {0};
	int rc = tam_actions_load_dirs(sys_dir, local_dir, user_file, out_set,
								   &diags);
	report_diags(&diags, err, err_size);
	if (rc != 0 && err && err_size > 0 && !err[0])
		snprintf(err, err_size, "failed to load action files");
	tam_action_diag_list_free(&diags);
	return rc == 0;
}

static void format_lua_bind_desc(const struct tp_lua_bind_info *info, char *buf,
								 size_t cap) {
	if (!buf || cap == 0)
		return;
	if (info->desc[0]) {
		snprintf(buf, cap, "%s", info->desc);
		return;
	}
	if (info->is_lua) {
		snprintf(buf, cap, "lua callback");
		return;
	}
	tam_str_t s = tam_str_new("");
	if (s) {
		s = tp_ipc_format_action(s, &info->action);
		if (s) {
			snprintf(buf, cap, "%s", s);
			tam_str_free(s);
			return;
		}
	}
	snprintf(buf, cap, "lua binding");
}

void tp_actions_check_lua_conflicts(struct tp_actions *a,
									const struct tp_lua *lua) {
	if (!a)
		return;
	free(a->conflicts);
	a->conflicts = NULL;
	a->conflict_count = 0;

	if (!a->set || !lua)
		return;

	size_t cap = 0;
	size_t count = tam_actions_count(a->set);
	for (size_t i = 0; i < count; i++) {
		const struct tam_action_entry *e = tam_actions_get(a->set, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		for (size_t ti = 0; ti < e->trigger_count; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_CHORD)
				continue;
			uint32_t tp_mods = tp_actions_mods_to_tp(t->chord.mods);
			tp_keysym_t sym = t->chord.keycode
								  ? TP_KEYSYM_NoSymbol
								  : tam_keysym_to_lower(t->chord.keysym);
			uint32_t keycode = t->chord.keycode;

			size_t lidx =
				tp_lua_find_key_binding(lua, tp_mods, sym, keycode, false, false);
			if (lidx == SIZE_MAX) {
				lidx = tp_lua_find_key_binding(lua, tp_mods, sym, keycode, true,
											   false);
			}
			if (lidx == SIZE_MAX)
				continue;

			if (a->conflict_count == cap) {
				size_t ncap = cap ? cap * 2 : 8;
				struct tp_action_conflict *grown =
					realloc(a->conflicts, ncap * sizeof(*grown));
				if (!grown)
					return;
				a->conflicts = grown;
				cap = ncap;
			}

			struct tp_action_conflict *cf = &a->conflicts[a->conflict_count++];
			memset(cf, 0, sizeof(*cf));
			snprintf(cf->id, sizeof(cf->id), "%s", e->id ? e->id : "");
			snprintf(cf->file, sizeof(cf->file), "%s",
					 t->file ? t->file : (e->file ? e->file : ""));
			cf->line = t->line ? t->line : e->line;
			if (tam_actions_format_key(&t->chord, cf->chord_str,
									   sizeof(cf->chord_str)) < 0)
				snprintf(cf->chord_str, sizeof(cf->chord_str), "?");

			struct tp_lua_bind_info info;
			if (tp_lua_get_bind_info(lua, lidx, &info))
				format_lua_bind_desc(&info, cf->lua_desc, sizeof(cf->lua_desc));
			else
				snprintf(cf->lua_desc, sizeof(cf->lua_desc), "lua binding");

			tam_log_warn("actions: conflict on %s: action '%s' (%s:%u) "
						 "collides with Lua binding (%s); unbind in init.lua "
						 "or remove/replace in actions file",
						 cf->chord_str, cf->id, cf->file, cf->line,
						 cf->lua_desc);
		}
	}
}

void tp_actions_commit(struct tp_actions *a, tam_actions_t *new_set,
					   const struct tp_lua *lua) {
	if (!a) {
		tam_actions_free(new_set);
		return;
	}
	tam_actions_free(a->set);
	a->set = new_set;
	a->sha256[0] = '\0';
	a->has_unmodified = false;

	if (a->set) {
		tam_actions_sha256_hex(a->set, a->sha256);
		size_t count = tam_actions_count(a->set);
		for (size_t i = 0; i < count; i++) {
			const struct tam_action_entry *e = tam_actions_get(a->set, i);
			if (!tp_actions_entry_is_compositor(e))
				continue;
			for (size_t ti = 0; ti < e->trigger_count; ti++) {
				const struct tam_action_trigger *t = &e->triggers[ti];
				if (t->kind == TAM_ACTION_TRIGGER_CHORD && t->chord.mods == 0) {
					a->has_unmodified = true;
					break;
				}
			}
			if (a->has_unmodified)
				break;
		}
	}

	tp_actions_check_lua_conflicts(a, lua);
}

bool tp_actions_load_default(struct tp_actions *a, const char *prefix,
							 const struct tp_lua *lua, char *err,
							 size_t err_size) {
	if (!a)
		return false;
	tam_actions_t *cand = NULL;
	if (!tp_actions_stage_default(prefix, &cand, err, err_size))
		return false;
	tp_actions_commit(a, cand, lua);
	return true;
}

bool tp_actions_load_dirs(struct tp_actions *a, const char *sys_dir,
						  const char *local_dir, const char *user_file,
						  const struct tp_lua *lua, char *err,
						  size_t err_size) {
	if (!a)
		return false;
	tam_actions_t *cand = NULL;
	if (!tp_actions_stage_dirs(sys_dir, local_dir, user_file, &cand, err,
							   err_size))
		return false;
	tp_actions_commit(a, cand, lua);
	return true;
}

bool tp_actions_chord_conflicted(const struct tp_actions *a, const char *id,
								 const struct tam_action_key *chord) {
	if (!a || a->conflict_count == 0 || !id || !chord)
		return false;
	char cstr[64];
	if (tam_actions_format_key(chord, cstr, sizeof(cstr)) < 0)
		return false;
	for (size_t i = 0; i < a->conflict_count; i++) {
		if (strcmp(a->conflicts[i].id, id) == 0 &&
			strcmp(a->conflicts[i].chord_str, cstr) == 0)
			return true;
	}
	return false;
}

const struct tam_action_entry *tp_actions_find_chord(const struct tp_actions *a,
													 uint32_t tp_mods,
													 tp_keysym_t sym,
													 uint32_t xkb_keycode,
													 bool released) {
	if (!a || !a->set)
		return NULL;
	if (!tp_mods && !a->has_unmodified)
		return NULL;

	uint32_t amods = tp_actions_mods_from_tp(tp_mods);
	tam_keysym_t lsym =
		(sym != TP_KEYSYM_NoSymbol) ? tam_keysym_to_lower(sym)
									: TAM_KEYSYM_NO_SYMBOL;
	size_t count = tam_actions_count(a->set);
	const struct tam_action_entry *sym_match = NULL;

	for (size_t i = 0; i < count; i++) {
		const struct tam_action_entry *e = tam_actions_get(a->set, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		if (tp_actions_entry_fires_on_release(e) != released)
			continue;
		for (size_t ti = 0; ti < e->trigger_count; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_CHORD)
				continue;
			if (t->chord.mods != amods)
				continue;
			if (t->chord.keycode != 0) {
				if (xkb_keycode != 0 && t->chord.keycode == xkb_keycode &&
					!tp_actions_chord_conflicted(a, e->id, &t->chord))
					return e;
			} else if (!sym_match && lsym != TAM_KEYSYM_NO_SYMBOL &&
					   tam_keysym_to_lower(t->chord.keysym) == lsym &&
					   !tp_actions_chord_conflicted(a, e->id, &t->chord)) {
				sym_match = e;
			}
		}
	}
	return sym_match;
}

const struct tam_action_entry *tp_actions_find_id(const struct tp_actions *a,
												  const char *id) {
	if (!a || !a->set || !id || !*id)
		return NULL;
	return tam_actions_find_id(a->set, id);
}

size_t tp_actions_count(const struct tp_actions *a) {
	return (a && a->set) ? tam_actions_count(a->set) : 0;
}

const struct tam_action_entry *tp_actions_get(const struct tp_actions *a,
											  size_t index) {
	return (a && a->set) ? tam_actions_get(a->set, index) : NULL;
}

const char *tp_actions_sha256(const struct tp_actions *a) {
	return (a && a->sha256[0]) ? a->sha256 : "";
}

size_t tp_actions_conflict_count(const struct tp_actions *a) {
	return a ? a->conflict_count : 0;
}

const struct tp_action_conflict *tp_actions_conflict_get(
	const struct tp_actions *a, size_t index) {
	if (!a || index >= a->conflict_count)
		return NULL;
	return &a->conflicts[index];
}

const char *tp_actions_kind_name(enum tam_action_kind kind) {
	switch (kind) {
	case TAM_ACTION_TEXT:
		return "text";
	case TAM_ACTION_TEMPLATE:
		return "template";
	case TAM_ACTION_COMMAND:
		return "command";
	case TAM_ACTION_FORWARD:
		return "forward";
	}
	return "unknown";
}

void tp_actions_format_triggers(const struct tam_action_entry *e, char *buf,
								size_t cap) {
	if (!buf || cap == 0)
		return;
	buf[0] = '\0';
	if (!e || e->trigger_count == 0)
		return;
	size_t pos = 0;
	for (size_t i = 0; i < e->trigger_count; i++) {
		const struct tam_action_trigger *t = &e->triggers[i];
		char item[160] = {0};
		switch (t->kind) {
		case TAM_ACTION_TRIGGER_CHORD: {
			char ks[64];
			if (tam_actions_format_key(&t->chord, ks, sizeof(ks)) > 0)
				snprintf(item, sizeof(item), "chord:%s", ks);
			break;
		}
		case TAM_ACTION_TRIGGER_SEQUENCE: {
			size_t spos = 0;
			int n = snprintf(item, sizeof(item), "sequence:");
			if (n > 0 && (size_t)n < sizeof(item))
				spos = (size_t)n;
			for (uint8_t s = 0; s < t->sequence.count; s++) {
				char ks[64];
				if (tam_actions_format_key(&t->sequence.steps[s], ks,
										   sizeof(ks)) <= 0)
					continue;
				int w = snprintf(item + spos, sizeof(item) - spos, "%s%s",
								 s > 0 ? " " : "", ks);
				if (w < 0 || spos + (size_t)w >= sizeof(item))
					break;
				spos += (size_t)w;
			}
			break;
		}
		case TAM_ACTION_TRIGGER_COMPOSE: {
			size_t spos = 0;
			int n = snprintf(item, sizeof(item), "compose:");
			if (n > 0 && (size_t)n < sizeof(item))
				spos = (size_t)n;
			for (uint8_t s = 0; s < t->compose.count; s++) {
				char ks[64];
				if (tam_keysym_to_name(t->compose.syms[s], ks, sizeof(ks)) < 0)
					snprintf(ks, sizeof(ks), "0x%x",
							 (unsigned)t->compose.syms[s]);
				int w = snprintf(item + spos, sizeof(item) - spos, "%s%s",
								 s > 0 ? " " : "", ks);
				if (w < 0 || spos + (size_t)w >= sizeof(item))
					break;
				spos += (size_t)w;
			}
			break;
		}
		case TAM_ACTION_TRIGGER_TOKEN:
			if (t->token)
				snprintf(item, sizeof(item), "token:%s", t->token);
			break;
		}
		if (!item[0])
			continue;
		int w = snprintf(buf + pos, cap - pos, "%s%s", pos > 0 ? "," : "",
						 item);
		if (w < 0 || pos + (size_t)w >= cap)
			break;
		pos += (size_t)w;
	}
}
