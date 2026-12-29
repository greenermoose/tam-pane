/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_layers(struct input_run *run) {
	/* ---- 0.0.5: layer-shell exclusive zone, popups, keyboard focus ---- */
	run->m1 = run->server.selmon;
	CHECK(run->m1 != NULL);
	struct tp_rect area1 = run->m1->area;

	struct test_layer bar;
	create_layer(&run->client, &bar, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT,
		0, 32, 32, IH_LAYER_KB_NONE);
	for (unsigned int i = 0; i < 200 && !bar.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(bar.configured);
	CHECK(bar.width == (uint32_t)area1.w && bar.height == 32);
	/* Prod hit-testing needs a buffer leaf; wlroots hit the bare surface. */
	struct wl_buffer *bar_buf = create_sized_buffer(&run->client, area1.w, 32);
	native_set_buffer(bar.surface, bar_buf);
	ih_client_surface_commit(bar.surface);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->m1->usable.y == area1.y + 32);
	CHECK(run->m1->usable.h == area1.h - 32);
	CHECK(run->c0->geom.y >= run->m1->usable.y);
	CHECK(run->c1->geom.y >= run->m1->usable.y);

	/* Clicking a NONE-interactivity bar delivers pointer button without
	 * stealing keyboard focus from the active toplevel. */
	tp_focus(&run->server, run->c0);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	unsigned int buttons_before = run->client.pointer_buttons;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, area1.x + 1.0, area1.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 130);
	tp_pointer_refocus_now(&run->server);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 131);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 132);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.pointer_buttons > buttons_before);
	CHECK(tp_focused(&run->server) == run->c0);
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));

	/* Layer popup attaches to TP_LAYER_OVERLAY, configures, and receives clicks. */
	struct test_popup pop = { .client = &run->client };
	ih_client_create_popup_ex(&run->client, &pop, NULL, bar.layer_surface,
		100, 80, 0, 0, 20, 32, IH_POS_ANCHOR_BOTTOM_LEFT,
		IH_POS_GRAVITY_BOTTOM_RIGHT, 0);
	for (unsigned int i = 0; i < 200 && !pop.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(pop.configured);
	native_popup_destroy(&pop);

	/* Destroying the bar restores run->m1->usable and expands tiled windows. */
	destroy_layer(&bar);
	for (unsigned int i = 0; i < 50 && run->m1->usable.y != area1.y; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->m1->usable.y == area1.y && run->m1->usable.h == area1.h);
	CHECK(run->c0->geom.y < area1.y + 32);

	/* Ordinary TOP EXCLUSIVE layer surface grabs keyboard focus on map,
	 * restores on destroy. */
	struct test_layer launcher;
	create_layer(&run->client, &launcher, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !launcher.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) != NULL);
	CHECK(run->client.keyboard_focus == launcher.surface);
	destroy_layer(&launcher);
	for (unsigned int i = 0; i < 50 && tp_native_keyboard_surface(&run->server) != NULL; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));
	CHECK(tp_focused(&run->server) == run->c0);

	/* Exclusive OVERLAY keyboard focus is allowed for direct same-UID,
	 * non-sandboxed clients (matching TOP + EXCLUSIVE and zwlr_layer_shell_v1). */
	CHECK(tp_security_allow_privileged(
		tp_wire_client_security_context(
			tp_wire_window_client(run->c0->wire_window)) != NULL,
		tp_wire_client_uid(tp_wire_window_client(run->c0->wire_window)),
		getuid()));
	struct test_layer overlay_excl;
	create_layer(&run->client, &overlay_excl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !overlay_excl.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) != NULL);
	CHECK(run->client.keyboard_focus == overlay_excl.surface);
	destroy_layer(&overlay_excl);
	for (unsigned int i = 0; i < 50 && tp_native_keyboard_surface(&run->server) != NULL; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));
	CHECK(tp_focused(&run->server) == run->c0);

	/* ON_DEMAND layer surface takes focus only when clicked, yields on window click. */
	struct test_layer ondemand;
	create_layer(&run->client, &ondemand, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, 0, IH_LAYER_KB_ON_DEMAND);
	for (unsigned int i = 0; i < 200 && !ondemand.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));
	CHECK(tp_focused(&run->server) == run->c0);
	tp_cursor_warp(run->server.cursor, &run->pointer.base, area1.x + 1.0, area1.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 140);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 141);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 142);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) != NULL);
	CHECK(run->client.keyboard_focus == ondemand.surface);
	destroy_layer(&ondemand);
	for (unsigned int i = 0; i < 50; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_focused(&run->server) == run->c0);
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));

	/* A click on a NONE layer while an exclusive layer holds the keyboard
	 * (the dock's Go menu and its dismiss surface) must not leave the
	 * keyboard with nobody once both close. */
	struct test_layer menu, dismiss;
	create_layer(&run->client, &dismiss, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT,
		200, 100, -1, IH_LAYER_KB_NONE);
	create_layer(&run->client, &menu, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		IH_LAYER_ANCHOR_BOTTOM | IH_LAYER_ANCHOR_LEFT,
		200, 100, -1, IH_LAYER_KB_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !(menu.configured && dismiss.configured); i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.keyboard_focus == menu.surface);
	tp_cursor_warp(run->server.cursor, &run->pointer.base, area1.x + 1.0, area1.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 143);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 144);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 145);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.keyboard_focus == menu.surface);
	destroy_layer(&menu);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));
	destroy_layer(&dismiss);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_keyboard_surface(&run->server) == tp_client_wire_surface(run->c0));
	CHECK(tp_focused(&run->server) == run->c0);

	/* ---- 0.0.5: multi-monitor focus, window move, hot-plug recovery ---- */
	run->headless = run->m1->output->backend;
	struct tp_hw_output *o2 = tp_headless_add_output(run->headless, 800, 600);
	CHECK(o2 != NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.monitors) == 2);
	struct tp_monitor *m2 = o2->data;
	CHECK(m2 != NULL && m2 != run->m1);
	/* Raw-tag, per-output scenarios below exercise Omarchy Mode. */
	CHECK(tp_desktop_cycle(&run->server));
	CHECK(tp_desktop_cycle(&run->server));
	CHECK(tp_desktop_select(m2, 2, false));
	CHECK(tp_monitor_in_dir(&run->server, run->m1, TP_DIR_RIGHT) == m2);
	CHECK(tp_monitor_in_dir(&run->server, m2, TP_DIR_LEFT) == run->m1);

	/* Meta+Period / Meta+Comma switch selected monitor. */
	CHECK(run->server.selmon == run->m1);
	iht_chord(&run->keyboard, KEY_DOT, false, false);
	CHECK(run->server.selmon == m2);
	iht_chord(&run->keyboard, KEY_COMMA, false, false);
	CHECK(run->server.selmon == run->m1);

	/* Meta+Shift+Period moves focused window run->c1 from run->m1 to m2. */
	tp_focus(&run->server, run->c1);
	iht_chord(&run->keyboard, KEY_DOT, true, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->mon == m2 && run->c0->mon == run->m1);
	CHECK(run->c1->geom.x >= m2->usable.x);
	iht_chord(&run->keyboard, KEY_DOT, false, false);
	CHECK(run->server.selmon == m2 && tp_focused(&run->server) == run->c1);

	/* A stationary pointer does not undo keyboard focus, but motion does. */
	run->server.settings.focus_follows_mouse = true;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, run->c0->geom.x + 1.0,
					run->c0->geom.y + 1.0);
	tp_pointer_refocus_now(&run->server);
	CHECK(tp_focused(&run->server) == run->c1);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 155);
	CHECK(tp_focused(&run->server) == run->c0 && run->server.selmon == run->m1);
	run->server.settings.focus_follows_mouse = false;

	/* Tiled movement is committed only on drop and preserves tiling. */
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 156);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 157);
	CHECK(run->server.grab.mode == TP_GRAB_MOVE && run->server.grab.tiled);
	CHECK(run->server.grab.move_outline != NULL);
	iht_emit_motion(&run->server, &run->pointer, m2->area.x + 40.0 - run->server.cursor->x, 0, 158);
	CHECK(run->c0->mon == run->m1);
	tp_pointer_cancel_grab(&run->server, run->c0);
	CHECK(run->server.grab.mode == TP_GRAB_NONE && run->c0->mon == run->m1);
	tp_cursor_warp(run->server.cursor, &run->pointer.base, run->c0->geom.x + 1.0,
					run->c0->geom.y + 1.0);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 159);
	iht_emit_motion(&run->server, &run->pointer, m2->area.x + 40.0 - run->server.cursor->x, 0, 160);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 161);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 162);
	CHECK(run->c0->mon == m2 && !run->c0->floating && tp_focused(&run->server) == run->c0);
	CHECK(run->c0->tags == tp_tagview_current(&m2->view));
	tp_client_set_monitor(run->c0, run->m1, true);
	tp_arrange_flush(&run->server);

	/* Dragging a floating window onto another monitor moves it there in
	 * full: monitor, tags, focus slots and layout trees (R1 findings 6 and
	 * 13). Then Meta+Shift+Comma brings it back and it tiles again. */
	tp_focus(&run->server, run->c0);
	iht_chord(&run->keyboard, KEY_V, false, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->floating && run->c0->mon == run->m1);
	/* The test clients draw a 2x2 buffer: point inside it. */
	tp_cursor_warp(run->server.cursor, &run->pointer.base, run->c0->float_geom.x + 1.0,
		run->c0->float_geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 160);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 161);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 162);
	CHECK(run->server.grab.mode == TP_GRAB_MOVE && run->server.grab.client == run->c0);
	iht_emit_motion(&run->server, &run->pointer, m2->area.x + 40.0 - run->server.cursor->x, 0, 163);
	CHECK(run->c0->mon == m2);
	CHECK(run->c0->tags == tp_tagview_current(&m2->view));
	CHECK(run->c0->home_output == NULL);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		CHECK(run->m1->focus[i] != run->c0);
		CHECK(!tp_dwindle_find(&run->m1->layouts[i].dwindle, run->c0));
	}
	CHECK(m2->focus[tp_tags_slot(tp_tagview_current(&m2->view))] == run->c0);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 164);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 165);
	CHECK(run->server.grab.mode == TP_GRAB_NONE && run->c0->mon == m2);
	CHECK(tp_focused(&run->server) == run->c0);
	iht_chord(&run->keyboard, KEY_COMMA, true, false);
	CHECK(run->c0->mon == run->m1 && run->c0->floating);
	CHECK(run->c0->float_geom.x >= run->m1->usable.x &&
		run->c0->float_geom.x + run->c0->float_geom.w <= run->m1->usable.x + run->m1->usable.w);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m2->focus[i] != run->c0);
	tp_focus(&run->server, run->c0);
	iht_chord(&run->keyboard, KEY_V, false, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(!run->c0->floating && run->c0->mon == run->m1);
	CHECK(tp_dwindle_find(&tp_monitor_layout(run->m1)->dwindle, run->c0) != NULL);
	tp_monitor_focus(&run->server, m2);
	tp_focus(&run->server, run->c1);
	CHECK(run->server.selmon == m2 && tp_focused(&run->server) == run->c1);

	/* B9: Meta+V on a window that mapped tiled floats it at half its own
	 * monitor, centred. A later float returns to its last floating place,
	 * and that place follows the window to another monitor. Before 0.1.17
	 * it floated at its first size at the layout's (0, 0), which is on
	 * run->m1, and a tiled window's floating place stayed behind on a move. */
	{
		struct wl_buffer *big = create_sized_buffer(&run->client, 200, 150);
		CHECK(big != NULL);
		if (!big) return false;
		int before = tp_list_length(&run->server.clients);
		configure_window(&run->client, &run->client.windows[2], "float-later");
		run->client.windows[2].buffer = big;
		for (unsigned int i = 0;
				i < 1000 && tp_list_length(&run->server.clients) == before; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		struct tp_client *cb = tp_focused(&run->server);
		CHECK(cb && cb != run->c0 && cb != run->c1);
		if (!cb || cb == run->c0 || cb == run->c1) return false;
		CHECK(cb->mon == m2 && !cb->floating);
		CHECK(tp_wire_window_current(cb->wire_window)->geometry.width == 200);

		iht_chord(&run->keyboard, KEY_V, false, false);
		tp_server_dispatch(&run->server, 0);
		struct tp_rect u2 = m2->usable;
		int32_t hw = u2.w / 2, hh = u2.h / 2;
		CHECK(cb->floating && cb->mon == m2);
		CHECK(cb->float_geom.w == hw && cb->float_geom.h == hh);
		CHECK(cb->float_geom.x == u2.x + (u2.w - hw) / 2 &&
			cb->float_geom.y == u2.y + (u2.h - hh) / 2);
		CHECK(cb->geom.x == cb->float_geom.x && cb->geom.y == cb->float_geom.y);

		/* As if Fred had moved it: tile it, float it, it comes back. */
		cb->float_geom.x += 30;
		struct tp_rect placed = cb->float_geom;
		iht_chord(&run->keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		iht_chord(&run->keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.x == placed.x &&
			cb->float_geom.y == placed.y && cb->float_geom.w == placed.w &&
			cb->float_geom.h == placed.h);

		/* Tile it, send it to run->m1 while tiled, float it: it floats on run->m1. */
		iht_chord(&run->keyboard, KEY_V, false, false);
		iht_chord(&run->keyboard, KEY_COMMA, true, false);
		CHECK(cb->mon == run->m1 && !cb->floating);
		tp_focus(&run->server, cb);
		iht_chord(&run->keyboard, KEY_V, false, false);
		struct tp_rect u1m = run->m1->usable;
		CHECK(cb->floating && cb->mon == run->m1);
		CHECK(cb->float_geom.x >= u1m.x && cb->float_geom.y >= u1m.y &&
			cb->float_geom.x + cb->float_geom.w <= u1m.x + u1m.w &&
			cb->float_geom.y + cb->float_geom.h <= u1m.y + u1m.h);

		/* A floating place off its monitor (as for a window that mapped
		 * with no monitor) is treated as a first float. */
		iht_chord(&run->keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		cb->float_geom = (struct tp_rect){-5000, -5000, 200, 150};
		iht_chord(&run->keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.w == u1m.w / 2 &&
			cb->float_geom.h == u1m.h / 2 &&
			cb->float_geom.x == u1m.x + (u1m.w - u1m.w / 2) / 2 &&
			cb->float_geom.y == u1m.y + (u1m.h - u1m.h / 2) / 2);

		destroy_window(&run->client.windows[2]);
		for (unsigned int i = 0;
				i < 100 && tp_list_length(&run->server.clients) > before; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_list_length(&run->server.clients) == before);
		ih_client_buffer_destroy(big);
		tp_monitor_focus(&run->server, m2);
		tp_focus(&run->server, run->c1);
		CHECK(run->server.selmon == m2 && tp_focused(&run->server) == run->c1);
	}

	/* Layer surface on m2 is cleanly closed when m2 is unplugged; run->c1 moves
	 * to run->m1 keeping its tags and remembering m2's output name. */
	struct test_layer bar2;
	create_layer_on(&run->client, &bar2, run->client.outputs[1], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP |
		IH_LAYER_ANCHOR_LEFT |
		IH_LAYER_ANCHOR_RIGHT,
		0, 24, 24, IH_LAYER_KB_NONE);
	for (unsigned int i = 0; i < 200 && !bar2.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(m2->usable.y == m2->area.y + 24);

	/* A monitor that is removed and returns, as when a suspend drops and
	 * re-adds a display, comes back on the tags it showed, with its tiled
	 * layout and its windows' floating places. */
	tp_tagview_show(&m2->view, tp_tag_mask(3));
	tp_tagview_show(&m2->view, run->c1->tags);
	struct tp_tagview saved_view = m2->view;
	run->c1->float_geom = (struct tp_rect){m2->area.x + 100, m2->area.y + 80,
		300, 200};
	tp_arrange(m2);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_layout_contains(tp_monitor_layout(m2), run->c1));

	tp_tags_t saved_tags = run->c1->tags;
	char saved_name[64];
	snprintf(saved_name, sizeof(saved_name), "%s", o2->name);
	tp_hw_output_destroy(o2);
	for (unsigned int i = 0; i < 50 && !bar2.closed; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(bar2.closed);
	destroy_layer(&bar2);
	CHECK(tp_list_length(&run->server.monitors) == 1);
	CHECK(run->c1->mon == run->m1);
	CHECK(run->c1->tags == saved_tags);
	CHECK(run->c1->home_output != NULL && strcmp(run->c1->home_output, saved_name) == 0);
	struct tp_parked_monitor *parked =
		tp_monitor_parked_find(&run->server, saved_name);
	unsigned int saved_slot = tp_tags_slot(tp_tagview_current(&saved_view));
	const void *saved_root = NULL;
	CHECK(parked != NULL);
	if (parked) {
		saved_root = parked->layouts[saved_slot].dwindle.root;
		CHECK(saved_root != NULL);
		CHECK(tp_tagview_current(&parked->view) ==
			tp_tagview_current(&saved_view));
		CHECK(tp_layout_contains(
			&parked->layouts[tp_tags_slot(tp_tagview_current(&saved_view))],
			run->c1));
	}

	/* When a monitor with the remembered name returns, run->c1 moves back.
	 * Headless outputs never reuse a name, so rename what was kept. */
	free(run->c1->home_output);
	run->c1->home_output = strdup("HEADLESS-3");
	if (parked) {
		free(parked->name);
		parked->name = strdup("HEADLESS-3");
	}
	struct tp_hw_output *o3 = tp_headless_add_output(run->headless, 800, 600);
	CHECK(o3 != NULL && strcmp(o3->name, "HEADLESS-3") == 0);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->c1->mon == o3->data);
	CHECK(run->c1->home_output == NULL);
	CHECK(run->c1->tags == saved_tags);
	run->m3 = o3->data;
	CHECK(tp_tagview_current(&run->m3->view) == tp_tagview_current(&saved_view));
	CHECK(run->m3->view.slot[run->m3->view.cur ^ 1u] == tp_tag_mask(3));
	CHECK(tp_layout_contains(tp_monitor_layout(run->m3), run->c1));
	/* The same tiled layout tree, not a fresh one built around run->c1. */
	CHECK((const void *)run->m3->layouts[saved_slot].dwindle.root == saved_root);
	CHECK(run->c1->float_geom.x == run->m3->area.x + 100 &&
		run->c1->float_geom.y == run->m3->area.y + 80 && run->c1->float_geom.w == 300 &&
		run->c1->float_geom.h == 200);
	CHECK(tp_monitor_parked_find(&run->server, "HEADLESS-3") == NULL);

	/* 0.2.14: monitor mode commits a mode, and refuses an output that is
	 * off, where a commit would retrain nothing. */
	{
		char why[128] = {0};
		CHECK(tp_monitor_set_mode(&run->server, o3->name, 1024, 768, 50000, why,
			sizeof(why)));
		CHECK(o3->width == 1024 && o3->height == 768 && o3->refresh == 50000);
		CHECK(run->m3->area.w == 1024 && run->m3->area.h == 768);
		CHECK(!tp_monitor_set_mode(&run->server, "NO-SUCH-OUTPUT", 800, 600, 0, why,
			sizeof(why)));
		CHECK(strcmp(why, "unknown monitor") == 0);
		CHECK(tp_output_power_set(&run->server, o3, false));
		CHECK(!tp_monitor_set_mode(&run->server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(strstr(why, "off") != NULL);
		CHECK(o3->width == 1024);
		CHECK(tp_output_power_set(&run->server, o3, true));
		CHECK(tp_monitor_set_mode(&run->server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(o3->width == 800 && o3->height == 600 && o3->refresh == 60000);
		for (unsigned int i = 0; i < 20; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	return true;
}
