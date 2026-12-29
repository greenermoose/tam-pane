/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

int iht_test_dock_popup(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_hw_keyboard *keyboard, const char *dock, const char *menu, const char *preview)
{
	struct test_client client = { .shm_fd = -1 };
	iht_dock_binary = dock;
	struct tp_monitor *primary = s->selmon;
	pid_t child = -1;
	int result = 1;

	if (!ih_client_connect(&client, s->socket) || !primary)
		goto cleanup;
	for (int i = 0; i < 200 && !ih_globals_ready(&client); i++)
		if (!iht_pump(&client, s)) goto cleanup;
	if (!ih_globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	configure_window(&client, &client.windows[0], "before-go");
	for (int i = 0; i < 200 && !client.keyboard_focus; i++)
		if (!iht_pump(&client, s)) goto cleanup;
	if (client.keyboard_focus != client.windows[0].surface)
		goto cleanup;

	struct tp_hw_output *output = tp_headless_add_output(primary->output->backend, 440, 480);
	if (!output || !output->data || !tp_monitor_set_scale(s, output->name, 1.25))
		goto cleanup;
	struct tp_monitor *narrow = output->data;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (preview) {
		char path[PATH_MAX * 2];
		const char *slash = strrchr(dock, '/');
		if (!slash || snprintf(path, sizeof(path), "%.*s:%s",
				(int)(slash - dock), dock, getenv("PATH")) >= (int)sizeof(path) ||
		    setenv("PATH", path, 1) != 0 ||
		    !tp_lua_load_file(s->lua, preview, true, &s->settings, &s->settings))
			goto cleanup;
	}
	const char *weather_fixture = getenv("TAM_DOCK_WEATHER_FIXTURE");
	const char *tides_fixture = getenv("TAM_DOCK_TIDES_FIXTURE");
	const char *agents_fixture = getenv("TAM_DOCK_AGENTS_FIXTURE");
	const char *monitor_fixture = getenv("TAM_DOCK_MONITOR_FIXTURE");
	const char *fixtures[] = {weather_fixture, tides_fixture, agents_fixture};
	for (size_t f = 0; f < sizeof(fixtures) / sizeof(fixtures[0]); f++) {
		if (!fixtures[f])
			continue;
		pid_t seed = fork();
		if (seed == 0) {
			execl(fixtures[f], fixtures[f], runtime, (char *)NULL);
			_exit(127);
		}
		int status;
		if (seed < 0 || waitpid(seed, &status, 0) != seed || !WIFEXITED(status) || WEXITSTATUS(status))
			goto cleanup;
	}
	char layout[PATH_MAX], hidden[PATH_MAX], version_notes[PATH_MAX];
	snprintf(version_notes, sizeof(version_notes), "%s/dock-version-notes", runtime);
	snprintf(layout, sizeof(layout), "%s/dock-layout.json", runtime);
	const char *dirs[] = {".local", ".local/state", ".local/state/tamlinux",
		".local/state/tamlinux/toggles"};
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(hidden, sizeof(hidden), "%s/%s", runtime, dirs[i]);
		if (mkdir(hidden, 0700) < 0 && errno != EEXIST)
			goto cleanup;
	}
	snprintf(hidden, sizeof(hidden), "%s/.local/state/tamlinux/toggles/bar-off", runtime);
	char desktop[PATH_MAX];
	snprintf(desktop, sizeof(desktop), "%s/applications", runtime);
	if (mkdir(desktop, 0700) < 0 && errno != EEXIST)
		goto cleanup;
	snprintf(desktop, sizeof(desktop), "%s/applications/fixture.desktop", runtime);
	FILE *entry = fopen(desktop, "w");
	if (!entry)
		goto cleanup;
	fputs("[Desktop Entry]\nType=Application\nName=P\nExec=/usr/bin/true\n", entry);
	if (fclose(entry) != 0)
		goto cleanup;
	if (getenv("TAM_DOCK_TEST_TIMEZONE") && !iht_dock_clock_cache(runtime))
		goto cleanup;
	/* A run proves either Go and the gear, or the one part it is given. */
	const bool part = getenv("TAM_DOCK_START_HEIGHT_PROOF") ||
		getenv("TAM_DOCK_PROMPT_PROOF") || getenv("TAM_DOCK_WIDGET_PROOF") ||
		getenv("TAM_DOCK_DRAG_PROOF") || getenv("TAM_DOCK_PICKER_PROOF") ||
		getenv("TAM_DOCK_VERSION_PROOF") || getenv("TAM_DOCK_TEST_TIMEZONE") ||
		weather_fixture || tides_fixture || agents_fixture || monitor_fixture;
	for (int bottom = 0; bottom < 2; bottom++) {
		struct tp_monitor *m = bottom ? narrow : primary;
		if (!iht_dock_layout(layout, bottom))
			goto cleanup;
		child = fork();
		if (child == 0) {
			sigset_t mask;
			sigemptyset(&mask);
			sigprocmask(SIG_SETMASK, &mask, NULL);
			setenv("HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CONFIG_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_DATA_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CACHE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("TAMLINUX_CLOCK_OFFLINE", "1", 1);
			setenv("TAMLINUX_WEATHER_OFFLINE", "1", 1);
			setenv("TAMLINUX_TIDES_OFFLINE", "1", 1);
			setenv("TAMLINUX_AGENTS_OFFLINE", "1", 1);
			const char *weather_bin = getenv("TAM_DOCK_WEATHER_BIN");
			if (monitor_fixture) {
				setenv("TAMLINUX_MONITOR_OFFLINE", "1", 1);
				setenv("TAMLINUX_MONITOR_FIXTURE", monitor_fixture, 1);
			}
			if ((weather_fixture || tides_fixture || agents_fixture || monitor_fixture) && weather_bin) {
				setenv("TAMLINUX_BIN", weather_bin, 1);
				setenv("XDG_STATE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			}
			setenv("TAMLINUX_BAR_EXCLUSIVE", "1", 1);
			setenv("TAMLINUX_BAR_LAYOUT", layout, 1);
			if (getenv("TAM_DOCK_VERSION_PROOF")) {
				setenv("TAMLINUX_VERSION", "0.7.8-a", 1);
				setenv("TAMLINUX_VERSION_NOTES", version_notes, 1);
			}
			unsetenv("TAMLINUX_OUTPUT");
			if (preview)
				execl(dock, dock, "--menu", menu, "--menu-control", (char *)NULL);
			else
				execl(dock, dock, "--menu", menu, (char *)NULL);
			_exit(127);
		}
		if (child < 0)
			goto cleanup;
		for (int i = 0; i < 200 && m->area.h - m->usable.h != 34; i++)
			if (!iht_pump(&client, s)) goto cleanup;
		if (m->area.h - m->usable.h != 34)
			goto cleanup;
		if (!part && (!iht_dock_go_hover_trial(s, &client, pointer, keyboard, m, bottom) ||
		    !iht_dock_go_rail_trial(s, &client, pointer, keyboard, m, bottom) ||
		    !iht_dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, bottom))) {
			fprintf(stderr, "headless: Go entry points failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		for (int trial = 0; !part && trial < (bottom ? 7 : 5); trial++) {
			int bar_y = m->area.y + (bottom ? m->area.h - 10 : 10);
			int popup_y = m->area.y + (bottom ? m->area.h - 39 : 39);
			bool right = trial % 2;
			int x = m->area.x + (right ? m->area.w - 2 : 1);
			unsigned button = right ? BTN_RIGHT : BTN_LEFT;
			iht_dock_press(s, pointer, x, bar_y, button);
			struct tp_wire_surface *popup = NULL;
			for (int i = 0; i < 200 && !popup; i++) {
				if (!iht_pump(&client, s)) goto cleanup;
				popup = iht_dock_popup_at(s, x, popup_y);
			}
			iht_emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_RELEASED, 202);
			if (!iht_dock_popup_focused(s, popup)) {
				fprintf(stderr, "Go %s: popup %d, grab %d, keyboard focus %d\n",
					bottom ? "bottom" : "top", popup != NULL, popup && iht_dock_popup_focused(s, popup),
					popup && tp_native_keyboard_surface(s) == popup);
				goto cleanup;
			}
			struct tp_rect box = iht_dock_popup_geometry(popup);
			if (box.x < 0 || box.x + box.w > m->area.w ||
			    (bottom ? box.y != -box.h : box.y != 34) ||
			    box.h + 34 > m->area.h)
				goto cleanup;
			switch (trial) {
			case 0: {
				const uint32_t keys[] = {KEY_Q, KEY_TAB, KEY_ENTER};
				for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
					uint32_t seq = iht_dock_wire_seq(popup);
					iht_dock_key(keyboard, keys[i]);
					if (!iht_dock_redrawn(s, &client, popup, x, popup_y, seq)) {
						fprintf(stderr, "Go: key %u did not redraw the popup\n", keys[i]);
						goto cleanup;
					}
				}
				uint32_t seq = iht_dock_wire_seq(popup);
				iht_dock_press(s, pointer, m->area.x + box.x + 20,
					(bottom ? m->area.y + m->area.h - 34 - box.h :
					 m->area.y + 34) + 24, BTN_LEFT);
				iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				if (!iht_dock_redrawn(s, &client, popup, x, popup_y, seq))
					goto cleanup;
				iht_dock_key(keyboard, KEY_ESC);
				break;
			}
			case 1:
			case 2: {
				/* Hit another client, then a bar on the other output. */
				struct tp_monitor *other = bottom ? primary : narrow;
				int outside_x = trial == 2 ? other->area.x + 1 :
					primary->area.x + 100; /* clear of the wide Go menu */
				int outside_y = trial == 2 ? other->area.y +
					(bottom ? other->area.h - 10 : 10) :
					primary->area.y + primary->area.h / 2;
				iht_dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
				iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				break;
			}
			case 3: {
				int fd = open(hidden, O_CREAT | O_WRONLY, 0600);
				if (fd < 0)
					goto cleanup;
				close(fd);
				if (iht_dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				break;
			}
			case 4:
				if (!iht_dock_layout(layout, !bottom) ||
				    iht_dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				break;
			case 5:
				destroy_window(&client.windows[0]);
				for (int i = 0; i < 15; i++)
					if (!iht_pump(&client, s)) goto cleanup;
				if (!tp_monitor_set_enabled(s, output->name, false, NULL, 0))
					goto cleanup;
				break;
			case 6:
				iht_dock_key(keyboard, KEY_ESC);
				break;
			}
			for (int i = 0; i < 900 && (tp_native_grab_window(s) ||
			     client.keyboard_focus != client.windows[0].surface); i++)
				if (!iht_pump(&client, s)) goto cleanup;
			if (client.keyboard_focus != client.windows[0].surface || tp_native_grab_window(s) ||
			    iht_dock_popup_at(s, x, popup_y) != NULL) {
				fprintf(stderr, "Go %s trial %d: dismissal or focus restoration failed "
					"(grab %d, focus %d, reservation %d)\n",
					bottom ? "bottom" : "top", trial, tp_native_grab_window(s) != tp_wire_surface_window(NULL),
					client.keyboard_focus == client.windows[0].surface,
					m->area.h - m->usable.h);
				goto cleanup;
			}
			if (trial == 3) {
				if (!iht_dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, false) ||
				    unlink(hidden) < 0)
					goto cleanup;
			}
			if (trial == 4 && !iht_dock_layout(layout, bottom))
				goto cleanup;
			if (trial == 5 && bottom &&
			    !tp_monitor_set_enabled(s, output->name, true, NULL, 0))
				goto cleanup;
			if (trial >= 3 && trial <= 5) {
				if (iht_dock_ask(s, &client, "reload", "ok") != 1)
					goto cleanup;
				for (int i = 0; i < 900; i++) {
					if ((bottom ? m->area.h - m->usable.h == 34 &&
					     m->usable.y == m->area.y :
					     m->usable.y - m->area.y == 34))
						break;
					if (!iht_pump(&client, s)) goto cleanup;
				}
			}
		}
		if (bottom && !part) {
			configure_window(&client, &client.windows[0], "before-gear");
			for (int i = 0; i < 200 && !client.keyboard_focus; i++)
				if (!iht_pump(&client, s)) goto cleanup;
		}
		if (preview && !part && !iht_dock_shortcut_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock shortcut proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF") &&
		    !iht_dock_start_height_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: Start menu height proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_PROMPT_PROOF") &&
		    !iht_dock_prompt_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock prompt proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_DRAG_PROOF") &&
		    !iht_dock_drag_trial(s, &client, pointer, keyboard, m,
			bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock drag proof failed from the %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_PICKER_PROOF") &&
		    !iht_dock_picker_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: region picker proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		const char *helper = getenv("TAM_DOCK_SELECT_HELPER");
		if (!bottom && preview && helper &&
		    !iht_dock_legacy_select_trial(s, &client, keyboard, helper)) {
			fputs("headless: legacy tam-menu-select proof failed\n", stderr);
			goto cleanup;
		}
		if (!iht_dock_crowded_layout(layout, "tamlinux.network", bottom))
			goto cleanup;
		if (!iht_dock_reload(s, &client))
			goto cleanup;
		if (!part && !iht_dock_gear_trial(s, &client, pointer, keyboard, narrow, primary, bottom)) {
			fprintf(stderr, "headless: the gear failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_WIDGET_PROOF") &&
		    !iht_dock_widget_trial(s, &client, pointer, keyboard, m,
		        bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock widget proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (agents_fixture && !iht_dock_agents_trial(s, &client, pointer, primary, layout, bottom)) {
			fprintf(stderr, "headless: agent hover failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (monitor_fixture && !iht_dock_monitor_trial(s, &client, pointer, keyboard, primary,
		        narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock monitor failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_VERSION_PROOF") &&
		    !iht_dock_version_trial(s, &client, pointer, keyboard, m, narrow,
		bottom ? primary : narrow, layout, version_notes, bottom)) {
			fprintf(stderr, "headless: dock version proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_TEST_TIMEZONE") &&
		    !iht_dock_clock_trial(s, &client, pointer, keyboard, m,
			bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock clock proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (weather_fixture && !iht_dock_weather_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock weather proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (tides_fixture && !iht_dock_tides_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock tides proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
		child = -1;
		for (int i = 0; i < 200 && m->area.h != m->usable.h; i++)
			if (!iht_pump(&client, s)) goto cleanup;
	}
	if (agents_fixture)
		puts("headless: agent rail hover on both edges");
	if (getenv("TAM_DOCK_TEST_TIMEZONE"))
		puts("headless: dock clock gestures on both edges");
	if (monitor_fixture)
		puts("headless: dock monitor panel, list and the gear on both edges");
	if (weather_fixture)
		puts("headless: dock weather hover, gestures and the gear on both edges");
	if (tides_fixture)
		puts("headless: dock tides hover, gestures, curve keys and the gear on both edges");
	if (!part)
		puts("headless: Go and the gear take input and return focus on both edges");
	if (preview && !part)
		puts("headless: dock shortcut routes take input on both edges");
	if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF"))
		puts("headless: Start menu fits tall and short outputs");
	if (preview && getenv("TAM_DOCK_PROMPT_PROOF"))
		puts("headless: dock select and input return results and cancel on both edges");
	if (preview && getenv("TAM_DOCK_DRAG_PROOF"))
		puts("headless: Meta+left drag moves the dock both ways");
	if (preview && getenv("TAM_DOCK_PICKER_PROOF"))
		puts("headless: the region picker gets the pointer and keyboard from Go on both edges");
	if (getenv("TAM_DOCK_WIDGET_PROOF"))
		puts("headless: workspaces and indicator hover on both edges");
	if (getenv("TAM_DOCK_VERSION_PROOF"))
		puts("headless: dock version hover and notes on both edges");
	result = 0;
cleanup:
	if (child > 0) {
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
	}
	if (client.display)
		ih_client_display_disconnect(&client);
	if (result)
		fprintf(stderr, "headless: Go popup proof failed\n");
	return result;
}

int iht_test_desktop_selector(struct tp_server *s, struct tp_hw_keyboard *keyboard,
		struct tp_hw_pointer *pointer) {
	struct test_client tc = { .shm_fd = -1 };
	if (!ih_client_connect(&tc, s->socket))
		return 1;
	for (unsigned int i = 0; i < 1000 && !ih_globals_ready(&tc); i++) {
		if (!iht_pump(&tc, s))
			goto fail;
	}
	if (!ih_globals_ready(&tc) || create_shm_buffer(&tc) < 0)
		goto fail;

	struct tp_monitor *left = s->selmon;
	char sock[PATH_MAX], reply[4096], cmd[256];
	if (!tp_ipc_socket_path(sock, sizeof(sock), getenv("XDG_RUNTIME_DIR"), s->socket))
		goto fail;
	CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "desktop\t-\t9\t1\t"));
	CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(strncmp(reply, "ERR", 3) == 0);

	struct tp_hw_output *output = tp_headless_add_output(left->output->backend, 800, 640);
	if (!output || !output->data)
		goto fail;
	struct tp_monitor *center = output->data;
	CHECK(s->desktop_mode == TP_DESKTOP_TUPLE && tp_desktop_count(s) == 4);
	for (unsigned int i = 1; i <= 4; i++) {
		CHECK(tp_desktop_select(center, i, false));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 2 - 1));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 2));
	}
	CHECK(!tp_desktop_select(left, 5, false));
	CHECK(!tp_desktop_tag(left, 9, false));
	for (unsigned int tag = 1; tag <= 8; tag++) {
		iht_chord(keyboard, KEY_1 + tag - 1, false, false);
		CHECK(s->selmon == (tag % 2 ? left : center));
		CHECK(tp_tagview_current(&s->selmon->view) == tp_tag_mask(tag));
		CHECK(tp_monitor_at(s, s->cursor->x, s->cursor->y) == s->selmon);
	}
	iht_chord(keyboard, KEY_9, false, false);
	CHECK(s->selmon == center && tp_tagview_current(&center->view) == tp_tag_mask(8));

	struct tp_hw_output *third = tp_headless_add_output(left->output->backend, 960, 600);
	if (!third || !third->data)
		goto fail;
	struct tp_monitor *right = third->data;
	CHECK(tp_desktop_count(s) == 3);
	for (unsigned int i = 1; i <= 3; i++) {
		snprintf(cmd, sizeof(cmd), "desktop select %u %s\n", i, right->output->name);
		CHECK(iht_ipc_test_exchange(&tc, s, sock, cmd, reply, sizeof(reply)));
		CHECK(!strncmp(reply, "OK", 2));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 3 - 2));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 3 - 1));
		CHECK(tp_tagview_current(&right->view) == tp_tag_mask(i * 3));
	}
	for (unsigned int tag = 1; tag <= 9; tag++) {
		iht_chord(keyboard, KEY_1 + tag - 1, false, false);
		CHECK(s->selmon == tp_desktop_output(s, (tag - 1) % 3));
		CHECK(tp_tagview_current(&s->selmon->view) == tp_tag_mask(tag));
		CHECK(tp_monitor_at(s, s->cursor->x, s->cursor->y) == s->selmon);
	}
	iht_chord(keyboard, KEY_1, false, false);
	iht_chord(keyboard, KEY_5, false, false);
	CHECK(s->selmon == center);
	iht_chord(keyboard, KEY_9, false, true);
	CHECK(s->selmon == center && tp_desktop_selection(center) == (tp_tag_mask(2) | tp_tag_mask(3)));
	iht_chord(keyboard, KEY_7, false, true);
	CHECK(s->selmon == center && tp_desktop_selection(center) == tp_tag_mask(2));
	iht_chord(keyboard, KEY_4, false, false);
	CHECK(s->selmon == left);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&center->view) == tp_tag_mask(5));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(6));

	struct test_window nine;
	configure_window(&tc, &nine, "The ninth tag");
	struct wp_viewport *viewport = ih_client_get_viewport(&tc, nine.surface);
	ih_client_viewport_set_destination(viewport, 240, 180);
	for (unsigned int i = 0; i < 1000 && tp_list_empty(&s->clients); i++) {
		if (!iht_pump(&tc, s))
			goto fail;
	}
	struct tp_client *c = tp_focused(s);
	if (!c)
		goto fail;
	CHECK(c->tags == tp_tag_mask(4));
	tp_client_set_tags(c, tp_tag_mask(9));
	iht_chord(keyboard, KEY_9, false, false);
	CHECK(s->selmon == right && tp_focused(s) == c);
	tp_desktop_back(right);
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(6));
	iht_chord(keyboard, KEY_4, false, false);
	CHECK(s->selmon == left);
	CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t256\t\tThe ninth tag"));
	{
		char expected[128];
		snprintf(expected, sizeof(expected), "output\t%s\t2\t3\n", left->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t2\t0\n", center->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t2\t0\n", right->output->name);
		CHECK(strstr(reply, expected) != NULL);

		/* Split keyboard and pointer focus across two displays: keyboard stays on
		 * right (focused window c) while pointer moves onto center. */
		bool prev_ffm = s->settings.focus_follows_mouse;
		s->settings.focus_follows_mouse = false;
		iht_chord(keyboard, KEY_9, false, false);
		CHECK(tp_focused(s) == c && c->mon == right);
		CHECK(tp_cursor_warp(s->cursor, &pointer->base,
			center->area.x + 20, center->area.y + 20));
		iht_emit_motion(s, pointer, 0, 0, 99);
		CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
		snprintf(expected, sizeof(expected), "output\t%s\t4\t0\n", left->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t4\t2\n", center->output->name);
		CHECK(strstr(reply, expected) != NULL);
		snprintf(expected, sizeof(expected), "output\t%s\t4\t1\n", right->output->name);
		CHECK(strstr(reply, expected) != NULL);
		s->settings.focus_follows_mouse = prev_ffm;
		iht_chord(keyboard, KEY_4, false, false);
	}
	CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(s->desktop_mode == TP_DESKTOP_MIRROR && tp_desktop_count(s) == 9);
	CHECK(tp_desktop_select(right, 9, false));
	CHECK(tp_monitor_set_scale(s, right->output->name, 1.25f));
	for (unsigned int i = 0; i < 20; i++) {
		if (!iht_pump(&tc, s))
			goto fail;
	}
	struct tp_monitor *outputs[] = { left, center, right };
	for (unsigned int i = 0; i < 3; i++) {
		struct tp_monitor *m = outputs[i];
		CHECK(tp_client_visible_on(c, m));
		struct tp_rect box = tp_presentation_geometry(c, m);
		CHECK(box.w > 0 && box.h > 0);
		double x = box.x + 24, y = box.y + 24;
		uint8_t rgb[3] = {0};
		CHECK(tp_capture_sample_pixel(s, (int)x, (int)y, rgb, NULL, 0));
		CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		iht_emit_motion(s, pointer, 0, 0, 100);
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 101);
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 102);
		for (unsigned int j = 0; j < 5; j++) {
			if (!iht_pump(&tc, s))
				goto fail;
		}
		CHECK(tp_focused(s) == c && c->mon == m);
		CHECK(tc.keyboard_focus == nine.surface);
		CHECK(tc.pointer_focus == nine.surface);
	}
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_WEND);
	struct tp_server restored = {0};
	tp_desktop_init(&restored);
	CHECK(restored.desktop_mode == TP_DESKTOP_WEND);
	tp_client_set_tags(c, tp_tag_mask(3));
	CHECK(tp_desktop_select(left, 3, false));
	CHECK(tp_desktop_select(center, 3, false));
	CHECK(tp_desktop_select(right, 7, false));
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w > 0);
	CHECK(tp_presentation_geometry(c, center).w > 0);
	CHECK(!tp_client_visible_on(c, right));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(7));
	struct test_popup popup = { .client = &tc };
	ih_client_create_popup(&tc, &popup, nine.xdg_surface, NULL, 2, 24, 24, 2, 2);
	for (unsigned int i = 0; i < 20; i++) {
		if (!iht_pump(&tc, s))
			goto fail;
	}
	CHECK(popup.configured);
	if (popup.configured) {
		struct tp_monitor *copy = c->mon == left ? center : left;
		struct tp_rect canonical = c->geom;
		struct tp_rect projected = tp_presentation_geometry(c, copy);
		double sx = (double)projected.w / canonical.w;
		double sy = (double)projected.h / canonical.h;
		double x = projected.x + (c->content_geom.x - canonical.x + popup.x + 1) * sx;
		double y = projected.y + (c->content_geom.y - canonical.y + popup.y + 1) * sy;
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		iht_emit_motion(s, pointer, 0, 0, 103);
		CHECK(iht_client_roundtrip(&tc, s));
		CHECK(tc.pointer_focus == popup.surface);
	}
	native_popup_destroy(&popup);

	tp_client_set_fullscreen(c, true);
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w == left->area.w);
	CHECK(tp_presentation_geometry(c, center).w == center->area.w);
	ih_client_toplevel_set_title(nine.toplevel, "Renamed shared window");
	CHECK(iht_client_roundtrip(&tc, s));
	CHECK(iht_ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t4\t\tRenamed shared window"));
	ih_client_viewport_destroy(viewport);
	destroy_window(&nine);
	CHECK(iht_client_roundtrip(&tc, s));
	CHECK(tp_list_empty(&s->clients) && tp_list_empty(&s->presentations));
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_TUPLE);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_output_power_set(s, third, false));
	CHECK(tp_desktop_count(s) == 3);
	CHECK(tp_output_power_set(s, third, true));
	CHECK(tp_output_layout_add(s->output_layout, third, -960, 0));
	CHECK(tp_desktop_output(s, 0) == right);
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(5));

	tp_hw_output_destroy(third);
	CHECK(tp_desktop_count(s) == 4);
	tp_hw_output_destroy(output);
	CHECK(tp_desktop_count(s) == 9);
	CHECK(s->desktop_mode == TP_DESKTOP_TUPLE);
	CHECK(tp_desktop_select(left, 9, false));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(9));
	ih_client_display_disconnect(&tc);
	munmap(tc.shm_data, 16);
	close(tc.shm_fd);
	puts("headless: desktop selector, shared windows, and display count");
	CHECK_DONE("test_desktop_selector");
fail:
	ih_client_display_disconnect(&tc);
	if (tc.shm_data && tc.shm_data != MAP_FAILED)
		munmap(tc.shm_data, 16);
	if (tc.shm_fd >= 0)
		close(tc.shm_fd);
	return 1;
}
