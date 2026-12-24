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
	r = tap(&st, lua, TAM_KEYSYM_Return, 28);
	assert(!r.ended && st.mode == TP_CHORD_PLURIPOTENT);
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

	tp_lua_destroy(lua);
	puts("test_chord: ok");
	return 0;
}
