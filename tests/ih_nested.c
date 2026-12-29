/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* The parent sends real Wayland seat events to a separate nested backend. */
static bool nested_click(struct tp_server *host, struct tp_hw_pointer *pointer,
		struct test_client *client, struct wl_surface *target,
		const struct tp_rect *window, bool bottom) {
	const double x = 200.0, y = bottom ? window->h - 17.0 : 17.0;
	const unsigned int buttons = client->pointer_buttons;
	/* Wayland enter carries a position, but the nested backend updates
	 * its cursor on motion. Enter the parent surface before the click. */
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + window->h / 2.0))
		return false;
	iht_emit_motion(host, pointer, 0, 0, 199);
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + y))
		return false;
	iht_emit_motion(host, pointer, 0, 0, 200);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 201);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	for (int i = 0; i < 100 && client->pointer_buttons == buttons; i++)
		if (!iht_pump(client, host))
			return false;
	bool hit = client->pointer_focus == target &&
		client->pointer_buttons == buttons + 2 &&
		fabs(client->pointer_x - x) < 2.0 &&
		fabs(client->pointer_y - 17.0) < 2.0;
	if (!hit)
		fprintf(stderr, "nested %s: host %.1f,%.1f, target %s, "
			"client %.1f,%.1f, %u button events\n",
			bottom ? "bottom" : "top", x, y,
			client->pointer_focus == target ? "hit" : "missed",
			client->pointer_x, client->pointer_y,
			client->pointer_buttons - buttons);
	return hit;
}

int iht_test_nested_pointer(struct tp_server *host, struct tp_hw_pointer *pointer,
		const char *pane, float scale) {
	struct test_client client = { .shm_fd = -1 };
	struct test_layer bars[2] = {0};
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char parent[PATH_MAX], child[PATH_MAX], nested_runtime[PATH_MAX];
	snprintf(parent, sizeof(parent), "%s/%s", runtime, host->socket);
	snprintf(nested_runtime, sizeof(nested_runtime), "%s/nested", runtime);
	snprintf(child, sizeof(child), "%s/nested/wayland-1", runtime);
	if (mkdir(nested_runtime, 0700) != 0 ||
			!tp_monitor_set_scale(host, NULL, scale))
		goto fail;

	pid_t pid = fork();
	if (pid < 0)
		goto fail;
	if (pid == 0) {
		setenv("XDG_RUNTIME_DIR", nested_runtime, 1);
		setenv("WAYLAND_DISPLAY", parent, 1);
		unsetenv("WAYLAND_SOCKET");
		setenv("WLR_BACKENDS", "wayland", 1);
		setenv("WLR_WL_OUTPUTS", "1", 1);
		/* P6 0.7.28: unset proves the default nested path at 1.0/1.25. */
		unsetenv("TAM_PANE_NESTED");
		execl(pane, pane, "-c", "/dev/null", (char *)NULL);
		_exit(127);
	}
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 1000 && !client.display; i++) {
		tp_server_dispatch(host, 0);
		if (!ih_client_connect(&client, child))
			nanosleep(&delay, NULL);
	}
	if (!client.display)
		goto cleanup;
	for (int i = 0; i < 1000 && !ih_globals_ready(&client); i++)
		if (!iht_pump(&client, host))
			goto cleanup;
	if (!ih_globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	for (int i = 0; i < 2; i++) {
		create_layer(&client, &bars[i], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
			IH_LAYER_ANCHOR_LEFT |
			IH_LAYER_ANCHOR_RIGHT |
			(i ? IH_LAYER_ANCHOR_BOTTOM :
				IH_LAYER_ANCHOR_TOP),
			0, 34, 34, IH_LAYER_KB_NONE);
		bars[i].viewport = ih_client_get_viewport(&client, bars[i].surface);
	}

	struct tp_client *window = NULL;
	uint32_t old_width = 0;
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < 1000; i++) {
			if (!iht_pump(&client, host))
				goto cleanup;
			window = tp_focused(host);
			if (window && window->content_shown && bars[0].configured && bars[1].configured &&
					bars[0].width > 0 && bars[0].width != old_width &&
					bars[0].width == bars[1].width &&
					abs((int)bars[0].width - window->content_geom.w) <= 1)
				break;
			window = NULL;
		}
		/* The bars have their configure; wait until the nested compositor
		 * has also mapped them, before the click is sent. */
		if (!window || !iht_client_roundtrip(&client, host))
			goto cleanup;
		fprintf(stderr, "nested pointer: scale %.2f, %s, %dx%d logical\n",
			scale, pass ? "resized" : "initial",
			window->content_geom.w, window->content_geom.h);
		CHECK(nested_click(host, pointer, &client, bars[0].surface,
			&window->content_geom, false));
		CHECK(nested_click(host, pointer, &client, bars[1].surface,
			&window->content_geom, true));
		if (pass == 0) {
			old_width = bars[0].width;
			tp_client_set_floating(window, true);
			tp_client_resize_exact(window, 603, 427);
		}
	}
	goto done;

cleanup:
	CHECK(false);
done:
	if (client.display) {
		destroy_layer(&bars[0]);
		destroy_layer(&bars[1]);
		ih_client_display_disconnect(&client);
	}
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0)
		close(client.shm_fd);
	kill(pid, SIGTERM);
	for (int i = 0; i < 100; i++) {
		if (waitpid(pid, NULL, WNOHANG) == pid)
			goto reaped;
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	kill(pid, SIGKILL);
	while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
reaped:
	CHECK_DONE("test_nested_pointer");

fail:
	CHECK(false);
	CHECK_DONE("test_nested_pointer");
}

/* NB72: a compositor in a window asks its host for the keys. Everything the
 * host would have taken is checked on both sides: the host's bindings record
 * in hook_events, the nested one's leave a file behind. */
static bool nk_wait_file(struct tp_server *host, const char *dir,
		const char *name) {
	char path[PATH_MAX];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 2000; i++) {
		if (access(path, F_OK) == 0)
			return unlink(path) == 0;
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	fprintf(stderr, "nested keys: no %s\n", name);
	return false;
}

static void nk_point(struct tp_server *host, struct tp_hw_pointer *pointer,
		const struct tp_rect *box) {
	CHECK(tp_cursor_warp(host->cursor, &pointer->base,
		box->x + box->w / 2.0, box->y + box->h / 2.0));
	iht_emit_motion(host, pointer, 0, 0, 200);
	iht_emit_motion(host, pointer, 1, 1, 201);
}

static void nk_wheel(struct tp_server *host, struct tp_hw_pointer *pointer) {
	struct tp_hw_pointer_axis_event axis = {
		.pointer = pointer,
		.time_msec = 210,
		.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL,
		.delta = -15.0,
		.delta_discrete = -120,
	};
	tp_signal_emit_mutable(&host->cursor->events.axis, &axis);
}

int iht_test_nested_keys(struct tp_server *host, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, const char *pane) {
	struct test_client client = { .shm_fd = -1 };
	struct test_window other = {0};
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char parent[PATH_MAX], nested_runtime[PATH_MAX], config[PATH_MAX + 16];
	snprintf(parent, sizeof(parent), "%s/%s", runtime, host->socket);
	snprintf(nested_runtime, sizeof(nested_runtime), "%s/nested", runtime);
	assert(mkdir(nested_runtime, 0700) == 0);

	snprintf(config, sizeof(config), "%s/inner.lua", nested_runtime);
	FILE *file = fopen(config, "wb");
	assert(file);
	fprintf(file,
		"local d = '%s/'\n"
		"local function touch(n) return function() tp.spawn('touch ' .. d .. n) end end\n"
		"tp.bind('Meta+2', touch('two'))\n"
		"tp.bind('Meta+q', touch('quit'))\n"
		"tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move('touch ' .. d .. 'drag'))\n"
		"tp.mouse_bind('Meta+mouse_up', touch('wheel'))\n", nested_runtime);
	fclose(file);

	char host_config[PATH_MAX];
	snprintf(host_config, sizeof(host_config), "%s/host.lua", runtime);
	file = fopen(host_config, "wb");
	assert(file);
	fputs("tp.bind('Meta+2', function() tp.spawn('two') end)\n"
		"tp.bind('Meta+q', function() tp.spawn('quit') end)\n"
		"tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.mouse_bind('Meta+mouse_up', function() tp.spawn('wheel') end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(host->lua, host_config, true, &host->settings,
		&host->settings));
	tp_lua_set_spawn_fn(host->lua, iht_record_hook_spawn);
	host->settings.focus_follows_mouse = false;
	iht_hook_event_count = 0;

	/* Another window, mapped first so that the nested one tiles beside it
	 * and never has to draw again at a new size. */
	CHECK(ih_client_connect(&client, host->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&client); i++)
		if (!iht_pump(&client, host))
			CHECK_DONE("test_nested_keys");
	CHECK(create_shm_buffer(&client) == 0);
	configure_window(&client, &other, "Other");
	for (int i = 0; i < 8; i++)
		CHECK(iht_client_roundtrip(&client, host));
	struct tp_client *window = tp_focused(host);
	assert(window);

	pid_t pid = fork();
	assert(pid >= 0);
	if (pid == 0) {
		setenv("XDG_RUNTIME_DIR", nested_runtime, 1);
		setenv("WAYLAND_DISPLAY", parent, 1);
		unsetenv("WAYLAND_SOCKET");
		setenv("WLR_BACKENDS", "wayland", 1);
		setenv("WLR_WL_OUTPUTS", "1", 1);
		unsetenv("TAM_PANE_NESTED");
		execl(pane, pane, "-c", config, (char *)NULL);
		_exit(127);
	}
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 2000 && !tp_native_shortcuts_inhibited(host); i++) {
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	CHECK(tp_native_shortcuts_inhibited(host));
	struct tp_client *nested = tp_focused(host);
	if (!nested)
		goto done;

	CHECK(nested != window);
	/* Fill the other window's half, so that the pointer can be over it. */
	for (int i = 0; i < 8; i++)
		CHECK(iht_client_roundtrip(&client, host));
	struct wl_buffer *fill = create_sized_buffer(&client,
		window->content_geom.w, window->content_geom.h);
	assert(fill);
	ih_client_surface_attach(other.surface, fill, 0, 0);
	ih_client_surface_damage(other.surface, 0, 0, window->content_geom.w,
		window->content_geom.h);
	ih_client_surface_commit(other.surface);
	for (int i = 0; i < 8; i++)
		CHECK(iht_client_roundtrip(&client, host));

	/* Focused: the nested compositor gets the keys, the drag and the wheel. */
	for (int i = 0; i < 1000 && !nested->content_shown; i++)
		tp_server_dispatch(host, 0);
	nk_point(host, pointer, &nested->content_geom);
	iht_chord(kb, KEY_2, false, false);
	CHECK(nk_wait_file(host, nested_runtime, "two"));
	iht_chord(kb, KEY_Q, false, false);
	CHECK(nk_wait_file(host, nested_runtime, "quit"));
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 220);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 221);
	CHECK(host->grab.mode == TP_GRAB_NONE);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 222);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	CHECK(nk_wait_file(host, nested_runtime, "drag"));
	nk_wheel(host, pointer);
	tp_signal_emit_mutable(&host->cursor->events.frame, pointer);
	CHECK(nk_wait_file(host, nested_runtime, "wheel"));
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 223);
	CHECK(iht_hook_event_count == 0);

	tp_focus(host, nested);
	CHECK(iht_client_roundtrip(&client, host));
	CHECK(tp_native_shortcuts_inhibited(host));
	/* With the pointer on the other window and the keyboard still on the
	 * nested one, the host's mouse bindings apply. */
	nk_point(host, pointer, &window->content_geom);
	CHECK(tp_native_shortcuts_inhibited(host));
	CHECK(tp_client_at(host, host->cursor->x, host->cursor->y, NULL, NULL,
		NULL) == window);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 230);
	nk_wheel(host, pointer);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 231);
	CHECK(iht_hook_event_count == 1 && iht_has_hook_event("wheel"));

	/* The other window focused: the host has its keys and drag again. */
	tp_focus(host, window);
	CHECK(iht_client_roundtrip(&client, host));
	iht_hook_event_count = 0;
	iht_chord(kb, KEY_2, false, false);
	iht_chord(kb, KEY_Q, false, false);
	CHECK(iht_hook_event_count == 2 && iht_has_hook_event("two") &&
		iht_has_hook_event("quit"));
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 240);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 241);
	CHECK(host->grab.mode == TP_GRAB_MOVE);
	iht_emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 242);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 243);

	/* The way out: moving the pointer to another display takes the keyboard
	 * with it, as on the desktop (focus follows the mouse). */
	tp_focus(host, nested);
	CHECK(iht_client_roundtrip(&client, host));
	struct tp_monitor *one = host->selmon;
	struct tp_hw_output *extra =
		tp_headless_add_output(one->output->backend, 1280, 960);
	struct tp_monitor *two = extra ? extra->data : NULL;
	assert(two);
	for (int i = 0; i < 8; i++)
		CHECK(iht_client_roundtrip(&client, host));
	host->settings.focus_follows_mouse = true;
	nk_point(host, pointer, &nested->content_geom);
	CHECK(tp_native_shortcuts_inhibited(host));
	nk_point(host, pointer, &two->area);
	CHECK(iht_client_roundtrip(&client, host));
	CHECK(!tp_native_shortcuts_inhibited(host));
	iht_hook_event_count = 0;
	iht_chord(kb, KEY_2, false, false);
	CHECK(iht_hook_event_count == 1 && iht_has_hook_event("two"));

done:
	if (client.display) {
		destroy_window(&other);
		ih_client_display_disconnect(&client);
	}
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0)
		close(client.shm_fd);
	kill(pid, SIGTERM);
	for (int i = 0; i < 200 && waitpid(pid, NULL, WNOHANG) != pid; i++) {
		tp_server_dispatch(host, 0);
		nanosleep(&delay, NULL);
	}
	if (waitpid(pid, NULL, WNOHANG) == 0) {
		kill(pid, SIGKILL);
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
	}
	unlink(host_config);
	CHECK_DONE("test_nested_keys");
}
