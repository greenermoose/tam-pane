/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Pure unit tests for tam-pane's one-handed chord composer state machine.
 */
#include "tam-pane/chord.h"
#include "tam-pane/actions.h"
#include "tam-pane/lua.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct tp_chord_result tap(struct tp_chord_state *st, struct tp_lua *lua,
								 tp_keysym_t sym, uint32_t code) {
	struct tp_chord_result r = tp_chord_on_key(st, lua, sym, sym, code, true, 0);
	struct tp_chord_result release =
		tp_chord_on_key(st, lua, sym, sym, code, false, 0);
	assert(!release.ended && !release.cancelled);
	return r;
}

static void test_caps_lock_three_states(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);

	/* 1. Press Caps Lock -> Pluripotent */
	struct tp_chord_result r =
		tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58,
						true, 0);
	assert(r.kind == TP_CHORD_RES_CONSUME && r.started);
	assert(st.mode == TP_CHORD_PLURIPOTENT);
	assert(tp_chord_is_composing(&st));
	assert(st.filtered_len > 0);

	/* Release Caps Lock -> consumed */
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58,
						false, 0);
	assert(r.kind == TP_CHORD_RES_CONSUME);
	assert(st.mode == TP_CHORD_PLURIPOTENT);

	/* 2. Press 'h' -> transitions to Regular Caps Lock and sends shifted 'h' */
	r = tp_chord_on_key(&st, lua, 'h', 'h', 35, true, 0);
	assert(r.kind == TP_CHORD_RES_CAPS_LETTER);
	assert(r.mods == TP_MOD_SHIFT && r.sym == 'h' && r.keycode == 35);
	assert(r.cancelled && r.caps_changed);
	assert(st.mode == TP_CHORD_CAPS_LOCK);
	assert(!tp_chord_is_composing(&st));
	assert(tp_chord_is_caps_lock(&st));

	/* 3. Subsequent A-Z sends shifted, digits pass through unchanged */
	r = tp_chord_on_key(&st, lua, 'i', 'i', 23, true, 0);
	assert(r.kind == TP_CHORD_RES_CAPS_LETTER && r.mods == TP_MOD_SHIFT);
	r = tp_chord_on_key(&st, lua, '1', '1', 2, true, 0);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH);

	/* 4. Press Caps Lock again -> turns Regular Caps Lock off -> IDLE */
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58,
						true, 0);
	assert(r.kind == TP_CHORD_RES_CONSUME && r.caps_changed);
	assert(st.mode == TP_CHORD_IDLE);

	tp_chord_finish(&st);
}

static void test_compose_meta_and_ctrl_chords(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);

	/* Separate press/release pairs send exactly Meta+A on the last press. */
	struct tp_chord_result r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.started && st.mode == TP_CHORD_PLURIPOTENT);
	r = tap(&st, lua, TAM_KEYSYM_Super_L, 125);
	assert(r.updated && st.mode == TP_CHORD_BUILDING && st.mods == TP_MOD_META);
	r = tap(&st, lua, 'a', 30);
	assert(r.updated && !r.ended && st.sym == 'a');
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.ended);
	assert(r.mods == TP_MOD_META && r.sym == 'a' && r.keycode == 30);
	assert(st.mode == TP_CHORD_IDLE);

	/* Caps Lock -> Meta -> BackSpace -> Caps Lock => Meta+BackSpace */
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58, true,
					0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Super_L, TAM_KEYSYM_Super_L, 125, true, 0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_BackSpace, TAM_KEYSYM_BackSpace, 14, true,
					0);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58,
						true, 0);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD);
	assert(r.mods == TP_MOD_META && r.sym == TAM_KEYSYM_BackSpace);

	/* Modifier toggle off and back on: Ctrl -> Ctrl -> Ctrl -> x -> Caps */
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58, true,
					0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Control_L, TAM_KEYSYM_Control_L, 29, true,
					0);
	assert(st.mods == TP_MOD_CTRL);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Control_L, TAM_KEYSYM_Control_L, 29, true,
					0);
	assert(st.mods == 0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Control_L, TAM_KEYSYM_Control_L, 29, true,
					0);
	tp_chord_on_key(&st, lua, 'x', 'x', 45, true, 0);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Caps_Lock, TAM_KEYSYM_Caps_Lock, 58,
						true, 0);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD);
	assert(r.mods == TP_MOD_CTRL && r.sym == 'x' && r.keycode == 45);

	tp_chord_finish(&st);
}

static void test_right_alt_solo_and_altgr(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);

	/* Holding Right Alt + 'e' (AltGr) must NOT trigger chord builder. */
	struct tp_chord_result r =
		tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
	r = tp_chord_on_key(&st, lua, 'e', 'e', 18, true, TP_MOD_ALT);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, false, 0);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH && !r.started);
	assert(st.mode == TP_CHORD_IDLE);

	/* Solo Right Alt tap enters BUILDING directly (not Pluripotent). */
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, false, 0);
	assert(r.started && st.mode == TP_CHORD_BUILDING);

	/* Typing "float" filters the menu; a solo Right Alt tap confirms. */
	const char *q = "float";
	for (size_t i = 0; q[i]; i++) {
		r = tp_chord_on_key(&st, lua, (tp_keysym_t)q[i], (tp_keysym_t)q[i],
							0, true, 0);
		assert(r.kind == TP_CHORD_RES_CONSUME && r.updated);
	}
	assert(st.filtered_len >= 1);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Return, TAM_KEYSYM_Return, 28, true, 0);
	assert(r.kind == TP_CHORD_RES_CONSUME && !r.ended);
	assert(st.mode == TP_CHORD_BUILDING);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(!r.ended && !r.cancelled && st.mode == TP_CHORD_BUILDING);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, false, 0);
	assert(r.kind == TP_CHORD_RES_RUN_ITEM && r.ended);
	assert(r.item.action.kind == TP_ACT_TOGGLE_FLOAT);
	assert(st.mode == TP_CHORD_IDLE);

	tp_chord_finish(&st);
}

static void test_cancel_paths(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);

	tp_chord_configure(&st, true, "Caps_Lock", "Alt_R", "Escape");

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	struct tp_chord_result r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && !r.ended && st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(!r.cancelled && st.mode == TP_CHORD_PLURIPOTENT);
	/* KB12: unmodified Return at untouched pluripotent enters sequence mode;
	 * BackSpace at depth 0 returns to pluripotent. */
	r = tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(r.updated && !r.ended && st.mode == TP_CHORD_SEQUENCE);
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(r.updated && !r.cancelled && st.mode == TP_CHORD_PLURIPOTENT);
	tap(&st, lua, TAM_KEYSYM_Control_L, 29);
	r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
	assert(!r.cancelled && !r.ended && st.mode == TP_CHORD_BUILDING);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.mods == TP_MOD_CTRL);
	assert(r.sym == TAM_KEYSYM_Escape && st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	r = tap(&st, lua, TAM_KEYSYM_Alt_R, 100);
	assert(r.updated && st.mode == TP_CHORD_BUILDING && st.mods == TP_MOD_ALT);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Escape, 1);
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(r.updated && !r.cancelled && st.sym == TAM_KEYSYM_NO_SYMBOL);
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(!r.cancelled && st.mode == TP_CHORD_BUILDING);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);

	tp_chord_finish(&st);
}

static void test_menu_confirmation(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Down, 108);
	assert(tp_chord_menu_ready(&st));
	size_t bind = st.items[st.filtered[st.selected]].bind_index;
	struct tp_chord_result r = tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(!r.ended && st.mode == TP_CHORD_BUILDING);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_RUN_ITEM && r.item.bind_index == bind);
	assert(st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Down, 108);
	const char *q = "zzzznoresult";
	for (size_t i = 0; q[i]; i++)
		tap(&st, lua, (tp_keysym_t)q[i], 0);
	assert(st.filtered_len == 0);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && !r.ended && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);
}

static void test_marks_and_compose(struct tp_lua *lua) {
	struct tp_chord_state st;
	tp_chord_init(&st);
	st.compose_keycode = 127;

	/* Caps Lock, ', e. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	struct tp_chord_result r = tap(&st, lua, '\'', 40);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.sym == '\'');
	r = tap(&st, lua, 'e', 18);
	assert(r.kind == TP_CHORD_RES_COMPOSE && r.ended);
	assert(r.mark_keycode == 40 && r.mark_mods == 0);
	assert(r.keycode == 18 && r.mods == 0 && st.mode == TP_CHORD_IDLE);

	/* Shift tapped before the mark belongs to the mark, after it to the
	 * letter: Caps Lock, Shift, ', u and Caps Lock, Shift, ', Shift, u. */
	for (int capital = 0; capital < 2; capital++) {
		tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
		tap(&st, lua, TAM_KEYSYM_Shift_L, 42);
		tap(&st, lua, '\'', 40);
		if (capital)
			tap(&st, lua, TAM_KEYSYM_Shift_L, 42);
		r = tap(&st, lua, 'u', 22);
		assert(r.kind == TP_CHORD_RES_COMPOSE && r.mark_mods == TP_MOD_SHIFT);
		assert(r.mods == (capital ? TP_MOD_SHIFT : 0));
	}

	/* A held Shift also makes a capital: Caps Lock, /, Shift+s. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, '/', 53);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Shift_L, TAM_KEYSYM_Shift_L, 42, true, 0);
	r = tp_chord_on_key(&st, lua, 's', 's', 31, true, TP_MOD_SHIFT);
	assert(r.kind == TP_CHORD_RES_COMPOSE && r.mods == TP_MOD_SHIFT && r.mark_mods == 0);

	/* A mark can follow a mark: the two quotation mark keys. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, '\'', 40);
	r = tap(&st, lua, ',', 51);
	assert(r.kind == TP_CHORD_RES_COMPOSE);

	/* Chords on a mark still work, before and after it. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, '\'', 40);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.sym == '\'' && r.mods == 0);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Control_L, 29);
	tap(&st, lua, '/', 53);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.sym == 's' && st.mods == TP_MOD_CTRL);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);

	/* Down still opens the search, where a mark is only text. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Down, 108);
	tap(&st, lua, '/', 53);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_CONSUME && strcmp(st.filter, "/s") == 0);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);

	/* Without a Compose key in the keymap nothing changes. */
	st.compose_keycode = 0;
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, '\'', 40);
	r = tap(&st, lua, 'e', 18);
	assert(r.kind == TP_CHORD_RES_CONSUME && strcmp(st.filter, "e") == 0);
	tp_chord_finish(&st);
}

static void test_actions_catalog_and_filter(struct tp_lua *lua) {
	char path[] = "/tmp/tp-chord-actions-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	const char *doc =
		"version 1\n"
		"action sig-demo\n"
		"  title Friendly Signature\n"
		"  context editor\n"
		"  chord Meta+Alt+m\n"
		"  text Best wishes\n"
		"end\n"
		"action search-only-id\n"
		"  title Hidden Gem\n"
		"  context editor\n"
		"  text Found by search\n"
		"end\n";
	assert(write(fd, doc, strlen(doc)) == (ssize_t)strlen(doc));
	close(fd);

	struct tp_actions acts;
	tp_actions_init(&acts);
	assert(tp_actions_load_dirs(&acts, NULL, NULL, path, lua, NULL, 0));

	struct tp_chord_state st;
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);

	/* Open composer with solo Right Alt and filter by title. */
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, false, 0);
	const char *q = "friendly";
	for (size_t i = 0; q[i]; i++)
		tp_chord_on_key(&st, lua, (tp_keysym_t)q[i], (tp_keysym_t)q[i],
						(uint32_t)(30 + i), true, 0);
	assert(st.filtered_len == 1);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	struct tp_chord_result r =
		tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100,
						false, 0);
	assert(r.kind == TP_CHORD_RES_RUN_ITEM);
	assert(strcmp(r.item.action_id, "sig-demo") == 0);
	assert(strcmp(r.item.chord_str, "Meta+Alt+m") == 0);

	/* Search-only action is reachable by ID in the menu. */
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, false, 0);
	const char *q2 = "search-only-id";
	for (size_t i = 0; q2[i]; i++)
		tp_chord_on_key(&st, lua, (tp_keysym_t)q2[i], (tp_keysym_t)q2[i],
						(uint32_t)(30 + i), true, 0);
	assert(st.filtered_len == 1);
	tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100,
						false, 0);
	assert(r.kind == TP_CHORD_RES_RUN_ITEM);
	assert(strcmp(r.item.action_id, "search-only-id") == 0);

	tp_chord_finish(&st);
	tp_actions_finish(&acts);
	unlink(path);
}

static void format_next_keys(const struct tp_chord_state *st, char *buf,
							 size_t cap) {
	buf[0] = '\0';
	size_t pos = 0;
	for (size_t i = 0; i < st->seq_next_len; i++) {
		int w = snprintf(buf + pos, cap - pos, "%s%s", i > 0 ? "," : "",
						 st->seq_next[i].key_str);
		if (w < 0 || pos + (size_t)w >= cap)
			break;
		pos += (size_t)w;
	}
}

static struct tp_chord_result tap_right_alt(struct tp_chord_state *st,
											struct tp_lua *lua) {
	tp_chord_on_key(st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100, true, 0);
	return tp_chord_on_key(st, lua, TAM_KEYSYM_Alt_R, TAM_KEYSYM_Alt_R, 100,
						   false, 0);
}

static void assert_seq_state(const struct tp_chord_state *st, uint8_t depth,
							 const char *prefix, const char *expected_next) {
	assert(st->mode == TP_CHORD_SEQUENCE);
	assert(st->seq_len == depth);
	assert(strcmp(st->seq_prefix, prefix) == 0);
	char got_next[128];
	format_next_keys(st, got_next, sizeof(got_next));
	assert(strcmp(got_next, expected_next) == 0);
}

/* Exercises all 18 cases from tam-idol/keys/fixtures/sequences/cases.txt
 * against actions.actions. */
static void test_kb12_sequence_fixtures(struct tp_lua *lua) {
	const char *idol_actions = "../tam-idol/keys/fixtures/sequences/actions.actions";
	char tmp_path[] = "/tmp/tp-kb12-actions-XXXXXX";
	const char *use_path = idol_actions;
	bool made_tmp = false;

	if (access(idol_actions, R_OK) != 0) {
		int fd = mkstemp(tmp_path);
		assert(fd >= 0);
		const char *doc =
			"version 1\n"
			"action signature\n"
			"  title Signature\n"
			"  context editor\n"
			"  chord Meta+Alt+m\n"
			"  sequence m s\n"
			"  text <<END\n"
			"Best wishes,\n"
			"Sam\n"
			"END\n"
			"end\n"
			"action greeting\n"
			"  title Greeting\n"
			"  context editor\n"
			"  sequence m g\n"
			"  text Hello there,\n"
			"end\n"
			"action date-stamp\n"
			"  title Date stamp\n"
			"  context editor\n"
			"  sequence d t\n"
			"  template ${date}\n"
			"end\n"
			"action window-menu\n"
			"  title Window menu\n"
			"  context desktop\n"
			"  chord Ctrl+Escape\n"
			"  command show-menu\n"
			"end\n";
		assert(write(fd, doc, strlen(doc)) == (ssize_t)strlen(doc));
		close(fd);
		use_path = tmp_path;
		made_tmp = true;
	}

	struct tp_actions acts;
	tp_actions_init(&acts);
	assert(tp_actions_load_dirs(&acts, NULL, NULL, use_path, lua, NULL, 0));

	struct tp_chord_state st;
	struct tp_chord_result r;

	/* 1. entry-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_PLURIPOTENT);
	r = tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(r.kind == TP_CHORD_RES_CONSUME && r.updated);
	assert_seq_state(&st, 0, "", "d,m");
	tp_chord_finish(&st);

	/* 2. entry-right-alt */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	r = tap_right_alt(&st, lua);
	assert(r.started && st.mode == TP_CHORD_BUILDING);
	r = tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(r.kind == TP_CHORD_RES_CONSUME && r.updated);
	assert_seq_state(&st, 0, "", "d,m");
	tp_chord_finish(&st);

	/* 3. entry-rejected-when-touched */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Control_L, 29);
	assert(st.mode == TP_CHORD_BUILDING && st.mods == TP_MOD_CTRL);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(st.mode == TP_CHORD_BUILDING && st.mods == TP_MOD_CTRL &&
		   st.sym == TAM_KEYSYM_Return);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.mods == TP_MOD_CTRL &&
		   r.sym == TAM_KEYSYM_Return && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 4. step-and-unmatched */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert_seq_state(&st, 0, "", "d,m");
	r = tap(&st, lua, 'm', 50);
	assert(r.kind == TP_CHORD_RES_CONSUME && r.updated);
	assert_seq_state(&st, 1, "m", "g,s");
	r = tap(&st, lua, 'z', 44);
	assert(r.kind == TP_CHORD_RES_CONSUME && !r.ended && !r.cancelled);
	assert_seq_state(&st, 1, "m", "g,s");
	tp_chord_finish(&st);

	/* 5. back-step-and-root-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	assert_seq_state(&st, 1, "m", "g,s");
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(r.updated);
	assert_seq_state(&st, 0, "", "d,m");
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(r.updated && st.mode == TP_CHORD_PLURIPOTENT);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 6. back-root-right-alt */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap_right_alt(&st, lua);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert_seq_state(&st, 0, "", "d,m");
	r = tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
	assert(r.updated && st.mode == TP_CHORD_BUILDING);
	r = tap_right_alt(&st, lua);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 7. cancel-escape-depth0 */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 'a', 30);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 8. cancel-escape-mid-sequence */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 9. cancel-opening-key-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 10. cancel-opening-key-right-alt */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap_right_alt(&st, lua);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap_right_alt(&st, lua);
	assert(r.cancelled && st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH && st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	/* 11. cancel-returns-to-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, 'a', 30);
	assert(st.mode == TP_CHORD_CAPS_LOCK);
	tap_right_alt(&st, lua);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
	assert(r.cancelled && st.mode == TP_CHORD_CAPS_LOCK);
	r = tap(&st, lua, 'a', 30);
	assert(r.kind == TP_CHORD_RES_CAPS_LETTER && r.sym == 'a');
	tp_chord_finish(&st);

	/* 12-15. cancel-on-focus-change / lock / keymap-change / reload
	 * (pure state cancel; live compositor hooks verified in test_input_headless) */
	for (int ev_i = 0; ev_i < 4; ev_i++) {
		tp_chord_init(&st);
		tp_chord_set_actions(&st, &acts);
		tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
		tap(&st, lua, TAM_KEYSYM_Return, 28);
		if (ev_i < 2)
			tap(&st, lua, 'm', 50);
		assert(tp_chord_cancel(&st));
		assert(st.mode == TP_CHORD_IDLE);
		r = tap(&st, lua, 's', 31);
		assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
		tp_chord_finish(&st);
	}

	/* 16. complete-signature-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap(&st, lua, 's', 31);
	assert(r.kind == TP_CHORD_RES_RUN_SEQUENCE && r.ended);
	assert(strcmp(r.item.action_id, "signature") == 0);
	assert(st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 'x', 45);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
	tp_chord_finish(&st);

	/* 17. complete-greeting-right-alt */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap_right_alt(&st, lua);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	r = tap(&st, lua, 'g', 34);
	assert(r.kind == TP_CHORD_RES_RUN_SEQUENCE && r.ended);
	assert(strcmp(r.item.action_id, "greeting") == 0);
	assert(st.mode == TP_CHORD_IDLE);
	r = tap(&st, lua, 'x', 45);
	assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
	tp_chord_finish(&st);

	/* 18. complete-returns-to-caps-lock */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, 'a', 30);
	assert(st.mode == TP_CHORD_CAPS_LOCK);
	tap_right_alt(&st, lua);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'd', 32);
	assert_seq_state(&st, 1, "d", "t");
	r = tap(&st, lua, 't', 20);
	assert(r.kind == TP_CHORD_RES_RUN_SEQUENCE && r.ended);
	assert(strcmp(r.item.action_id, "date-stamp") == 0);
	assert(st.mode == TP_CHORD_CAPS_LOCK);
	r = tap(&st, lua, 'a', 30);
	assert(r.kind == TP_CHORD_RES_CAPS_LETTER && r.sym == 'a');
	tp_chord_finish(&st);

	/* 19-21. preserved-caps-letter, latched Ctrl+Escape, held Ctrl+Escape in sequence */
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	r = tap(&st, lua, 'a', 30);
	assert(r.kind == TP_CHORD_RES_CAPS_LETTER && st.mode == TP_CHORD_CAPS_LOCK);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Control_L, 29);
	tap(&st, lua, TAM_KEYSYM_Escape, 1);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.mods == TP_MOD_CTRL &&
		   r.sym == TAM_KEYSYM_Escape && st.mode == TP_CHORD_IDLE);

	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Return, 28);
	tap(&st, lua, 'm', 50);
	/* Bare Ctrl press consumed, then Ctrl+Escape dispatches as chord. */
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Control_L, TAM_KEYSYM_Control_L,
						29, true, 0);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_SEQUENCE);
	r = tp_chord_on_key(&st, lua, TAM_KEYSYM_Escape, TAM_KEYSYM_Escape,
						1, true, TP_MOD_CTRL);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.ended && !r.cancelled);
	assert(r.mods == TP_MOD_CTRL && r.sym == TAM_KEYSYM_Escape);
	assert(st.mode == TP_CHORD_IDLE);
	tp_chord_finish(&st);

	tp_actions_finish(&acts);
	if (made_tmp)
		unlink(tmp_path);
}

static void test_sequence_non_ascii_and_kp_enter(struct tp_lua *lua) {
	char path[] = "/tmp/tp-seq-utf8-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	const char *doc =
		"version 1\n"
		"action cafe-id\n"
		"  title Caf\xc3\xa9 Greeting\n"
		"  context editor\n"
		"  sequence c a\n"
		"  text Bonjour\n"
		"end\n"
		"action plain-id\n"
		"  title Plain ASCII\n"
		"  context desktop\n"
		"  sequence c b\n"
		"  command toggle_floating\n"
		"end\n";
	assert(write(fd, doc, strlen(doc)) == (ssize_t)strlen(doc));
	close(fd);

	struct tp_actions acts;
	tp_actions_init(&acts);
	assert(tp_actions_load_dirs(&acts, NULL, NULL, path, lua, NULL, 0));

	struct tp_chord_state st;
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);

	/* KP_Enter enters sequence mode identically to Return. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	struct tp_chord_result r = tap(&st, lua, TAM_KEYSYM_KP_Enter, 96);
	assert(r.updated && st.mode == TP_CHORD_SEQUENCE);
	assert(st.seq_next_len == 1 && strcmp(st.seq_next[0].key_str, "c") == 0);
	char label[128];
	tp_chord_seq_next_label(&st.seq_next[0], label, sizeof(label));
	assert(strcmp(label, "+2 actions") == 0);

	/* Step 'c' reveals 'a' (non-ASCII title -> action_id) and 'b' (ASCII title). */
	r = tap(&st, lua, 'c', 46);
	assert(r.updated && st.seq_next_len == 2);
	tp_chord_seq_next_label(&st.seq_next[0], label, sizeof(label));
	assert(strcmp(label, "cafe-id") == 0);
	tp_chord_seq_next_label(&st.seq_next[1], label, sizeof(label));
	assert(strcmp(label, "Plain ASCII") == 0);

	tp_chord_finish(&st);
	tp_actions_finish(&acts);
	unlink(path);
}

static void test_every_letter_both_openers(struct tp_lua *lua) {
	char path[] = "/tmp/tp-seq-alpha-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	const char *doc =
		"version 1\n"
		"action seq-ms\n"
		"  title Sig\n"
		"  context editor\n"
		"  sequence m s\n"
		"  text Hi\n"
		"end\n";
	assert(write(fd, doc, strlen(doc)) == (ssize_t)strlen(doc));
	close(fd);

	struct tp_actions acts;
	tp_actions_init(&acts);
	assert(tp_actions_load_dirs(&acts, NULL, NULL, path, lua, NULL, 0));

	struct tp_chord_state st;
	tp_chord_init(&st);
	tp_chord_set_actions(&st, &acts);

	for (tp_keysym_t ch = 'a'; ch <= 'z'; ch++) {
		uint32_t code = (uint32_t)(30 + (ch - 'a'));

		/* 1. Caps_Lock -> letter -> Regular Caps Lock */
		struct tp_chord_result r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
		assert(st.mode == TP_CHORD_PLURIPOTENT);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_CAPS_LETTER && r.sym == ch);
		assert(st.mode == TP_CHORD_CAPS_LOCK);
		tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
		assert(st.mode == TP_CHORD_IDLE);

		/* 2. Caps_Lock -> Return -> letter -> prefix ('m') or consumed no-op */
		tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
		tap(&st, lua, TAM_KEYSYM_Return, 28);
		assert(st.mode == TP_CHORD_SEQUENCE);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_SEQUENCE);
		if (ch == 'm')
			assert(st.seq_len == 1);
		else
			assert(st.seq_len == 0);
		r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
		assert(r.cancelled && st.mode == TP_CHORD_IDLE);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_PASSTHROUGH);

		/* 3. Right_Alt_tap -> letter -> menu filter (never Caps Lock) */
		tap_right_alt(&st, lua);
		assert(st.mode == TP_CHORD_BUILDING);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_BUILDING);
		assert(st.filter_len == 1 && st.filter[0] == (char)ch);
		tap(&st, lua, TAM_KEYSYM_BackSpace, 14);
		r = tap_right_alt(&st, lua);
		assert(r.cancelled && st.mode == TP_CHORD_IDLE);

		/* 4. Right_Alt_tap -> Return -> letter -> prefix ('m') or consumed no-op */
		tap_right_alt(&st, lua);
		tap(&st, lua, TAM_KEYSYM_Return, 28);
		assert(st.mode == TP_CHORD_SEQUENCE);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_CONSUME && st.mode == TP_CHORD_SEQUENCE);
		if (ch == 'm')
			assert(st.seq_len == 1);
		else
			assert(st.seq_len == 0);
		r = tap(&st, lua, TAM_KEYSYM_Escape, 1);
		assert(r.cancelled && st.mode == TP_CHORD_IDLE);
		r = tap(&st, lua, ch, code);
		assert(r.kind == TP_CHORD_RES_PASSTHROUGH);
	}

	tp_chord_finish(&st);
	tp_actions_finish(&acts);
	unlink(path);
}

static void test_picture_key(struct tp_lua *lua) {
	const tp_keysym_t print = TAM_KEYSYM_Print;
	struct tp_chord_state st;
	tp_chord_init(&st);

	/* Unbound, PrtSc is a key like any other. */
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	struct tp_chord_result r = tap(&st, lua, print, 99);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.sym == print);
	r = tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	assert(r.kind == TP_CHORD_RES_FINISH_CHORD && r.sym == print);

	/* Bound, it runs at once and changes nothing. */
	struct tp_settings settings;
	tp_settings_defaults(&settings);
	const char bind[] = "tp.bind('Print', function() end)";
	assert(tp_lua_exec_string(lua, bind, sizeof(bind) - 1, "print", 100000, 100,
							  &settings, &settings, NULL, 0));
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	r = tap(&st, lua, print, 99);
	assert(r.kind == TP_CHORD_RES_RUN_KEY && r.sym == print && r.keycode == 99);
	assert(!r.ended && !r.updated && !r.cancelled);
	assert(st.mode == TP_CHORD_PLURIPOTENT && st.sym == TP_KEYSYM_NoSymbol);

	/* With a modifier, built or held, it waits for Caps Lock. */
	r = tp_chord_on_key(&st, lua, print, print, 99, true, TP_MOD_META);
	assert(r.kind == TP_CHORD_RES_CONSUME);
	tp_chord_cancel(&st);
	tap(&st, lua, TAM_KEYSYM_Caps_Lock, 58);
	tap(&st, lua, TAM_KEYSYM_Super_L, 125);
	r = tap(&st, lua, print, 99);
	assert(r.kind == TP_CHORD_RES_CONSUME && st.mods == TP_MOD_META &&
		   st.sym == print);
	tp_chord_finish(&st);
}

int main(void) {
	struct tp_lua *lua = tp_lua_create();
	assert(lua != NULL);

	test_caps_lock_three_states(lua);
	test_compose_meta_and_ctrl_chords(lua);
	test_right_alt_solo_and_altgr(lua);
	test_cancel_paths(lua);
	test_menu_confirmation(lua);
	test_marks_and_compose(lua);
	test_actions_catalog_and_filter(lua);
	test_kb12_sequence_fixtures(lua);
	test_sequence_non_ascii_and_kp_enter(lua);
	test_every_letter_both_openers(lua);
	test_picture_key(lua);

	tp_lua_destroy(lua);
	puts("test_chord: ok");
	return 0;
}
