/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/chord.h"
#include "tam-pane/actions.h"
#include "tam-pane/ipc.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_keymap.h>

static tp_keysym_t resolve_key_name(const char *name, tp_keysym_t fallback) {
	if (!name || !*name)
		return fallback;
	if (strcmp(name, "none") == 0 || strcmp(name, "off") == 0)
		return TP_KEYSYM_NoSymbol;
	tam_keysym_t sym = tam_keysym_from_name(name, false);
	if (sym == TAM_KEYSYM_NO_SYMBOL)
		sym = tam_keysym_from_name(name, true);
	return sym != TAM_KEYSYM_NO_SYMBOL ? sym : fallback;
}

static uint32_t keysym_to_mod(tp_keysym_t sym) {
	switch (sym) {
	case TP_KEYSYM_Shift_L:
	case TP_KEYSYM_Shift_R:
		return TP_MOD_SHIFT;
	case TP_KEYSYM_Control_L:
	case TP_KEYSYM_Control_R:
		return TP_MOD_CTRL;
	case TP_KEYSYM_Alt_L:
	case TP_KEYSYM_Alt_R:
	case TP_KEYSYM_ISO_Level3_Shift:
		return TP_MOD_ALT;
	case TP_KEYSYM_Super_L:
	case TP_KEYSYM_Super_R:
	case TP_KEYSYM_Meta_L:
	case TP_KEYSYM_Meta_R:
		return TP_MOD_META;
	default:
		return 0;
	}
}

static bool ci_strstr(const char *hay, const char *needle) {
	if (!needle || !*needle)
		return true;
	if (!hay)
		return false;
	size_t nlen = strlen(needle);
	for (const char *p = hay; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] &&
			   tolower((unsigned char)p[i]) ==
				   tolower((unsigned char)needle[i]))
			i++;
		if (i == nlen)
			return true;
	}
	return false;
}

static bool is_ascii_printable(const char *s) {
	if (!s || !*s)
		return false;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (*p < 0x20 || *p > 0x7e)
			return false;
	}
	return true;
}

void tp_chord_seq_next_label(const struct tp_chord_seq_next *next, char *buf,
							 size_t buf_size) {
	if (!buf || buf_size == 0)
		return;
	buf[0] = '\0';
	if (!next)
		return;
	if (next->action_id[0]) {
		const char *label =
			is_ascii_printable(next->title) ? next->title : next->action_id;
		snprintf(buf, buf_size, "%s", label);
	} else {
		size_t n = next->leaf_count >= 2 ? next->leaf_count : 2;
		snprintf(buf, buf_size, "+%zu actions", n);
	}
}

static bool action_key_eq(const struct tam_action_key *a,
						  const struct tam_action_key *b) {
	if (a->mods != b->mods)
		return false;
	if (a->keycode != 0 || b->keycode != 0)
		return a->keycode == b->keycode;
	return tam_keysym_to_lower(a->keysym) == tam_keysym_to_lower(b->keysym);
}

static int cmp_seq_next(const void *pa, const void *pb) {
	const struct tp_chord_seq_next *a = pa;
	const struct tp_chord_seq_next *b = pb;
	return strcmp(a->key_str, b->key_str);
}

static size_t count_seq_leaves(const tam_actions_t *set,
							   const struct tam_action_key *steps,
							   size_t step_count,
							   const struct tam_action_key *next_key) {
	if (!set || !next_key)
		return 0;
	size_t total = 0;
	size_t count = tam_actions_count(set);
	for (size_t i = 0; i < count; i++) {
		const struct tam_action_entry *e = tam_actions_get(set, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		for (size_t ti = 0; ti < e->trigger_count; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_SEQUENCE)
				continue;
			if (t->sequence.count <= step_count)
				continue;
			bool match = true;
			for (size_t k = 0; k < step_count; k++) {
				if (!action_key_eq(&t->sequence.steps[k], &steps[k])) {
					match = false;
					break;
				}
			}
			if (match &&
				action_key_eq(&t->sequence.steps[step_count], next_key))
				total++;
		}
	}
	return total;
}

static enum tam_action_seq_match
lookup_sequence_compositor(const struct tp_actions *actions,
						   const struct tam_action_key *steps,
						   size_t step_count,
						   const struct tam_action_entry **exact_out,
						   struct tp_chord_seq_next **next_out,
						   size_t *next_len_out, size_t *next_cap_out) {
	if (exact_out)
		*exact_out = NULL;
	if (next_len_out)
		*next_len_out = 0;
	if (!actions || !actions->set)
		return TAM_ACTION_SEQ_NONE;

	static const char *const contexts[2] = {"desktop", "editor"};
	for (size_t c = 0; c < 2; c++) {
		const struct tam_action_entry *exact = NULL;
		enum tam_action_seq_match m = tam_actions_lookup_sequence(
			actions->set, contexts[c], steps, step_count, &exact, NULL, 0,
			NULL);
		if (m == TAM_ACTION_SEQ_EXACT && exact) {
			if (exact_out)
				*exact_out = exact;
			return TAM_ACTION_SEQ_EXACT;
		}
	}

	if (!next_out || !next_len_out || !next_cap_out) {
		for (size_t c = 0; c < 2; c++) {
			size_t n = 0;
			if (tam_actions_lookup_sequence(actions->set, contexts[c], steps,
											step_count, NULL, NULL, 0, &n) ==
					TAM_ACTION_SEQ_PREFIX &&
				n > 0)
				return TAM_ACTION_SEQ_PREFIX;
		}
		return TAM_ACTION_SEQ_NONE;
	}

	size_t out_len = 0;
	for (size_t c = 0; c < 2; c++) {
		size_t needed = 0;
		enum tam_action_seq_match m = tam_actions_lookup_sequence(
			actions->set, contexts[c], steps, step_count, NULL, NULL, 0,
			&needed);
		if (m != TAM_ACTION_SEQ_PREFIX || needed == 0)
			continue;
		struct tam_action_seq_next *tmp = calloc(needed, sizeof(*tmp));
		if (!tmp)
			continue;
		size_t got = 0;
		tam_actions_lookup_sequence(actions->set, contexts[c], steps,
									step_count, NULL, tmp, needed, &got);
		size_t lim = got < needed ? got : needed;
		for (size_t i = 0; i < lim; i++) {
			bool dup = false;
			for (size_t j = 0; j < out_len; j++) {
				if (action_key_eq(&(*next_out)[j].key, &tmp[i].next_key)) {
					(*next_out)[j].action_id[0] = '\0';
					(*next_out)[j].title[0] = '\0';
					dup = true;
					break;
				}
			}
			if (dup)
				continue;
			if (out_len == *next_cap_out) {
				size_t ncap = *next_cap_out ? *next_cap_out * 2 : 16;
				struct tp_chord_seq_next *grown =
					realloc(*next_out, ncap * sizeof(*grown));
				if (!grown)
					break;
				*next_out = grown;
				*next_cap_out = ncap;
			}
			struct tp_chord_seq_next *dst = &(*next_out)[out_len++];
			memset(dst, 0, sizeof(*dst));
			dst->key = tmp[i].next_key;
			if (tam_actions_format_key(&dst->key, dst->key_str,
									   sizeof(dst->key_str)) < 0)
				snprintf(dst->key_str, sizeof(dst->key_str), "?");
			if (tmp[i].entry) {
				snprintf(dst->action_id, sizeof(dst->action_id), "%s",
						 tmp[i].entry->id ? tmp[i].entry->id : "");
				snprintf(dst->title, sizeof(dst->title), "%s",
						 tmp[i].entry->title ? tmp[i].entry->title : "");
				dst->leaf_count = 1;
			}
		}
		free(tmp);
	}

	for (size_t i = 0; i < out_len; i++) {
		if (!(*next_out)[i].action_id[0]) {
			(*next_out)[i].leaf_count = count_seq_leaves(
				actions->set, steps, step_count, &(*next_out)[i].key);
		}
	}

	if (out_len > 1)
		qsort(*next_out, out_len, sizeof(**next_out), cmp_seq_next);

	*next_len_out = out_len;
	return out_len > 0 ? TAM_ACTION_SEQ_PREFIX : TAM_ACTION_SEQ_NONE;
}

static void format_seq_prefix(struct tp_chord_state *st) {
	st->seq_prefix[0] = '\0';
	size_t pos = 0;
	for (uint8_t i = 0; i < st->seq_len; i++) {
		char ks[32];
		if (tam_actions_format_key(&st->seq_steps[i], ks, sizeof(ks)) < 0)
			snprintf(ks, sizeof(ks), "?");
		int w = snprintf(st->seq_prefix + pos, sizeof(st->seq_prefix) - pos,
						 "%s%s", i > 0 ? " " : "", ks);
		if (w < 0 || pos + (size_t)w >= sizeof(st->seq_prefix))
			break;
		pos += (size_t)w;
	}
}

static void refresh_sequence_next(struct tp_chord_state *st) {
	format_seq_prefix(st);
	lookup_sequence_compositor(st->actions, st->seq_steps, st->seq_len, NULL,
							   &st->seq_next, &st->seq_next_len,
							   &st->seq_next_cap);
}

static bool is_untouched(const struct tp_chord_state *st) {
	return st->mods == 0 && st->sym == TP_KEYSYM_NoSymbol &&
		   st->filter_len == 0 && !st->menu_navigated;
}

static void clear_pending(struct tp_chord_state *st) {
	st->menu_navigated = false;
	st->mods = 0;
	st->sym = TP_KEYSYM_NoSymbol;
	st->keycode = 0;
	st->mark_mods = 0;
	st->next_shift = false;
	st->filter[0] = '\0';
	st->filter_len = 0;
	st->selected = 0;
	st->scroll = 0;
	st->seq_len = 0;
	st->seq_from_pluripotent = false;
	st->seq_prefix[0] = '\0';
	st->seq_next_len = 0;
}

static void refilter(struct tp_chord_state *st) {
	if (st->items_len > st->filtered_cap) {
		size_t ncap = st->items_len ? st->items_len : 16;
		size_t *grown = realloc(st->filtered, ncap * sizeof(*grown));
		if (!grown)
			return;
		st->filtered = grown;
		st->filtered_cap = ncap;
	}
	st->filtered_len = 0;

	bool by_chord = (st->mods != 0 || st->sym != TP_KEYSYM_NoSymbol);
	for (size_t i = 0; i < st->items_len; i++) {
		const struct tp_chord_item *it = &st->items[i];
		if (by_chord) {
			if ((it->mods & st->mods) != st->mods)
				continue;
			if (st->sym != TP_KEYSYM_NoSymbol && it->sym != st->sym)
				continue;
		} else if (st->filter_len > 0) {
			if (!ci_strstr(it->chord_str, st->filter) &&
				!ci_strstr(it->desc, st->filter) &&
				!ci_strstr(it->action_id, st->filter))
				continue;
		}
		st->filtered[st->filtered_len++] = i;
	}

	if (st->filtered_len == 0) {
		st->selected = 0;
		st->scroll = 0;
	} else {
		if (st->selected >= st->filtered_len)
			st->selected = st->filtered_len - 1;
		if (st->selected < st->scroll)
			st->scroll = st->selected;
		else if (st->selected >= st->scroll + TP_CHORD_VISIBLE_ROWS)
			st->scroll = st->selected - TP_CHORD_VISIBLE_ROWS + 1;
	}
}

static void move_selection(struct tp_chord_state *st, int delta) {
	if (st->filtered_len == 0)
		return;
	if (delta < 0) {
		size_t step = (size_t)(-delta);
		if (st->selected >= step)
			st->selected -= step;
		else
			st->selected = st->filtered_len - 1;
	} else if (delta > 0) {
		st->selected = (st->selected + (size_t)delta) % st->filtered_len;
	}
	if (st->selected < st->scroll)
		st->scroll = st->selected;
	else if (st->selected >= st->scroll + TP_CHORD_VISIBLE_ROWS)
		st->scroll = st->selected - TP_CHORD_VISIBLE_ROWS + 1;
}

void tp_chord_format(uint32_t mods, tp_keysym_t sym, char *buf,
					 size_t buf_size) {
	if (!buf || buf_size == 0)
		return;
	size_t pos = 0;
	buf[0] = '\0';

	static const struct {
		uint32_t bit;
		const char *name;
	} mtab[] = {
		{TP_MOD_META, "Meta"},
		{TP_MOD_CTRL, "Ctrl"},
		{TP_MOD_ALT, "Alt"},
		{TP_MOD_SHIFT, "Shift"},
	};
	for (size_t i = 0; i < sizeof(mtab) / sizeof(mtab[0]); i++) {
		if (mods & mtab[i].bit) {
			int n = snprintf(buf + pos, buf_size - pos, "%s+", mtab[i].name);
			if (n > 0 && pos + (size_t)n < buf_size)
				pos += (size_t)n;
		}
	}

	if (sym != TP_KEYSYM_NoSymbol) {
		char kname[64];
		if (tam_keysym_to_name(sym, kname, sizeof(kname)) < 0)
			snprintf(kname, sizeof(kname), "0x%x", (unsigned)sym);
		snprintf(buf + pos, buf_size - pos, "%s", kname);
	}
}

struct catalog_ctx {
	struct tp_chord_state *st;
	size_t idx;
};

static struct tp_chord_item *push_catalog_item(struct tp_chord_state *st) {
	if (st->items_len == st->items_cap) {
		size_t ncap = st->items_cap ? st->items_cap * 2 : 64;
		struct tp_chord_item *grown =
			realloc(st->items, ncap * sizeof(*grown));
		if (!grown)
			return NULL;
		st->items = grown;
		st->items_cap = ncap;
	}
	struct tp_chord_item *it = &st->items[st->items_len++];
	memset(it, 0, sizeof(*it));
	return it;
}

static void on_catalog_bind(const struct tp_lua_bind_info *info,
							void *userdata) {
	struct catalog_ctx *ctx = userdata;
	struct tp_chord_state *st = ctx->st;
	size_t idx = ctx->idx++;

	struct tp_chord_item *it = push_catalog_item(st);
	if (!it)
		return;
	it->mods = info->mods;
	it->sym = info->sym;
	it->is_lua = info->is_lua;
	it->bind_index = idx;
	it->action = info->action;
	tp_chord_format(info->mods, info->sym, it->chord_str,
					sizeof(it->chord_str));
	if (info->desc[0]) {
		snprintf(it->desc, sizeof(it->desc), "%s", info->desc);
	} else if (info->is_lua) {
		snprintf(it->desc, sizeof(it->desc), "lua callback");
	} else {
		tam_str_t s = tam_str_new("");
		if (s) {
			s = tp_ipc_format_action(s, &info->action);
			if (s) {
				snprintf(it->desc, sizeof(it->desc), "%s", s);
				tam_str_free(s);
			}
		}
	}
}

static void append_action_catalog(struct tp_chord_state *st,
								  const struct tp_actions *actions) {
	if (!st || !actions)
		return;
	size_t count = tp_actions_count(actions);
	for (size_t i = 0; i < count; i++) {
		const struct tam_action_entry *e = tp_actions_get(actions, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		bool added = false;
		for (size_t ti = 0; ti < e->trigger_count; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_CHORD)
				continue;
			if (tp_actions_chord_conflicted(actions, e->id, &t->chord))
				continue;
			struct tp_chord_item *it = push_catalog_item(st);
			if (!it)
				return;
			it->mods = tp_actions_mods_to_tp(t->chord.mods);
			it->sym = t->chord.keycode
						  ? TP_KEYSYM_NoSymbol
						  : tam_keysym_to_lower(t->chord.keysym);
			snprintf(it->action_id, sizeof(it->action_id), "%s",
					 e->id ? e->id : "");
			if (tam_actions_format_key(&t->chord, it->chord_str,
									   sizeof(it->chord_str)) < 0)
				tp_chord_format(it->mods, it->sym, it->chord_str,
								sizeof(it->chord_str));
			snprintf(it->desc, sizeof(it->desc), "%s",
					 (e->title && e->title[0]) ? e->title : e->id);
			added = true;
		}
		if (!added) {
			struct tp_chord_item *it = push_catalog_item(st);
			if (!it)
				return;
			it->sym = TP_KEYSYM_NoSymbol;
			snprintf(it->action_id, sizeof(it->action_id), "%s",
					 e->id ? e->id : "");
			snprintf(it->desc, sizeof(it->desc), "%s",
					 (e->title && e->title[0]) ? e->title : e->id);
		}
	}
}

void tp_chord_set_actions(struct tp_chord_state *st,
						  const struct tp_actions *actions) {
	if (!st)
		return;
	st->actions = actions;
}

void tp_chord_rebuild_catalog(struct tp_chord_state *st,
							  const struct tp_lua *lua) {
	if (!st)
		return;
	st->items_len = 0;
	if (lua) {
		struct catalog_ctx ctx = {.st = st, .idx = 0};
		tp_lua_for_each_bind(lua, on_catalog_bind, &ctx);
	}
	if (st->actions)
		append_action_catalog(st, st->actions);
	refilter(st);
}

void tp_chord_init(struct tp_chord_state *st) {
	if (!st)
		return;
	memset(st, 0, sizeof(*st));
	st->enabled = true;
	st->chord_sym = TP_KEYSYM_Caps_Lock;
	st->secondary_sym = TP_KEYSYM_Alt_R;
	st->mode = TP_CHORD_IDLE;
}

void tp_chord_finish(struct tp_chord_state *st) {
	if (!st)
		return;
	free(st->items);
	free(st->filtered);
	free(st->seq_next);
	memset(st, 0, sizeof(*st));
}

void tp_chord_configure(struct tp_chord_state *st, bool enabled,
						const char *chord_key, const char *secondary_key,
						const char *cancel_key) {
	if (!st)
		return;
	st->enabled = enabled;
	st->chord_sym = resolve_key_name(chord_key, TP_KEYSYM_Caps_Lock);
	st->secondary_sym = resolve_key_name(secondary_key, TP_KEYSYM_Alt_R);
	(void)cancel_key; /* Legacy setting. Only the confirmation key exits. */
	if (!enabled) {
		st->mode = TP_CHORD_IDLE;
		st->return_to_caps_lock = false;
		clear_pending(st);
	}
}

bool tp_chord_is_composing(const struct tp_chord_state *st) {
	return st && (st->mode == TP_CHORD_PLURIPOTENT ||
				  st->mode == TP_CHORD_BUILDING ||
				  st->mode == TP_CHORD_SEQUENCE);
}

bool tp_chord_menu_ready(const struct tp_chord_state *st) {
	return st->mode == TP_CHORD_BUILDING && st->mods == 0 &&
		   st->sym == TP_KEYSYM_NoSymbol &&
		   (st->menu_navigated || st->filter_len > 0) &&
		   st->selected < st->filtered_len;
}

bool tp_chord_is_caps_lock(const struct tp_chord_state *st) {
	return st && st->mode == TP_CHORD_CAPS_LOCK;
}

const char *tp_chord_mode_name(enum tp_chord_mode mode) {
	switch (mode) {
	case TP_CHORD_IDLE:
		return "idle";
	case TP_CHORD_PLURIPOTENT:
		return "pluripotent";
	case TP_CHORD_BUILDING:
		return "building";
	case TP_CHORD_SEQUENCE:
		return "sequence";
	case TP_CHORD_CAPS_LOCK:
		return "caps_lock";
	}
	return "idle";
}

bool tp_chord_open(struct tp_chord_state *st, const struct tp_lua *lua,
				   bool pluripotent) {
	if (!st || !st->enabled)
		return false;
	st->return_to_caps_lock = (st->mode == TP_CHORD_CAPS_LOCK);
	st->confirm_with_secondary = st->chord_sym == TP_KEYSYM_NoSymbol;
	clear_pending(st);
	st->mode = pluripotent ? TP_CHORD_PLURIPOTENT : TP_CHORD_BUILDING;
	tp_chord_rebuild_catalog(st, lua);
	return true;
}

bool tp_chord_cancel(struct tp_chord_state *st) {
	if (!st || !tp_chord_is_composing(st))
		return false;
	clear_pending(st);
	st->mode = st->return_to_caps_lock ? TP_CHORD_CAPS_LOCK : TP_CHORD_IDLE;
	st->return_to_caps_lock = false;
	return true;
}

/* A mark such as an apostrophe or slash, alone or with Shift, then any key
 * that types. Whichever program handles Compose gets both and decides what
 * they make; there is no table here. Letters cannot come first, because
 * Caps Lock and a letter means regular Caps Lock. */
static bool starts_compose(const struct tp_chord_state *st, tp_keysym_t sym,
						   uint32_t phys_mods) {
	return st->compose_keycode != 0 &&
		   ((st->mods | st->mark_mods | phys_mods) & ~(uint32_t)TP_MOD_SHIFT) == 0 &&
		   st->sym >= 0x20 && st->sym <= 0x7e &&
		   !(st->sym >= TP_KEYSYM_a && st->sym <= TP_KEYSYM_z) &&
		   sym >= 0x20 && sym <= 0x7e;
}

/* PrtSc alone photographs the composer, so its binding runs at once instead
 * of waiting for the opening key. With a modifier it is an ordinary chord. */
static bool is_picture_key(const struct tp_chord_state *st,
						   const struct tp_lua *lua, tp_keysym_t raw_sym,
						   uint32_t keycode, uint32_t phys_mods) {
	if (raw_sym != TAM_KEYSYM_Print || st->mods != 0 || phys_mods != 0)
		return false;
	if (lua && tp_lua_find_key_binding(lua, 0, raw_sym, keycode + 8, false,
									   false) != SIZE_MAX)
		return true;
	return st->actions && tp_actions_find_chord(st->actions, 0, raw_sym,
												keycode + 8, false);
}

static struct tp_chord_result finish_or_cancel(struct tp_chord_state *st) {
	struct tp_chord_result res = {.kind = TP_CHORD_RES_CONSUME};
	if (st->mode == TP_CHORD_BUILDING && st->sym != TP_KEYSYM_NoSymbol) {
		res.kind = TP_CHORD_RES_FINISH_CHORD;
		res.mods = st->mods;
		res.sym = st->sym;
		res.keycode = st->keycode;
		res.ended = true;
	} else if (tp_chord_menu_ready(st)) {
		res.kind = TP_CHORD_RES_RUN_ITEM;
		res.item = st->items[st->filtered[st->selected]];
		res.ended = true;
	} else {
		res.cancelled = true;
	}
	tp_chord_cancel(st);
	return res;
}

struct tp_chord_result tp_chord_on_key(struct tp_chord_state *st,
									   const struct tp_lua *lua,
									   tp_keysym_t raw_sym, tp_keysym_t sym,
									   uint32_t keycode, bool pressed,
									   uint32_t phys_mods) {
	struct tp_chord_result res = {.kind = TP_CHORD_RES_PASSTHROUGH};
	if (!st || !st->enabled)
		return res;

	/* Track solo secondary chord key (default: Right Alt tap). */
	if (st->secondary_sym != TP_KEYSYM_NoSymbol && raw_sym == st->secondary_sym &&
		raw_sym != st->chord_sym &&
		(!tp_chord_is_composing(st) || st->confirm_with_secondary)) {
		if (pressed) {
			st->secondary_down = true;
			st->secondary_solo = true;
			if (tp_chord_is_composing(st))
				res.kind = TP_CHORD_RES_CONSUME;
			return res;
		}
		bool was_solo = st->secondary_down && st->secondary_solo;
		st->secondary_down = false;
		st->secondary_solo = false;
		if (was_solo) {
			if (!tp_chord_is_composing(st)) {
				tp_chord_open(st, lua, false);
				st->confirm_with_secondary = true;
				/* Pass through the release so client never sees a stuck key. */
				res.kind = TP_CHORD_RES_PASSTHROUGH;
				res.started = true;
				return res;
			}
			return finish_or_cancel(st);
		}
		if (tp_chord_is_composing(st))
			res.kind = TP_CHORD_RES_CONSUME;
		return res;
	}

	/* Any other key press cancels a pending solo Right Alt tap (preserves AltGr). */
	if (pressed && st->secondary_down)
		st->secondary_solo = false;

	/* Primary chord key (default: Caps Lock). */
	if (st->chord_sym != TP_KEYSYM_NoSymbol && raw_sym == st->chord_sym) {
		if (!pressed) {
			res.kind = TP_CHORD_RES_CONSUME;
			return res;
		}
		if (st->mode == TP_CHORD_CAPS_LOCK) {
			st->mode = TP_CHORD_IDLE;
			res.kind = TP_CHORD_RES_CONSUME;
			res.caps_changed = true;
			return res;
		}
		if (st->mode == TP_CHORD_IDLE) {
			bool pluri = (st->chord_sym == TP_KEYSYM_Caps_Lock);
			tp_chord_open(st, lua, pluri);
			res.kind = TP_CHORD_RES_CONSUME;
			res.started = true;
			return res;
		}
		if (st->confirm_with_secondary) {
			res.kind = TP_CHORD_RES_CONSUME;
			return res;
		}
		return finish_or_cancel(st);
	}

	/* Regular Caps Lock mode: A-Z behave as shifted, all other keys pass through. */
	if (st->mode == TP_CHORD_CAPS_LOCK) {
		if (pressed && phys_mods == 0 && sym >= TP_KEYSYM_a && sym <= TP_KEYSYM_z) {
			res.kind = TP_CHORD_RES_CAPS_LETTER;
			res.mods = TP_MOD_SHIFT;
			res.sym = sym;
			res.keycode = keycode;
		}
		return res;
	}

	if (st->mode == TP_CHORD_IDLE)
		return res;

	/* Only the opening key can finish. Consume the other composer keys. */
	res.kind = TP_CHORD_RES_CONSUME;
	if (!pressed)
		return res;

	if (is_picture_key(st, lua, raw_sym, keycode, phys_mods)) {
		res.kind = TP_CHORD_RES_RUN_KEY;
		res.sym = raw_sym;
		res.keycode = keycode;
		return res;
	}

	uint32_t mod_bit = keysym_to_mod(raw_sym);

	if (st->mode == TP_CHORD_SEQUENCE) {
		if (mod_bit != 0)
			return res;
		if (sym == TP_KEYSYM_Escape) {
			if (phys_mods != 0) {
				res.kind = TP_CHORD_RES_FINISH_CHORD;
				res.mods = phys_mods;
				res.sym = sym;
				res.keycode = keycode;
				res.ended = true;
				tp_chord_cancel(st);
				return res;
			}
			tp_chord_cancel(st);
			res.cancelled = true;
			return res;
		}
		if (phys_mods == 0 && sym == TP_KEYSYM_BackSpace) {
			if (st->seq_len > 0) {
				st->seq_len--;
				refresh_sequence_next(st);
			} else {
				st->mode = st->seq_from_pluripotent ? TP_CHORD_PLURIPOTENT
													: TP_CHORD_BUILDING;
				st->seq_from_pluripotent = false;
				st->seq_prefix[0] = '\0';
				st->seq_next_len = 0;
			}
			res.updated = true;
			return res;
		}
		if (st->seq_len < TAM_ACTIONS_MAX_STEPS) {
			struct tam_action_key cand[TAM_ACTIONS_MAX_STEPS];
			if (st->seq_len > 0) {
				memcpy(cand, st->seq_steps,
					   st->seq_len * sizeof(cand[0]));
			}
			struct tam_action_key step = {
				.mods = tp_actions_mods_from_tp(phys_mods),
				.keysym = sym,
				.keycode = 0,
			};
			cand[st->seq_len] = step;
			const struct tam_action_entry *exact = NULL;
			enum tam_action_seq_match m = lookup_sequence_compositor(
				st->actions, cand, (size_t)st->seq_len + 1, &exact, NULL, NULL,
				NULL);
			if (m == TAM_ACTION_SEQ_NONE && keycode != 0) {
				step.keysym = TAM_KEYSYM_NO_SYMBOL;
				step.keycode = keycode + 8;
				cand[st->seq_len] = step;
				m = lookup_sequence_compositor(st->actions, cand,
											   (size_t)st->seq_len + 1, &exact,
											   NULL, NULL, NULL);
			}
			if (m == TAM_ACTION_SEQ_EXACT && exact) {
				res.kind = TP_CHORD_RES_RUN_SEQUENCE;
				res.ended = true;
				snprintf(res.item.action_id, sizeof(res.item.action_id), "%s",
						 exact->id ? exact->id : "");
				snprintf(res.item.desc, sizeof(res.item.desc), "%s",
						 (exact->title && exact->title[0])
							 ? exact->title
							 : (exact->id ? exact->id : ""));
				tp_chord_cancel(st);
				return res;
			}
			if (m == TAM_ACTION_SEQ_PREFIX) {
				st->seq_steps[st->seq_len++] = step;
				refresh_sequence_next(st);
				res.updated = true;
				return res;
			}
		}
		return res;
	}

	if (st->mods == 0 && (sym == TP_KEYSYM_Return || sym == TP_KEYSYM_KP_Enter)) {
		if (phys_mods == 0 && is_untouched(st)) {
			st->seq_from_pluripotent = (st->mode == TP_CHORD_PLURIPOTENT);
			st->mode = TP_CHORD_SEQUENCE;
			st->seq_len = 0;
			refresh_sequence_next(st);
			res.updated = true;
		}
		return res;
	}

	if (st->mode == TP_CHORD_PLURIPOTENT && sym == TP_KEYSYM_BackSpace)
		return res;

	if (st->mode == TP_CHORD_PLURIPOTENT &&
		sym >= TP_KEYSYM_a && sym <= TP_KEYSYM_z) {
		clear_pending(st);
		st->mode = TP_CHORD_CAPS_LOCK;
		st->return_to_caps_lock = false;
		res.kind = TP_CHORD_RES_CAPS_LETTER;
		res.mods = TP_MOD_SHIFT;
		res.sym = sym;
		res.keycode = keycode;
		res.cancelled = true; /* dismiss composer overlay */
		res.caps_changed = true;
		return res;
	}

	if (starts_compose(st, sym, phys_mods)) {
		res.kind = TP_CHORD_RES_COMPOSE;
		res.mark_mods = st->mark_mods;
		res.mark_keycode = st->keycode;
		res.mods = st->next_shift || (phys_mods & TP_MOD_SHIFT) ? TP_MOD_SHIFT : 0;
		res.sym = sym;
		res.keycode = keycode;
		res.ended = true;
		tp_chord_cancel(st);
		return res;
	}

	bool was_building = st->mode == TP_CHORD_BUILDING;
	st->mode = TP_CHORD_BUILDING;
	if (mod_bit != 0) {
		st->mods ^= mod_bit;
		if (mod_bit == TP_MOD_SHIFT)
			st->next_shift = !st->next_shift;
		st->filter[0] = '\0';
		st->filter_len = 0;
		st->menu_navigated = false;
	} else if (st->mods == 0 &&
			   (sym == TP_KEYSYM_Up || sym == TP_KEYSYM_Down ||
				sym == TP_KEYSYM_Page_Up || sym == TP_KEYSYM_Page_Down)) {
		int delta = (sym == TP_KEYSYM_Up) ? -1 :
					(sym == TP_KEYSYM_Down) ? 1 :
					(sym == TP_KEYSYM_Page_Up) ? -TP_CHORD_VISIBLE_ROWS :
					TP_CHORD_VISIBLE_ROWS;
		st->sym = TP_KEYSYM_NoSymbol;
		st->keycode = 0;
		refilter(st);
		move_selection(st, delta);
		st->menu_navigated = true;
		res.updated = true;
		return res;
	} else if (st->mods == 0 && sym == TP_KEYSYM_BackSpace) {
		if (st->filter_len > 0)
			st->filter[--st->filter_len] = '\0';
		else if (st->sym != TP_KEYSYM_NoSymbol || st->menu_navigated)
			clear_pending(st);
		else
			return res;
		st->menu_navigated = false;
	} else if (was_building && st->mods == 0 && sym >= 0x20 && sym <= 0x7e) {
		st->sym = TP_KEYSYM_NoSymbol;
		st->keycode = 0;
		if (st->filter_len + 1 >= TP_CHORD_FILTER_MAX)
			return res;
		st->filter[st->filter_len++] = (char)sym;
		st->filter[st->filter_len] = '\0';
		st->menu_navigated = false;
	} else {
		st->sym = sym;
		st->keycode = keycode;
		st->mark_mods = st->mods;
		st->next_shift = false;
		st->filter[0] = '\0';
		st->filter_len = 0;
		st->menu_navigated = false;
	}

	refilter(st);
	res.updated = true;
	return res;
}
