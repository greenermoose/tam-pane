/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* Type with the chord composer through the real tam-input. */
void iht_tap(struct tp_hw_keyboard *keyboard, uint32_t code) {
	iht_send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	iht_send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_RELEASED, 41);
}

/* Dispatch until the editor shows `want` as its preedit. */
static bool preedit_becomes(struct tp_server *server, struct test_client *editor,
		const struct test_ti_state *text, const char *want) {
	for (unsigned n = 0; n < 1000; n++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		assert(iht_client_roundtrip(editor, server));
		if (!strcmp(text->preedit, want))
			return true;
	}
	fprintf(stderr, "preedit: wanted '%s', got '%s'\n", want, text->preedit);
	return false;
}

/* Compose, apostrophe, waiting until the engine shows it pending. */
static bool start_accent(struct tp_server *server, struct tp_hw_keyboard *keyboard,
		struct test_client *editor, const struct test_ti_state *text) {
	iht_tap(keyboard, KEY_COMPOSE);
	iht_tap(keyboard, KEY_APOSTROPHE);
	return preedit_becomes(server, editor, text, "\xc2\xb7'");
}

static bool engine_owns_keys(struct tp_server *server,
		struct tp_hw_keyboard *keyboard, bool want) {
	for (unsigned i = 0; i < 1000; i++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
		bool owns = tp_native_ime_owns_key(server, KEY_F9);
		iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
		if (owns == want)
			return true;
	}
	return false;
}

/* No accent survives: e is an ordinary key again and nothing is committed. */
static bool plain_e(struct tp_server *server, struct tp_hw_keyboard *keyboard,
		struct test_client *editor, struct test_ti_state *text) {
	text->commit[0] = '\0';
	unsigned passed = editor->key_events;
	iht_tap(keyboard, KEY_E);
	for (unsigned n = 0; n < 1000 && editor->key_events == passed &&
			!text->commit[0]; n++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		assert(iht_client_roundtrip(editor, server));
	}
	return editor->key_events > passed && !text->commit[0];
}

int iht_test_native_compose(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer, const char *program) {
	snprintf(server->settings.kb_options, sizeof(server->settings.kb_options), "compose:menu");
	tp_keyboards_apply_settings(server);
	struct test_client editor = {0};
	iht_native_connect(&editor, server, 0, false);
	struct test_window window;
	configure_window(&editor, &window, "Compose editor");
	window.buffer = native_pixels(&editor, 64, 64, 256, WL_SHM_FORMAT_XRGB8888,
		0xffff0000, NULL);
	struct test_ti_state text = {0};
	void *ti = ih_client_text_input(&editor, &text);
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&editor, server));
	assert(iht_client_roundtrip(&editor, server));
	iht_float_window_at_origin(server, &editor, "Compose editor", 64, 64);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 4, 4));
	tp_native_pointer_button(server, 10, BTN_LEFT, true);
	tp_native_pointer_button(server, 11, BTN_LEFT, false);
	assert(iht_client_roundtrip(&editor, server));
	assert(text.entered == window.surface);
	ih_client_text_input_enable(ti);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server));

	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		setenv("WAYLAND_DISPLAY", server->socket, 1);
		execl(program, program, "us", "", "compose:menu", (char *)NULL);
		_exit(127);
	}
	/* Ready once the engine holds a key, not after a set time. */
	bool ready = false;
	for (unsigned i = 0; i < 1000 && !ready; i++) {
		assert(tp_server_dispatch(server, 5) >= 0);
		iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
		ready = tp_native_ime_owns_key(server, KEY_F9);
		iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	}
	assert(ready && waitpid(child, NULL, WNOHANG) == 0);
	assert(iht_client_roundtrip(&editor, server));

	static const struct { const char *want; uint32_t keys[5]; } cases[] = {
		{"é", {KEY_APOSTROPHE, KEY_E}},
		{"ß", {KEY_SLASH, KEY_S}},
		{"ẞ", {KEY_SLASH, KEY_LEFTSHIFT, KEY_S}},
		{"ü", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_U}},
		{"Ü", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_LEFTSHIFT, KEY_U}},
		{"ł", {KEY_SLASH, KEY_L}},
		{"ế", {KEY_APOSTROPHE, KEY_LEFTSHIFT, KEY_6, KEY_E}},
		{"„", {KEY_LEFTSHIFT, KEY_APOSTROPHE, KEY_COMMA}},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		text.commit[0] = '\0';
		unsigned commits = text.commits, passed = editor.key_events;
		iht_send_key(keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
		iht_send_key(keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
		for (size_t k = 0; k < 5 && cases[i].keys[k]; k++) {
			iht_send_key(keyboard, cases[i].keys[k], WL_KEYBOARD_KEY_STATE_PRESSED, 32);
			iht_send_key(keyboard, cases[i].keys[k], WL_KEYBOARD_KEY_STATE_RELEASED, 33);
		}
		CHECK(!tp_chord_is_composing(&server->chord) &&
			!tp_chord_is_caps_lock(&server->chord));
		for (unsigned n = 0; n < 1000 && !text.commit[0]; n++) {
			assert(tp_server_dispatch(server, 5) >= 0);
			assert(iht_client_roundtrip(&editor, server));
		}
		if (strcmp(text.commit, cases[i].want))
			fprintf(stderr, "compose: wanted %s, got '%s'\n", cases[i].want, text.commit);
		CHECK(!strcmp(text.commit, cases[i].want) && text.commits == commits + 1);
		/* Only Shift may reach the editor as a key. */
		for (unsigned n = passed; n < editor.key_events && n < 8; n++)
			CHECK(editor.keys[n] == KEY_LEFTSHIFT);
	}
	/* Escape clears what is pending. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	iht_tap(keyboard, KEY_ESC);
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));

	/* A new keymap mid-sequence: the engine reads it and carries on. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	snprintf(server->settings.kb_layout, sizeof(server->settings.kb_layout), "us,de");
	tp_keyboards_apply_settings(server);
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));
	CHECK(waitpid(child, NULL, WNOHANG) == 0);

	/* So does a switch between the two layouts. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	CHECK(tp_keyboard_next_layout(server, NULL));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));
	CHECK(tp_keyboard_next_layout(server, NULL));

	/* A password field gets no grab and keeps nothing pending. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	ih_client_text_input_set_content_type(ti, 0, 8);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, false));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	ih_client_text_input_set_content_type(ti, 0, 0);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, true));
	CHECK(plain_e(server, keyboard, &editor, &text));

	/* Locking drops the sequence. */
	CHECK(start_accent(server, keyboard, &editor, &text));
	struct test_client locker = {0};
	iht_native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	struct test_lock_state locked = {0};
	unsigned leaves = text.leaves;
	void *lock = ih_client_session_lock(&locker, &locked);
	assert(iht_client_roundtrip(&locker, server));
	CHECK(engine_owns_keys(server, keyboard, false));
	/* The editor is left, which discards its preedit (text-input-v3). */
	assert(iht_client_roundtrip(&editor, server));
	CHECK(text.leaves == leaves + 1);
	text.preedit[0] = '\0';
	/* Unlocking is valid once the lock has reached the screen. */
	for (unsigned n = 0; n < 200 && !locked.locked; n++) {
		usleep(1000);
		tp_hw_output_send_frame(server->selmon->output);
		assert(iht_client_roundtrip(&locker, server));
	}
	CHECK(locked.locked);
	ih_client_session_lock_unlock_and_destroy(lock);
	assert(iht_client_roundtrip(&locker, server));
	assert(iht_client_roundtrip(&editor, server));
	ih_client_text_input_enable(ti);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server));
	CHECK(engine_owns_keys(server, keyboard, true));
	CHECK(preedit_becomes(server, &editor, &text, ""));
	CHECK(plain_e(server, keyboard, &editor, &text));

	kill(child, SIGTERM);
	assert(waitpid(child, NULL, 0) == child);
	ih_client_text_input_destroy(ti);
	ih_client_disconnect(&locker);
	ih_client_disconnect(&editor);
	tp_server_dispatch(server, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_compose");
}
