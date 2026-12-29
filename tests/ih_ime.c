/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

int iht_test_native_ime(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client editor = {0}, method = {0}, public = {0};
	iht_native_connect(&editor, server, 0, false);
	iht_native_connect(&method, server, 0, false);
	iht_native_connect(&public, server, TP_WIRE_ROLE_LOCKER | TP_WIRE_ROLE_CAPTURE, true);
	assert(editor.text_input_mgr && method.input_method_mgr && public.lock_mgr);

	struct test_window window;
	configure_window(&editor, &window, "Native IME editor");
	window.buffer = native_pixels(&editor, 64, 64, 256, WL_SHM_FORMAT_XRGB8888,
		0xffff0000, NULL);
	struct test_ti_state text = {0};
	void *ti = ih_client_text_input(&editor, &text);
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&editor, server));
	assert(iht_client_roundtrip(&editor, server));
	iht_float_window_at_origin(server, &editor, "Native IME editor", 64, 64);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 4, 4));
	tp_native_pointer_button(server, 10, BTN_LEFT, true);
	tp_native_pointer_button(server, 11, BTN_LEFT, false);
	assert(iht_client_roundtrip(&editor, server));
	CHECK(window.configured && text.entered == window.surface);

	struct test_im_state input = {0};
	void *im = ih_client_input_method(&method, &input);
	assert(iht_client_roundtrip(&method, server));
	ih_client_text_input_enable(ti);
	ih_client_text_input_set_surrounding(ti, "hello", 5, 5);
	ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
	CHECK(input.active && strcmp(input.surrounding, "hello") == 0);
	ih_client_im_set_preedit(im, "nihao", 0, 5);
	ih_client_im_commit_string(im, "ok");
	ih_client_im_commit(im, input.dones);
	assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
	CHECK(!strcmp(text.preedit, "nihao") && !strcmp(text.commit, "ok") && text.dones);

	struct wl_surface *surface = ih_client_create_surface(&method);
	void *popup = ih_client_im_get_popup_surface(im, surface);
	struct native_ime_rectangle rect = {0};
	ih_client_im_popup_listen(popup, &rect);
	struct wl_buffer *candidate = native_pixels(&method, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	native_set_buffer(surface, candidate);
	assert(iht_client_roundtrip(&method, server));
	CHECK(rect.events && rect.x == 0 && rect.y == -4 && rect.width == 2);
	CHECK(iht_native_capture_pixel(server, &public, 12, 16) == 0x00ff00);
	tp_cursor_warp(server->cursor, NULL, 12, 16);
	tp_pointer_refocus_now(server);
	tp_native_pointer_button(server, 20, BTN_LEFT, true);
	tp_native_pointer_button(server, 21, BTN_LEFT, false);
	assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
	CHECK(method.pointer_focus == surface && text.entered == window.surface && !text.leaves);

	ih_client_text_input_set_cursor_rectangle(ti, 1250, 700, 2, 4);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
	CHECK(rect.x == 0 && rect.y == -4);
	const char *output_name = server->selmon->output->name;
	assert(tp_monitor_set_mode(server, output_name, 1240, 690, 0, NULL, 0));
	for (unsigned i = 0; i < 10 && rect.x == 0; i++)
		assert(iht_client_roundtrip(&method, server));
	CHECK(rect.x == 26 && rect.y == 26);
	assert(tp_monitor_set_mode(server, output_name, 1280, 720, 0, NULL, 0));
	ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
	ih_client_text_input_commit(ti);
	assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));

	struct test_im_grab_state keys = {0};
	void *grab = ih_client_im_grab_keyboard(im, &keys);
	assert(iht_client_roundtrip(&method, server));
	CHECK(keys.keymap && keys.repeat && keys.modifiers);
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-ime-test",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	assert(iht_client_roundtrip(&method, server));
	CHECK(!keys.key_events);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 32);
	assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
	CHECK(keys.key_events == 1 && keys.last_key == KEY_A && !editor.key_events);

	struct test_client *lockers[] = {&public, NULL};
	struct test_client native_locker = {0};
	iht_native_connect(&native_locker, server, TP_WIRE_ROLE_LOCKER, false);
	lockers[1] = &native_locker;
	for (size_t i = 0; i < sizeof(lockers) / sizeof(lockers[0]); i++) {
		struct test_client *locker = lockers[i];
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(locker);
		struct test_lock_surf_state state = {.client = locker, .surface = cover};
		void *role = ih_client_session_lock_surface(lock, cover, locker->output, &state);
		for (unsigned j = 0; j < 200 && (!locked.locked || !state.configured); j++) {
			assert(iht_client_roundtrip(locker, server));
			usleep(1000);
		}
		assert(locked.locked && state.configured);
		for (unsigned j = 0; j < 10 && locker->keyboard_focus != cover; j++)
			assert(iht_client_roundtrip(locker, server));
		assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
		CHECK(!input.active && !text.entered);
		unsigned ime_keys = keys.key_events;
		if (!i) {
			CHECK(ime_keys == 2 && keys.last_key == KEY_A);
			iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 40);
		}
		iht_send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
		iht_send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
		assert(iht_client_roundtrip(locker, server) && iht_client_roundtrip(&method, server));
		CHECK(locker->keyboard_focus == cover && locker->key_events == 2);
		CHECK(keys.key_events == ime_keys);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(iht_client_roundtrip(locker, server));
		ih_client_proxy_destroy(role);
		ih_client_surface_destroy(cover);
		assert(iht_client_roundtrip(locker, server));
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.entered == window.surface && !server->locked);
		ih_client_text_input_enable(ti);
		ih_client_text_input_set_cursor_rectangle(ti, 10, 10, 2, 4);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
		CHECK(input.active);
	}

	ih_client_im_popup_destroy(popup);
	ih_client_surface_destroy(surface);
	surface = NULL;
	ih_client_buffer_destroy(candidate);
	candidate = NULL;
	assert(iht_client_roundtrip(&method, server));

	/* KB04: IPC insert-text over the live socket for every reply. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc && fc->id != 0);
		uint64_t wid = fc->id;
		char reply[256];

		/* 1. inserted: 10,000-character multi-byte UTF-8 macro. */
		size_t macro_len = 5000 * 5;
		char *macro = malloc(macro_len + 1);
		assert(macro);
		for (size_t i = 0; i < 5000; i++)
			memcpy(macro + i * 5, "\xc3\xa9\xe6\xbc\xa2", 5);
		macro[macro_len] = '\0';
		text.accum = calloc(1, macro_len + 64);
		assert(text.accum);
		text.accum_cap = macro_len + 64;
		text.accum_len = 0;
		unsigned before_commits = text.commits, before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, macro, macro_len,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 7 && text.dones == before_dones + 7);
		CHECK(text.accum_len == macro_len && memcmp(text.accum, macro, macro_len) == 0);
		free(text.accum);
		text.accum = NULL;
		text.accum_cap = 0;
		free(macro);

		/* 2. focus-changed: wrong window ID sends nothing. */
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid + 99, "nope", 4,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nfocus-changed\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 3. composing: active preedit refuses and sends nothing. */
		ih_client_im_set_preedit(im, "かな", 0, 6);
		ih_client_im_commit(im, input.dones);
		assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "mid", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ncomposing\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);
		ih_client_im_set_preedit(im, "", 0, 0);
		ih_client_im_commit(im, input.dones);
		assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));

		/* 4. sensitive: password purpose and hidden_text hint send nothing. */
		ih_client_text_input_set_content_type(ti, 0, 8);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "pw", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nsensitive\nEND\n") == 0);
		ih_client_text_input_set_content_type(ti, 0x40, 0);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "hid", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nsensitive\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 5. terminal-multiline: terminal refuses \n, accepts single-line. */
		ih_client_text_input_set_content_type(ti, 0, 13);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "a\nb", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nterminal-multiline\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "ok", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 && strcmp(text.commit, "ok") == 0);
		ih_client_text_input_set_content_type(ti, 0, 0);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));

		/* 6. no-editor: disabled text input sends nothing. */
		ih_client_text_input_disable(ti);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "off", 3,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nno-editor\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 7. locked: locked session replies locked and sends nothing. */
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server));
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(&native_locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state lstate = {.client = &native_locker, .surface = cover};
		void *lrole = ih_client_session_lock_surface(lock, cover, native_locker.output, &lstate);
		for (unsigned j = 0; j < 200 && (!locked.locked || !lstate.configured); j++) {
			assert(iht_client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		assert(locked.locked && server->locked);
		before_commits = text.commits;
		before_dones = text.dones;
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "lk", 2,
			reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nlocked\nEND\n") == 0);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(iht_client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(lrole);
		ih_client_surface_destroy(cover);
		assert(iht_client_roundtrip(&native_locker, server) && iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits && text.dones == before_dones);

		/* 8. Invalid UTF-8 and over-40,000 length return ERR. */
		CHECK(iht_ipc_test_insert_text(&editor, server, ipc_sock, wid, "\xff\xfe", 2,
			reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "insert-text 0x1 40001\n",
			reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		/* Re-enable editor for remaining test steps. */
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
	}

	/* KB09: load action files via libtam-actions, run by all 4 routes,
	 * report Lua conflicts, preserve last-good on bad reload, keep VT/emergency. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc && fc->id != 0);
		uint64_t wid = fc->id;
		char reply[8192];
		char saved_cfg[PATH_MAX];
		snprintf(saved_cfg, sizeof(saved_cfg), "%s", server->config_path);

		char tmp_cfg[] = "/tmp/tp-kb09-cfg-XXXXXX";
		int cfg_fd = mkstemp(tmp_cfg);
		assert(cfg_fd >= 0);
		close(cfg_fd);
		tp_server_set_config_path(server, tmp_cfg);

		char tmp_act[] = "/tmp/tp-kb09-act-XXXXXX";
		int act_fd = mkstemp(tmp_act);
		assert(act_fd >= 0);
		close(act_fd);
		unlink(tmp_act);

		/* 1. Without a user file: count=0, VT and emergency keys work. */
		setenv("TAMLINUX_ACTIONS_FILE", tmp_act, 1);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "actions\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "actions\tsha256=") != NULL);
		CHECK(strstr(reply, "\tcount=0\tconflicts=0\n") != NULL);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "run-action nope\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		server->change_vt = iht_mock_change_vt;
		iht_last_vt = 0;
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 81);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 82);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 83);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 84);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 85);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 86);
		CHECK(iht_last_vt == 1);

		/* Emergency quit works with no action file. */
		server->quit_requested = false;
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 87);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 88);
		iht_send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 89);
		iht_send_key(keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 90);
		iht_send_key(keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 91);
		iht_send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 92);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 93);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 94);
		CHECK(server->quit_requested);
		server->quit_requested = false;

		/* 2. Write valid actions file, reload, inspect actions & binds. */
		const char *good_doc =
			"version 1\n"
			"action sig-kb09\n"
			"  title UniqueSigKB09\n"
			"  context editor\n"
			"  chord Meta+Alt+k\n"
			"  text Hello KB09\n"
			"end\n"
			"action desk-conflict\n"
			"  title Conflict Close\n"
			"  context desktop\n"
			"  chord Meta+w\n"
			"  command close\n"
			"end\n"
			"action tpl-kb09\n"
			"  title Template KB09\n"
			"  context editor\n"
			"  template Hello ${1:world}\n"
			"end\n";
		FILE *af = fopen(tmp_act, "wb");
		assert(af != NULL);
		fwrite(good_doc, 1, strlen(good_doc), af);
		fclose(af);

		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "actions\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "\tcount=3\tconflicts=1\n") != NULL);
		CHECK(strstr(reply, "action\tid=sig-kb09\t") != NULL);
		CHECK(strstr(reply, "conflict\tid=desk-conflict\tchord=Meta+w\t") != NULL);
		/* Text body must never appear in actions query output. */
		CHECK(strstr(reply, "Hello KB09") == NULL);

		char good_sha[65];
		snprintf(good_sha, sizeof(good_sha), "%s", tp_actions_sha256(&server->actions));
		CHECK(strlen(good_sha) == 64);

		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "binds\n",
								reply, sizeof(reply)));
		CHECK(strstr(reply, "action=action:sig-kb09") != NULL);

		/* Route A: held chord Meta+Alt+k (fires once on release). */
		unsigned before_commits = text.commits;
		iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 95);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 96);
		iht_send_key(keyboard, KEY_K, WL_KEYBOARD_KEY_STATE_PRESSED, 97);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits);
		iht_send_key(keyboard, KEY_K, WL_KEYBOARD_KEY_STATE_RELEASED, 98);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 99);
		iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 100);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route B: built chord (CapsLock, Meta, Alt, k, CapsLock). */
		before_commits = text.commits;
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_LEFTMETA);
		iht_tap_key(keyboard, KEY_LEFTALT);
		iht_tap_key(keyboard, KEY_K);
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route C: composer menu search ("uniquesig") + confirm. */
		before_commits = text.commits;
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_LEFTSHIFT);
		iht_tap_key(keyboard, KEY_LEFTSHIFT);
		static const uint32_t qkeys[] = {KEY_U, KEY_N, KEY_I, KEY_Q, KEY_U, KEY_E};
		for (size_t qi = 0; qi < sizeof(qkeys) / sizeof(qkeys[0]); qi++)
			iht_tap_key(keyboard, qkeys[qi]);
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		/* Route D: IPC run-action by ID (with and without 0xID). */
		before_commits = text.commits;
		char run_cmd[128];
		snprintf(run_cmd, sizeof(run_cmd), "run-action sig-kb09 0x%llx\n",
				 (unsigned long long)wid);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, run_cmd,
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello KB09") == 0);

		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "run-action tpl-kb09\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);

		/* 3. Broken edit during session keeps last-good set and reports file:line. */
		const char *bad_doc =
			"version 1\n"
			"action broken\n"
			"  unknown_kw 1\n"
			"end\n";
		af = fopen(tmp_act, "wb");
		assert(af != NULL);
		fwrite(bad_doc, 1, strlen(bad_doc), af);
		fclose(af);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strncmp(reply, "ERR ", 4) == 0);
		CHECK(strstr(reply, tmp_act) != NULL && strstr(reply, ":3:") != NULL);
		CHECK(strcmp(tp_actions_sha256(&server->actions), good_sha) == 0);
		before_commits = text.commits;
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "run-action sig-kb09\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\ninserted\nEND\n") == 0);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits + 1);

		/* Emergency quit and VT switch still work with a bad file on disk. */
		iht_last_vt = 0;
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 102);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 103);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 104);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 105);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 106);
		CHECK(iht_last_vt == 1);

		/* 4. Locked screen: run-action refuses with locked; VT still works. */
		struct test_lock_state locked = {0};
		void *lock = ih_client_session_lock(&native_locker, &locked);
		struct wl_surface *cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state lstate = {.client = &native_locker, .surface = cover};
		void *lrole = ih_client_session_lock_surface(lock, cover, native_locker.output, &lstate);
		for (unsigned j = 0; j < 200 && (!locked.locked || !lstate.configured); j++) {
			assert(iht_client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		assert(locked.locked && server->locked);
		before_commits = text.commits;
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "run-action sig-kb09\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nlocked\nEND\n") == 0);
		iht_last_vt = 0;
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 107);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 108);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 109);
		iht_send_key(keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 110);
		iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 111);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 112);
		CHECK(iht_last_vt == 1);
		ih_client_session_lock_unlock_and_destroy(lock);
		assert(iht_client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(lrole);
		ih_client_surface_destroy(cover);
		assert(iht_client_roundtrip(&native_locker, server) && iht_client_roundtrip(&editor, server));
		CHECK(text.commits == before_commits);

		/* Clean up temp files and restore empty action state. */
		server->change_vt = NULL;
		unlink(tmp_act);
		unsetenv("TAMLINUX_ACTIONS_FILE");
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		unlink(tmp_cfg);
		tp_server_set_config_path(server, saved_cfg);
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
	}

	/* KB13: show and run sequences in the composer, emit sequence chord events,
	 * draw non-ASCII titles as action IDs, preserve Ctrl+Escape as a chord,
	 * and clear on focus change, lock, keymap change, and reload. */
	{
		const char *ipc_sock = getenv("TAM_PANE_SOCKET");
		assert(ipc_sock && *ipc_sock);
		struct tp_client *fc = tp_focused(server);
		assert(fc != NULL);
		char reply[8192];
		char saved_cfg[PATH_MAX];
		snprintf(saved_cfg, sizeof(saved_cfg), "%s", server->config_path);

		char tmp_cfg[] = "/tmp/tp-kb13-cfg-XXXXXX";
		int cfg_fd = mkstemp(tmp_cfg);
		assert(cfg_fd >= 0);
		close(cfg_fd);
		tp_server_set_config_path(server, tmp_cfg);

		char tmp_act[] = "/tmp/tp-kb13-act-XXXXXX";
		int act_fd = mkstemp(tmp_act);
		assert(act_fd >= 0);
		const char *seq_doc =
			"version 1\n"
			"action signature\n"
			"  title Signature\n"
			"  context editor\n"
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
			"action cafe-id\n"
			"  title Caf\xc3\xa9\n"
			"  context editor\n"
			"  sequence c a\n"
			"  text Bonjour\n"
			"end\n"
			"action toggle-f\n"
			"  title Toggle Float\n"
			"  context desktop\n"
			"  sequence d f\n"
			"  command toggle_float\n"
			"end\n"
			"action ctrl-esc-float\n"
			"  title Escape Float\n"
			"  context desktop\n"
			"  chord Ctrl+Escape\n"
			"  command toggle_float\n"
			"end\n";
		assert(write(act_fd, seq_doc, strlen(seq_doc)) == (ssize_t)strlen(seq_doc));
		close(act_fd);
		setenv("TAMLINUX_ACTIONS_FILE", tmp_act, 1);

		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);

		/* Subscribe to chord events over IPC. */
		int sub_fd = iht_ipc_test_connect(ipc_sock);
		assert(sub_fd >= 0);
		const char *sub_req = "subscribe chord\n";
		assert(write(sub_fd, sub_req, strlen(sub_req)) == (ssize_t)strlen(sub_req));
		char evbuf[8192];
		size_t evlen = 0;
		evbuf[0] = '\0';
		for (unsigned j = 0; j < 20; j++) {
			assert(iht_pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
				if (strstr(evbuf, "OK\n"))
					break;
			}
			usleep(1000);
		}
		CHECK(strstr(evbuf, "OK\n") != NULL);
		evlen = 0;
		evbuf[0] = '\0';

		/* 1. CapsLock -> Return -> m -> s runs signature and emits chord events. */
		unsigned before_commits = text.commits;
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		iht_tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE && server->chord.seq_len == 1);
		iht_tap_key(keyboard, KEY_S);
		assert(iht_client_roundtrip(&editor, server));
		for (unsigned j = 0; j < 20; j++) {
			assert(iht_pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
			}
			usleep(1000);
		}
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Best wishes,\nSam") == 0);
		CHECK(strstr(evbuf, "event\tchord.start\tmode=pluripotent") != NULL);
		CHECK(strstr(evbuf, "event\tchord.update\tmode=sequence\t") != NULL);
		CHECK(strstr(evbuf, "\tsequence=\tnext=c:+2 actions,d:+2 actions,m:+2 actions") != NULL ||
			  strstr(evbuf, "\tsequence=\tnext=c:") != NULL);
		CHECK(strstr(evbuf, "\tsequence=m\tnext=g:Greeting,s:Signature") != NULL);
		CHECK(strstr(evbuf, "event\tchord.end\t") != NULL &&
			  strstr(evbuf, "\tresult=sequence\taction=signature\t") != NULL);
		/* Text bodies must never appear in chord events. */
		CHECK(strstr(evbuf, "Best wishes") == NULL);

		/* 2. Non-ASCII title ('Café') falls back to action ID 'cafe-id' in events. */
		evlen = 0;
		evbuf[0] = '\0';
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		iht_tap_key(keyboard, KEY_C);
		iht_tap_key(keyboard, KEY_ESC);
		assert(iht_client_roundtrip(&editor, server));
		for (unsigned j = 0; j < 20; j++) {
			assert(iht_pump(&editor, server));
			ssize_t n = read(sub_fd, evbuf + evlen, sizeof(evbuf) - 1 - evlen);
			if (n > 0) {
				evlen += (size_t)n;
				evbuf[evlen] = '\0';
			}
			usleep(1000);
		}
		CHECK(strstr(evbuf, "\tsequence=c\tnext=a:cafe-id") != NULL);
		CHECK(strstr(evbuf, "event\tchord.cancel\t") != NULL);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* After Escape cancel, next key types normally into focused client/IME. */
		unsigned keys_before = keys.key_events;
		iht_tap_key(keyboard, KEY_A);
		assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
		CHECK(keys.key_events > keys_before && keys.last_key == KEY_A);

		/* 3. Right Alt tap -> Return -> m -> g runs greeting. */
		before_commits = text.commits;
		iht_tap_key(keyboard, KEY_RIGHTALT);
		iht_tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		iht_tap_key(keyboard, KEY_M);
		iht_tap_key(keyboard, KEY_G);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(text.commits == before_commits + 1 &&
			  strcmp(text.commit, "Hello there,") == 0);

		/* 4. Held Ctrl+Escape in sequence dispatches chord (not cancel). */
		bool was_floating = fc->floating;
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		iht_tap_key(keyboard, KEY_M);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 113);
		iht_send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED, 114);
		iht_send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_RELEASED, 115);
		iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 116);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		CHECK(fc->floating != was_floating);
		/* Restore floating state via sequence d f. */
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		iht_tap_key(keyboard, KEY_D);
		iht_tap_key(keyboard, KEY_F);
		assert(iht_client_roundtrip(&editor, server));
		CHECK(fc->floating == was_floating);

		/* 5. Context resets: focus change, lock, keymap change, reload. */
		/* 5a. Focus change */
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		iht_tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tp_focus(server, NULL);
		CHECK(server->chord.mode == TP_CHORD_IDLE);
		tp_focus(server, fc);
		assert(iht_client_roundtrip(&editor, server));

		/* 5b. Screen lock */
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		iht_tap_key(keyboard, KEY_M);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		struct test_lock_state k13_locked = {0};
		void *k13_lock = ih_client_session_lock(&native_locker, &k13_locked);
		struct wl_surface *k13_cover = ih_client_create_surface(&native_locker);
		struct test_lock_surf_state k13_lstate = {.client = &native_locker, .surface = k13_cover};
		void *k13_lrole = ih_client_session_lock_surface(k13_lock, k13_cover, native_locker.output, &k13_lstate);
		for (unsigned j = 0; j < 200 && (!k13_locked.locked || !k13_lstate.configured); j++) {
			assert(iht_client_roundtrip(&native_locker, server));
			usleep(1000);
		}
		CHECK(server->locked && server->chord.mode == TP_CHORD_IDLE);
		ih_client_session_lock_unlock_and_destroy(k13_lock);
		assert(iht_client_roundtrip(&native_locker, server));
		ih_client_proxy_destroy(k13_lrole);
		ih_client_surface_destroy(k13_cover);
		assert(iht_client_roundtrip(&native_locker, server) && iht_client_roundtrip(&editor, server));

		/* 5c. Keymap change */
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		tp_keyboards_apply_settings(server);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* 5d. Reload */
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_ENTER);
		assert(server->chord.mode == TP_CHORD_SEQUENCE);
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		CHECK(server->chord.mode == TP_CHORD_IDLE);

		/* Next key after reset types normally. */
		keys_before = keys.key_events;
		iht_tap_key(keyboard, KEY_X);
		assert(iht_client_roundtrip(&method, server) && iht_client_roundtrip(&editor, server));
		CHECK(keys.key_events > keys_before && keys.last_key == KEY_X);

		close(sub_fd);
		unlink(tmp_act);
		unsetenv("TAMLINUX_ACTIONS_FILE");
		CHECK(iht_ipc_test_exchange(&editor, server, ipc_sock, "reload\n",
								reply, sizeof(reply)));
		CHECK(strcmp(reply, "OK\nEND\n") == 0);
		unlink(tmp_cfg);
		tp_server_set_config_path(server, saved_cfg);
		ih_client_text_input_enable(ti);
		ih_client_text_input_commit(ti);
		assert(iht_client_roundtrip(&editor, server) && iht_client_roundtrip(&method, server));
	}
	iht_float_window_at_origin(server, &editor, "Native IME editor", 64, 64);
	ih_client_surface_attach(window.surface, window.buffer, 0, 0);
	ih_client_surface_commit(window.surface);
	assert(iht_client_roundtrip(&editor, server));
	CHECK(iht_native_capture_pixel(server, &public, 12, 16) == 0xff0000);

	struct test_window public_window;
	configure_window(&public, &public_window, "Public keyboard handoff");
	public_window.buffer = native_pixels(&public, 320, 240, 1280,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	for (unsigned i = 0; i < 20 && !public_window.configured; i++)
		assert(iht_client_roundtrip(&public, server));
	assert(public_window.configured && iht_client_roundtrip(&public, server));
	iht_float_window_at_origin(server, &public, "Public keyboard handoff", 320, 240);

	unsigned ime_keys = keys.key_events;
	iht_send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	assert(iht_client_roundtrip(&method, server));
	CHECK(keys.key_events == ime_keys + 1 && keys.last_key == KEY_SLASH);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 200, 200));
	CHECK(tp_native_pointer_button(server, 51, BTN_LEFT, true));
	assert(iht_client_roundtrip(&public, server) && iht_client_roundtrip(&method, server));
	CHECK(public.keyboard_focus == public_window.surface && !public.slash_on_enter);
	CHECK(keys.key_events == ime_keys + 1 && !input.active);
	unsigned public_keys = public.key_events;
	iht_send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 52);
	assert(iht_client_roundtrip(&public, server));
	CHECK(public.key_events == public_keys);
	iht_send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	iht_send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_RELEASED, 54);
	assert(iht_client_roundtrip(&public, server) && iht_client_roundtrip(&method, server));
	/* Prod keeps routing keys to the IM grab until it is released, even
	 * after focus moves; wlroots dropped the grab on focus change. */
	CHECK(public.key_events == public_keys && keys.key_events == ime_keys + 4);

	ih_client_toplevel_destroy(public_window.toplevel);
	ih_client_xdg_surface_destroy(public_window.xdg_surface);
	ih_client_surface_destroy(public_window.surface);
	ih_client_buffer_destroy(public_window.buffer);
	ih_client_im_grab_release(grab);
	ih_client_surface_destroy(surface);
	ih_client_buffer_destroy(candidate);
	ih_client_im_destroy(im);
	ih_client_text_input_destroy(ti);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_buffer_destroy(window.buffer);
	ih_client_disconnect(&native_locker);
	ih_client_disconnect(&editor);
	ih_client_disconnect(&method);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_ime");
}
