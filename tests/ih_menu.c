/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

const char *iht_dock_binary;

/* Send the dock one control command, pump until it answers, and compare. */
int iht_dock_ask_with(struct tp_server *s, struct test_client *client,
	const char *method, const char *arg, const char *want)
{
	int fds[2];
	if (pipe2(fds, O_CLOEXEC) < 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fds[1], STDOUT_FILENO);
		execl(iht_dock_binary, iht_dock_binary, "shell", method, arg, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	char reply[64] = "";
	bool ok = iht_wait_prompt_command(pid, 0, s, client);
	ssize_t size = ok ? read(fds[0], reply, sizeof(reply) - 1) : -1;
	close(fds[0]);
	if (size <= 0)
		return -1;
	reply[strcspn(reply, "\n")] = '\0';
	return strcmp(reply, want) == 0;
}

int iht_dock_ask(struct tp_server *s, struct test_client *client,
	const char *method, const char *want)
{
	return iht_dock_ask_with(s, client, method, NULL, want);
}

/* Return once the dock has handled everything sent to it so far and has no
 * job or hover timer pending. The first answer can share a loop pass with
 * the input, so ask twice; by the second, what it drew has been flushed. */
bool iht_dock_settle(struct tp_server *s, struct test_client *client)
{
	int idle = 0;
	for (int i = 0; i < 200 && idle < 2; i++) {
		int answer = iht_dock_ask(s, client, "idle", "ok");
		if (answer < 0)
			return false;
		idle = answer ? idle + 1 : 0;
	}
	return idle == 2 && iht_pump(client, s);
}

/* Return once every bar follows the layout and settings files as written. */
bool iht_dock_reload(struct tp_server *s, struct test_client *client)
{
	if (iht_dock_ask(s, client, "reload", "ok") != 1 || !iht_dock_settle(s, client))
		return false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		int y = m->area.y + (m->usable.y > m->area.y ? 15 : m->area.h - 15);
		for (int i = 0; i < 900 && !iht_dock_bar_pixels(s, m, y); i++)
			if (!iht_pump(client, s))
				return false;
		if (!iht_dock_bar_pixels(s, m, y))
			return false;
	}
	return iht_dock_settle(s, client);
}


void iht_dock_go_click(struct tp_server *s, struct tp_hw_pointer *pointer, int x, int y)
{
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
}

bool iht_dock_start_height_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool short_output)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + m->area.w / 2,
		m->area.y + m->area.h / 2);
	iht_emit_motion(s, pointer, 0, 0, 207);
	const char *argv[] = {dock, "menu", "summon", "start", NULL};
	tp_spawn_argv(argv);
	struct tp_wire_surface *layer = NULL;
	struct tp_rect card = {0};
	for (int i = 0; i < 500; i++) {
		if (!iht_pump(client, s))
			return false;
		layer = iht_dock_menu_layer(s);
		if (layer && tp_wire_surface_current(layer)->height == m->area.h) {
			card = iht_dock_card_vertical_bounds(layer);
			if (card.h > 0)
				break;
		}
	}
	if (!layer || !iht_dock_layer_on_monitor(layer, m) || card.y < 34 ||
	    card.y + card.h > m->area.h - 34 ||
	    (short_output ? card.h < m->area.h - 70 : card.h <= 500)) {
		fprintf(stderr, "Start: unexpected card y=%d height=%d on %s (%d high)\n",
			card.y, card.h, m->output->name, m->area.h);
		return false;
	}
	if (!short_output) {
		/* A search that leaves only Bar Position must keep the card
		 * expanded. Clear it to verify the unfiltered last row. */
		const uint32_t keys[] = {KEY_B, KEY_BACKSPACE};
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			uint32_t seq = iht_dock_wire_seq(layer);
			iht_dock_key(keyboard, keys[i]);
			if (!iht_dock_layer_redrawn(s, client, layer, seq) ||
			    iht_dock_card_vertical_bounds(layer).h != card.h)
				return false;
		}
	} else {
		/* Reverse traversal goes from search to Go Back, then wraps
		 * to Bar Position and reveals it in the scroller. */
		iht_dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		iht_dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		if (!iht_dock_settle(s, client))
			return false;
	}
	/* System, near the end of the rail, must be in reach on both heights,
	 * and Lock in it. Go is 680 wide, centred, and inset 34 on a narrower
	 * output. */
	int left = (m->area.w - 680) / 2;
	if (left < 34)
		left = 34;
	uint32_t seq = iht_dock_wire_seq(layer);
	iht_dock_go_click(s, pointer, m->area.x + left + GO_RAIL_X,
		m->area.y + card.y + GO_ROW_Y(GO_SYSTEM));
	if (!iht_dock_layer_redrawn(s, client, layer, seq) || !iht_dock_settle(s, client))
		return false;
	iht_dock_go_click(s, pointer, m->area.x + left + GO_LIST_X,
		m->area.y + card.y + GO_ROW_Y(GO_LOCK));
	/* Activating the fixture action closes the menu. */
	return iht_dock_wait_dismissal(s, client) && !iht_dock_menu_layer(s);
}

bool iht_dock_shortcut_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	for (int trial = 0; trial < 4; trial++) {
		s->selmon = m;
		int outside_x = m->area.x + 1, outside_y = m->area.y + m->area.h / 2;
		switch (trial) {
		case 0:
			iht_dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
			break;
		case 1:
			iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
			iht_dock_press(s, pointer, outside_x, outside_y, BTN_RIGHT);
			iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
			break;
		case 2:
			iht_dock_chord(keyboard, KEY_LEFTCTRL, KEY_F12);
			break;
		case 3: {
			const char *argv[] = {dock, "menu", "toggle", "quicklaunch", NULL};
			tp_spawn_argv(argv);
			break;
		}
		}
		struct tp_wire_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = iht_dock_menu_layer(s);
			if (layer)
				break;
			if (!iht_pump(client, s))
				return false;
		}
		if (!layer || !iht_dock_layer_on_monitor(layer, m) || tp_native_grab_window(s) ||
		    tp_native_keyboard_surface(s) != layer ||
		    m->area.h - m->usable.h != 34) {
			fprintf(stderr, "dock shortcut route %d failed to map on %s\n",
				trial, m->output->name);
			return false;
		}
		if (!iht_dock_overlay_pixels(layer)) {
			fprintf(stderr, "dock shortcut backdrop or card has incorrect alpha\n");
			return false;
		}
		/* The fixtures give each route a matching row. A search edit and
		 * a focus move must each commit a new buffer. */
		const uint32_t queries[] = {KEY_Q, KEY_B, KEY_P, KEY_K}; /* k: Quick Launch and its entries */
		const uint32_t keys[] = {queries[trial], KEY_TAB, KEY_ENTER};
		size_t key_count = trial == 3 ? 3 : 2;
		for (size_t k = 0; k < key_count; k++) {
			uint32_t seq = iht_dock_wire_seq(layer);
			iht_dock_key(keyboard, keys[k]);
			if (!iht_dock_layer_redrawn(s, client, layer, seq)) {
				fprintf(stderr, "dock shortcut route %d did not take key %u\n", trial, keys[k]);
				return false;
			}
		}
		if (trial == 1) {
			/* Activate Go back by pointer inside the card, then dismiss outside. */
			int card_top = bottom && m->area.h > 568 ? m->area.h - 534 : 34;
			uint32_t seq = iht_dock_wire_seq(layer);
			iht_dock_press(s, pointer, m->area.x + m->area.w / 2,
				m->area.y + card_top + 20, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			if (!iht_dock_layer_redrawn(s, client, layer, seq))
				return false;
		}
		if (trial == 0) {
			iht_dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
		} else if (trial == 1) {
			iht_dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
		} else if (trial == 3 && m != previous_monitor) {
			if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
				return false;
		} else {
			if (trial == 2 || trial == 3) /* first Esc: search or submenu */
				iht_dock_key(keyboard, KEY_ESC);
			iht_dock_key(keyboard, KEY_ESC);
		}
		for (int i = 0; i < 900 && iht_dock_menu_layer(s); i++)
			if (!iht_pump(client, s)) return false;
		if (iht_dock_menu_layer(s))
			return false;
		if (m == previous_monitor && !iht_dock_wait_dismissal(s, client))
			return false;
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return iht_dock_wait_dismissal(s, client);
}

static pid_t run_prompt_command(const char *dock, const char *verb, const char *payload)
{
	pid_t pid = fork();
	if (pid == 0) {
		execl(dock, dock, "menu", verb, payload, (char *)NULL);
		_exit(127);
	}
	return pid;
}

bool iht_wait_prompt_command(pid_t pid, int expected, struct tp_server *s,
	struct test_client *client)
{
	if (pid < 0)
		return false;
	for (int i = 0; i < 750; i++) {
		int status;
		pid_t exited = waitpid(pid, &status, WNOHANG);
		if (exited != 0)
			return exited == pid && WIFEXITED(status) && WEXITSTATUS(status) == expected;
		if (!iht_pump(client, s))
			break;
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return false;
}

static bool prompt_result(const char *path, const char *expected)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;
	char result[128];
	size_t size = fread(result, 1, sizeof(result), file);
	bool ok = !ferror(file) && size == strlen(expected) && !memcmp(result, expected, size);
	fclose(file);
	return ok;
}

bool iht_dock_prompt_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int trial = 0; trial < 8; trial++) {
		s->selmon = m;
		char result[PATH_MAX], done[PATH_MAX], payload[PATH_MAX * 2 + 512];
		snprintf(result, sizeof(result), "%s/result-%d-%d", runtime, bottom, trial);
		snprintf(done, sizeof(done), "%s/done-%d-%d", runtime, bottom, trial);
		FILE *file = fopen(result, "w");
		if (!file || fclose(file) != 0)
			return false;
		bool select = trial == 0 || trial == 1;
		snprintf(payload, sizeof(payload),
			"{\"mode\":\"%s\",\"prompt\":\"Proof\",\"options\":["
			"\"Plain\",\"*\\tSame\\tNorth\",\"+\\tSame\\tSouth\"],"
			"\"width\":310,\"maxHeight\":132,\"selectionFile\":\"%s\",\"doneFile\":\"%s\"}",
			select ? "select" : "input", result, done);
		if (!iht_wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client)) {
			fprintf(stderr, "dock prompt %d could not open\n", trial);
			return false;
		}
		struct tp_wire_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = iht_dock_menu_layer(s);
			/* It maps at work-area height, then settles at full height. */
			if (layer && tp_wire_surface_current(layer)->height == m->area.h)
				break;
			if (!iht_pump(client, s))
				return false;
		}
		if (!layer || !iht_dock_layer_on_monitor(layer, m) ||
		    tp_native_keyboard_surface(s) != layer ||
		    m->area.h - m->usable.h != 34 || access(done, F_OK) == 0) {
			fprintf(stderr, "dock prompt %d: layer=%d output=%d focus=%d reservation=%d done=%d\n",
				trial, layer != NULL, layer && iht_dock_layer_on_monitor(layer, m),
				layer && tp_native_keyboard_surface(s) == layer,
				m->area.h - m->usable.h, access(done, F_OK) == 0);
			return false;
		}
		const char *expected = "";
		switch (trial) {
		case 0:
			iht_dock_key(keyboard, KEY_Z);
			iht_dock_key(keyboard, KEY_ENTER);
			if (!iht_dock_settle(s, client))
				return false;
			if (!iht_dock_menu_layer(s) || access(done, F_OK) == 0) {
				fprintf(stderr, "dock prompt: Enter closed the no-match result\n");
				return false;
			}
			iht_dock_key(keyboard, KEY_BACKSPACE);
			iht_dock_key(keyboard, KEY_O);
			iht_dock_key(keyboard, KEY_DOWN);
			iht_dock_key(keyboard, KEY_ENTER);
			expected = "Same\tSouth\n";
			break;
		case 1: {
			int y = bottom ? m->area.h - 34 - 186 : 34;
			iht_dock_press(s, pointer, m->area.x + m->area.w / 2, m->area.y + y + 55, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			expected = "Plain\n";
			break;
		}
		case 2:
			iht_dock_key(keyboard, KEY_SPACE);
			iht_dock_key(keyboard, KEY_X);
			iht_dock_key(keyboard, KEY_SPACE);
			iht_dock_key(keyboard, KEY_ENTER);
			expected = " x \n";
			break;
		case 3:
			iht_dock_key(keyboard, KEY_ENTER);
			expected = "\n";
			break;
		case 4:
			if (!iht_wait_prompt_command(run_prompt_command(dock, "open", "{\"mode\":\"input\"}"),
			    1, s, client) || iht_dock_menu_layer(s) != layer || access(done, F_OK) == 0)
				return false;
			iht_dock_key(keyboard, KEY_X);
			iht_dock_key(keyboard, KEY_ESC);
			break;
		case 5:
			iht_dock_press(s, pointer, m->area.x + 1, m->area.y + m->area.h / 2, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			break;
		case 6: {
			char next_done[PATH_MAX];
			snprintf(next_done, sizeof(next_done), "%s/replacement-done-%d", runtime, bottom);
			snprintf(payload, sizeof(payload), "{\"mode\":\"input\","
				"\"selectionFile\":\"%s/replacement-%d\",\"doneFile\":\"%s\"}",
				runtime, bottom, next_done);
			if (!iht_wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client) ||
			    access(done, F_OK) != 0 || access(next_done, F_OK) == 0 ||
			    !iht_wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client) ||
			    access(next_done, F_OK) != 0)
				return false;
			break;
		}
		case 7:
			if (bottom) {
				if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
					return false;
			} else if (!iht_wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client)) {
				return false;
			}
			break;
		}
		for (int i = 0; i < 900 && (iht_dock_menu_layer(s) || access(done, F_OK) != 0); i++)
			if (!iht_pump(client, s))
				return false;
		if (iht_dock_menu_layer(s) || !prompt_result(done, "") || !prompt_result(result, expected)) {
			fprintf(stderr, "dock prompt result failed on %s edge, trial %d\n",
				bottom ? "bottom" : "top", trial);
			return false;
		}
		if (!(bottom && trial == 7) && m == previous_monitor && !iht_dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock prompt %d: focus did not return\n", trial);
			return false;
		}
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return iht_dock_wait_dismissal(s, client);
}

static bool dock_named(struct tp_wire_surface *w, const char *name)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	const char *is = layer ? tp_wire_layer_current(layer)->name : NULL;
	return is && strcmp(is, name) == 0;
}

/* Start the region picker from the open menu, as a screenshot does. By the
 * time it is up, the menu must be gone and the pointer and the keyboard free:
 * a drag picks a region, and Escape cancels. */
bool iht_dock_picker_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom)
{
	char picked[PATH_MAX];
	int bar_y = m->area.y + (bottom ? m->area.h - 10 : 10);
	int popup_y = m->area.y + (bottom ? m->area.h - 39 : 39);
	snprintf(picked, sizeof(picked), "%s/picked", getenv("XDG_RUNTIME_DIR"));
	for (int cancel = 0; cancel < 2; cancel++) {
		unlink(picked);
		iht_dock_press(s, pointer, m->area.x + 1, bar_y, BTN_LEFT);
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		struct tp_wire_surface *popup = NULL;
		for (int i = 0; i < 500 && !iht_dock_popup_focused(s, popup); i++) {
			if (!iht_pump(client, s))
				return false;
			popup = iht_dock_popup_at(s, m->area.x + 1, popup_y);
		}
		if (!iht_dock_popup_focused(s, popup)) {
			fputs("picker: Go did not open\n", stderr);
			return false;
		}
		const char *argv[] = {dock, "menu", "summon", "pick", NULL};
		tp_spawn_argv(argv);
		struct tp_wire_surface *picker = NULL;
		for (int i = 0; i < 750 && !picker; i++) {
			if (!iht_pump(client, s))
				return false;
			picker = iht_dock_find_layer_surface(s, "tam-pick");
		}
		if (!picker || tp_native_grab_window(s) ||
		    iht_dock_popup_at(s, m->area.x + 1, popup_y)) {
			fprintf(stderr, "picker: up %d, menu's grab %d, menu there %d\n",
				picker != NULL, tp_native_grab_window(s) != NULL,
				iht_dock_popup_at(s, m->area.x + 1, popup_y) != NULL);
			return false;
		}
		/* It has a surface on each display. */
		for (int i = 0; i < 200 && !dock_named(tp_native_keyboard_surface(s), "tam-pick"); i++)
			if (!iht_pump(client, s))
				return false;
		if (!dock_named(tp_native_keyboard_surface(s), "tam-pick")) {
			fputs("picker: it does not have the keyboard\n", stderr);
			return false;
		}
		if (cancel) {
			iht_dock_key(keyboard, KEY_ESC);
		} else {
			int x = m->area.x + 200, y = m->area.y + 200;
			iht_dock_press(s, pointer, x, y, BTN_LEFT);
			for (int i = 0; i < 20; i++)
				if (!iht_pump(client, s))
					return false;
			tp_cursor_warp(s->cursor, &pointer->base, x + 120, y + 80);
			iht_emit_motion(s, pointer, 0, 0, 203);
			for (int i = 0; i < 20; i++)
				if (!iht_pump(client, s))
					return false;
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
		}
		char text[128] = "";
		for (int i = 0; i < 750 && !*text; i++) {
			FILE *file = fopen(picked, "r");
			if (file) {
				text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
				fclose(file);
			}
			if (!iht_pump(client, s))
				return false;
		}
		char corner[32];
		snprintf(corner, sizeof(corner), "%d,%d ", m->area.x + 200, m->area.y + 200);
		if (cancel ? strcmp(text, "status=0\n") == 0 || !*text :
		    strncmp(text, corner, strlen(corner)) != 0) {
			fprintf(stderr, "picker: %s gave \"%s\"\n", cancel ? "Escape" : "a drag", text);
			return false;
		}
	}
	return true;
}

bool iht_dock_legacy_select_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_keyboard *keyboard, const char *helper)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int cancel = 0; cancel <= 1; cancel++) {
		char output[PATH_MAX];
		snprintf(output, sizeof(output), "%s/legacy-%d", runtime, cancel);
		pid_t pid = fork();
		if (pid < 0)
			return false;
		if (pid == 0) {
			int fd = open(output, O_CREAT | O_TRUNC | O_WRONLY, 0600);
			if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0 || setenv("TMPDIR", runtime, 1) != 0)
				_exit(127);
			close(fd);
			execl(helper, helper, "Choose", "Plain", "*\tSame\tStable",
				"--", "--width", "310", "--maxheight", "88", (char *)NULL);
			_exit(127);
		}
		for (int i = 0; i < 500 && !iht_dock_menu_layer(s); i++)
			if (!iht_pump(client, s))
				break;
		if (iht_dock_menu_layer(s)) {
			iht_dock_key(keyboard, KEY_DOWN);
			iht_dock_key(keyboard, cancel ? KEY_ESC : KEY_ENTER);
		}
		if (!iht_wait_prompt_command(pid, cancel, s, client) ||
		    !prompt_result(output, cancel ? "" : "Same\tStable\n") ||
		    !iht_dock_wait_dismissal(s, client))
			return false;
	}
	puts("headless: legacy tam-menu-select stdout and cancellation passed");
	return true;
}

bool iht_dock_write_file(const char *path, const char *text)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fputs(text, file);
	return fclose(file) == 0;
}

uint64_t iht_dock_bar_pixels(struct tp_server *s, struct tp_monitor *m, int y)
{
	struct tp_wire_surface *surface = iht_dock_wire_at(s, m->area.x + 20, y);
	if (!surface || !iht_dock_layer_ancestor(surface))
		return 0;
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!iht_dock_surface_pixels(surface, &pixels, &w, &h, &format))
		return 0;
	uint64_t hash = 1;
	for (int i = 0; i < w * h; i++)
		hash = (hash ^ pixels[i]) * UINT64_C(1099511628211);
	free(pixels);
	return hash;
}

bool iht_dock_wait_pixels(struct tp_server *s, struct test_client *client,
	struct tp_monitor *m, int y, uint64_t previous, bool same)
{
	for (int i = 0; i < 900; i++) {
		if (!iht_pump(client, s))
			return false;
		uint64_t pixels = iht_dock_bar_pixels(s, m, y);
		if (pixels && ((pixels == previous) == same))
			return true;
	}
	return false;
}
