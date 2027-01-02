/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

int iht_test_native_scene(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client native = {.shm_fd = -1}, capture = {0};
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	assert(ih_client_connect_native_fd(&native, pair[1]));
	assert(iht_client_roundtrip(&native, server));
	assert(native.shm && native.compositor && native.wm_base && native.layer_shell);
	CHECK(!native.has_screencopy);
	assert(native.subcompositor_name);

	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_peer(server, pair[0], TP_WIRE_ROLE_CAPTURE));
	assert(ih_client_connect_native_fd(&capture, pair[1]));
	assert(iht_client_roundtrip(&capture, server));
	assert(capture.screencopy_mgr && capture.output && capture.shm);
	uint32_t background = iht_native_capture_pixel(server, &capture, 4, 4);

	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct wl_buffer *green = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	struct wl_buffer *blue = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	struct test_window window;
	configure_window(&native, &window, "Native scene");
	window.buffer = red;
	struct native_membership membership = {0};
	ih_client_membership_listen(&window, &membership);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(window.configured);
	assert(iht_client_roundtrip(&native, server));
	/* The prod server tiles on map (full usable area, outer gap), while
	 * the fixture server left the window at its buffer size. Float the
	 * window so the sized red buffer matches and content shows. */
	iht_float_window_at_origin(server, &native, "Native scene", 64, 64);
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	assert(iht_client_roundtrip(&native, server));
	CHECK(membership.entered == 1);
	struct tp_monitor *primary = server->selmon;
	assert(tp_output_layout_add(server->output_layout, primary->output, 0, 0));
	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra);
	assert(tp_output_layout_add(server->output_layout, extra, 40, 0));
	assert(tp_monitor_set_scale(server, extra->name, 1.25f));
	assert(iht_client_roundtrip(&native, server));
	assert(iht_client_roundtrip(&native, server));
	for (unsigned i = 0; i < 10 && membership.entered < 2; i++)
		assert(iht_client_roundtrip(&native, server));
	CHECK(native.output_count == 2);
	CHECK(membership.entered == 2);
	CHECK(membership.scale == 2);
	assert(tp_output_layout_add(server->output_layout, extra, 64, 0));
	for (unsigned i = 0; i < 10 && (!membership.left || membership.scale != 1); i++)
		assert(iht_client_roundtrip(&native, server));
	CHECK(membership.left == 1 && membership.scale == 1);
	assert(tp_output_layout_add(server->output_layout, extra, 48, 0));
	for (unsigned i = 0; i < 10 && membership.entered < 3; i++)
		assert(iht_client_roundtrip(&native, server));
	CHECK(membership.entered == 3 && membership.scale == 2);
	tp_hw_output_destroy(extra);
	for (unsigned i = 0; i < 10 && (membership.left < 2 || membership.scale != 1); i++)
		assert(iht_client_roundtrip(&native, server));
	CHECK(membership.left == 2 && membership.scale == 1);
	iht_test_native_seat(server, &native, &capture, window.surface, blue, keyboard, pointer);

	struct wl_surface *child = ih_client_create_surface(&native);
	struct native_membership child_membership = {0};
	ih_client_membership_listen_surface(child, &child_membership);
	void *sub = ih_client_create_subsurface(&native, child, window.surface);
	ih_client_subsurface_set_position(sub, 2, 2);
	native_set_buffer(child, blue);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	CHECK(child_membership.entered == 0);
	ih_client_surface_commit(window.surface);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	assert(iht_client_roundtrip(&native, server));
	CHECK(child_membership.entered == 1);
	ih_client_subsurface_place_below(sub, window.surface);
	ih_client_surface_commit(window.surface);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	ih_client_subsurface_place_above(sub, window.surface);
	ih_client_surface_commit(window.surface);
	ih_client_subsurface_set_desync(sub);
	native_set_buffer(child, green);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	ih_client_subsurface_destroy(sub);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	/* A parked SHM leaf outlives the renderer that uploaded it. */
	tp_signal_emit_mutable(&server->renderer->events.lost, NULL);
	assert(iht_client_roundtrip(&native, server));
	CHECK(server->renderer_recoveries == 1);
	ih_client_surface_destroy(child);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	child = ih_client_create_surface(&native);
	sub = ih_client_create_subsurface(&native, child, window.surface);
	native_set_buffer(child, blue);
	ih_client_surface_commit(window.surface);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	ih_client_subsurface_destroy(sub);
	ih_client_surface_destroy(child);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	native.buffer = blue;
	struct test_popup popup = {0}, nested = {0};
	native_popup(&native, &popup, window.xdg_surface, NULL, 20);
	for (int i = 0; i < 20 && !popup.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(popup.configured);
	assert(iht_client_roundtrip(&native, server));
	native.buffer = green;
	native_popup(&native, &nested, popup.xdg_surface, NULL, 2);
	for (int i = 0; i < 20 && !nested.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(nested.configured);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 20, 20) == 0x0000ff);
	CHECK(iht_native_capture_pixel(server, &capture, 24, 24) == 0x00ff00);
	native_set_buffer(window.surface, NULL);
	assert(iht_client_roundtrip(&native, server));
	CHECK(!native.keyboard_focus);
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(iht_native_capture_pixel(server, &capture, 24, 24) == background);
	native_popup_destroy(&nested);
	native_popup_destroy(&popup);
	window.configured = false;
	ih_client_surface_commit(window.surface);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(window.configured);
	assert(iht_client_roundtrip(&native, server));
	iht_float_window_at_origin(server, &native, "Native scene", 64, 64);
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	struct test_layer layer;
	native.buffer = green;
	const uint32_t anchor = IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT;
	create_layer(&native, &layer, ZWLR_LAYER_SHELL_V1_LAYER_TOP, anchor,
		16, 16, 16, IH_LAYER_KB_NONE);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(layer.configured);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	CHECK(iht_native_capture_pixel(server, &capture, 4, 20) == 0xff0000);
	struct test_popup panel_popup = {0};
	native.buffer = blue;
	native_popup(&native, &panel_popup, NULL, layer.layer_surface, 2);
	for (int i = 0; i < 20 && !panel_popup.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(panel_popup.configured);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	native_set_buffer(layer.surface, NULL);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	native_popup_destroy(&panel_popup);
	layer.configured = false;
	native.buffer = green;
	ih_client_layer_set_anchor_size(layer.layer_surface, anchor, 16, 16);
	ih_client_surface_commit(layer.surface);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(layer.configured);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	destroy_layer(&layer);
	assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	/* R5 finding 1: a child borrows its parent's keyboard owner. Destroy
	 * the parent while the child surface survives (the child is parked),
	 * then drain the deferred sync, which reads every owner. ASan reports
	 * a use-after-free here if the borrowed owner is not cleared. */
	struct test_window doomed;
	configure_window(&native, &doomed, "Native doomed parent");
	doomed.buffer = blue;
	for (int i = 0; i < 20 && !doomed.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(doomed.configured);
	struct wl_surface *orphan = ih_client_create_surface(&native);
	void *orphan_sub = ih_client_create_subsurface(&native, orphan, doomed.surface);
	native_set_buffer(orphan, green);
	ih_client_surface_commit(doomed.surface);
	assert(iht_client_roundtrip(&native, server));
	ih_client_toplevel_destroy(doomed.toplevel);
	ih_client_xdg_surface_destroy(doomed.xdg_surface);
	ih_client_surface_destroy(doomed.surface);
	for (int i = 0; i < 5; i++)
		assert(iht_client_roundtrip(&native, server));
	native_set_buffer(orphan, blue);
	for (int i = 0; i < 5; i++)
		assert(iht_client_roundtrip(&native, server));
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	ih_client_subsurface_destroy(orphan_sub);
	ih_client_surface_destroy(orphan);
	assert(iht_client_roundtrip(&native, server));

	ih_client_buffer_destroy(red);
	ih_client_buffer_destroy(green);
	ih_client_buffer_destroy(blue);
	/* Disconnect with a mapped role and applied child, then check for stale pixels. */
	child = ih_client_create_surface(&native);
	sub = ih_client_create_subsurface(&native, child, window.surface);
	ih_client_surface_commit(window.surface);
	assert(iht_client_roundtrip(&native, server));
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	iht_emit_motion(server, pointer, 1, 1, 30);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 31);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 32);
	assert(iht_client_roundtrip(&native, server));
	CHECK(native.pointer_focus == window.surface && native.keyboard_focus == window.surface);
	ih_client_proxy_destroy((void *)sub);
	ih_client_proxy_destroy((void *)child);
	ih_client_proxy_destroy((void *)window.toplevel);
	ih_client_proxy_destroy((void *)window.xdg_surface);
	ih_client_proxy_destroy((void *)window.surface);
	ih_client_disconnect(&native);
	CHECK(iht_native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(!tp_native_has_keyboard_focus(server));
	ih_client_disconnect(&capture);

	tp_server_finish_native_scene(server);
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	native = (struct test_client){.shm_fd = -1};
	assert(ih_client_connect_native_fd(&native, pair[1]));
	assert(iht_client_roundtrip(&native, server));
	assert(tp_monitor_set_scale(server, server->selmon->output->name, 1.25f));
	assert(iht_client_roundtrip(&native, server));
	configure_window(&native, &window, "Native scene shutdown");
	struct native_membership initial = {.before_configure = &window};
	ih_client_membership_listen(&window, &initial);
	assert(native.fractional_manager);
	uint32_t fraction = 0;
	void *fractional = ih_client_fractional_scale(&native, window.surface, &fraction);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(window.configured && iht_client_roundtrip(&native, server));
	CHECK(initial.early_scale && initial.scale == 2 && fraction == 150);
	ih_client_proxy_destroy(fractional);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	ih_client_proxy_destroy((void *)window.buffer);
	ih_client_proxy_destroy((void *)window.toplevel);
	ih_client_proxy_destroy((void *)window.xdg_surface);
	ih_client_proxy_destroy((void *)window.surface);
	ih_client_disconnect(&native);
	CHECK_DONE("test_native_scene");
}

static bool wait_for_launch_probe(struct tp_server *server, const char *path) {
	for (int i = 0; i < 400; i++) {
		tp_server_dispatch(server, 5);
		FILE *file = fopen(path, "r");
		if (!file)
			continue;
		char result[16];
		bool read = fgets(result, sizeof(result), file) != NULL;
		fclose(file);
		if (read)
			return !strcmp(result, "pass\n");
	}
	return false;
}

void iht_watch_desktop_clicks(struct tp_server *s) {
	char hook_cfg[PATH_MAX];
	snprintf(hook_cfg, sizeof(hook_cfg), "%s/desktop-click.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *hf = fopen(hook_cfg, "wb");
	assert(hf);
	fputs("tp.on('desktop.click', function() tp.spawn('desktop-click') end)\n", hf);
	fclose(hf);
	CHECK(tp_lua_load_file(s->lua, hook_cfg, true, &s->settings, &s->settings));
	unlink(hook_cfg);
	tp_lua_set_spawn_fn(s->lua, iht_record_hook_spawn);
	iht_hook_event_count = 0;
}

int iht_test_native_public(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, server->socket));
	assert(iht_client_roundtrip(&client, server));
	CHECK(client.compositor && client.wm_base && client.shm);
	struct tp_hw_keyboard second_keyboard;
	tp_hw_keyboard_init(&second_keyboard, &iht_keyboard_impl, "second native keyboard");
	tp_keyboard_add(server, &second_keyboard.base);
	iht_send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	iht_send_key(&second_keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	iht_send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 2);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	tp_hw_keyboard_finish(&second_keyboard);
	CHECK(!(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT));
	CHECK(!client.lock_mgr && !client.screencopy_mgr);
	char locker_result[PATH_MAX], capture_result[PATH_MAX];
	snprintf(locker_result, sizeof(locker_result), "%s/locker-result", getenv("XDG_RUNTIME_DIR"));
	snprintf(capture_result, sizeof(capture_result), "%s/capture-result", getenv("XDG_RUNTIME_DIR"));
	const char *locker[] = {"/proc/self/exe", "--probe-wayland-peer", "locker", locker_result, NULL};
	const char *capture[] = {"/proc/self/exe", "--probe-wayland-peer", "capture", capture_result, NULL};
	CHECK(tp_session_lock_launch_argv(server, locker));
	CHECK(!tp_session_lock_launch_argv(server, locker));
	tp_capture_launch_argv(server, capture);
	CHECK(wait_for_launch_probe(server, locker_result));
	CHECK(wait_for_launch_probe(server, capture_result));
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(!tp_native_locker_running(server));

	struct test_window first, second;
	configure_window_app(&client, &first, "native.first", "Native first");
	configure_window_app(&client, &second, "native.second", "Native second");
	first.buffer = create_sized_buffer(&client, 96, 72);
	second.buffer = create_sized_buffer(&client, 96, 72);
	for (int i = 0; i < 12; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(tp_list_length(&server->clients) == 2);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &server->clients, link) {
		if (!strcmp(tp_client_app_id(c), "native.first"))
			a = c;
		if (!strcmp(tp_client_app_id(c), "native.second"))
			b = c;
	}
	assert(a && b && a->mon && b->mon);
	CHECK(a->id != b->id && tp_client_by_id(server, a->id) == a);
	assert(b->content_shown);
	struct tp_monitor *primary = b->mon;
	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 640, 480);
	struct tp_monitor *secondary = extra ? extra->data : NULL;
	assert(secondary);
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	server->cursor_mon = secondary;
	/* Exercise the public socket, including the client's pointer events.
	 * Only the opening keyboard surface may place the pointer, once. */
	CHECK(client.keyboard_focus == second.surface);
	ih_client_warp(&client, first.surface, 4, 4);
	assert(iht_client_roundtrip(&client, server));
	CHECK(server->cursor->x == secondary->area.x + 20);
	ih_client_warp(&client, second.surface, 12.5, 14);
	assert(iht_client_roundtrip(&client, server));
	CHECK(server->cursor_mon == primary);
	CHECK(client.pointer_focus == second.surface);
	CHECK(client.pointer_x == 12.5 && client.pointer_y == 14);
	CHECK(server->cursor->x == b->geom.x + 12.5 && server->cursor->y == b->geom.y + 14);
	ih_client_warp(&client, second.surface, 3, 4);
	assert(iht_client_roundtrip(&client, server));
	CHECK(client.pointer_x == 12.5 && client.pointer_y == 14);
	/* The tag visibility check below needs tag 2 to be off screen. */
	tp_hw_output_destroy(extra);
	assert(iht_client_roundtrip(&client, server));
	int before_frames = ih_client_frame_done_count();
	/* A visible surface still gets a frame for a commit without damage. */
	ih_client_window_request_frame(&second);
	for (int i = 0; i < 50 && ih_client_frame_done_count() == before_frames; i++) {
		assert(iht_client_roundtrip(&client, server));
		usleep(2000);
	}
	CHECK(ih_client_frame_done_count() == before_frames + 1);
	struct tp_rect overlap;
	CHECK(!tp_rect_intersection(&overlap, &a->geom, &b->geom));
	tp_focus(server, a);
	CHECK(tp_focused(server) == a);
	char response[4096];
	CHECK(iht_ipc_test_exchange(&client, server, getenv("TAM_PANE_SOCKET"),
		"windows\n", response, sizeof(response)));
	CHECK(strstr(response, "native.first") && strstr(response, "native.second"));
	tp_client_set_tags(a, tp_tag_mask(2));
	assert(iht_client_roundtrip(&client, server));
	CHECK(!tp_client_scene_is_enabled(a) && tp_client_scene_is_enabled(b));
	uint64_t id = a->id;
	ih_client_surface_attach(first.surface, NULL, 0, 0);
	ih_client_surface_commit(first.surface);
	assert(iht_client_roundtrip(&client, server));
	CHECK(!tp_client_by_id(server, id));
	first.configured = false;
	ih_client_toplevel_set_app_id(first.toplevel, "native.first");
	ih_client_surface_commit(first.surface);
	for (int i = 0; i < 6; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(tp_client_by_id(server, id) == a);

	extra = tp_headless_add_output(primary->output->backend, 640, 480);
	secondary = extra ? extra->data : NULL;
	assert(secondary);
	tp_focus(server, b);
	assert(iht_client_roundtrip(&client, server));
	CHECK(client.keyboard_focus == second.surface);
	/* Clicking empty output space leaves the active window able to type. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 10);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 11);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(iht_client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	CHECK(client.key_events == 2 && client.keys[0] == KEY_A);
	server->settings.focus_follows_mouse = true;
	iht_emit_motion(server, pointer, 0, 0, 14);
	CHECK(!tp_focused(server));
	for (int i = 0; i < 8 && client.keyboard_focus; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(!client.keyboard_focus);
	assert(tp_cursor_warp(server->cursor, &pointer->base, b->geom.x + 10, b->geom.y + 10));
	iht_emit_motion(server, pointer, 0, 0, 15);
	assert(iht_client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	server->settings.focus_follows_mouse = false;
	server->selmon = primary;
	CHECK(create_shm_buffer(&client) == 0);
	struct test_layer panel;
	create_layer_on(&client, &panel, client.outputs[0], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT, 0, 30, 30,
		IH_LAYER_KB_NONE);
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y + 30);
	CHECK(secondary->usable.y == secondary->area.y);
	/* A click on a layer surface is not a desktop click; the dock closes
	 * its Go menu on desktop.click. Empty space still is one (B48). */
	iht_watch_desktop_clicks(server);
	/* The panel centers its 2x2 buffer in the top strip. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		primary->area.x + (primary->area.w - 2) / 2 + 1, primary->area.y + 1));
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 20);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 21);
	for (int i = 0; i < 4; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(!iht_has_hook_event("desktop-click"));
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 22);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 23);
	for (int i = 0; i < 4; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(iht_has_hook_event("desktop-click"));
	destroy_layer(&panel);
	assert(iht_client_roundtrip(&client, server));
	assert(iht_client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);

	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(tp_list_empty(&server->clients));
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_public");
}
