/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_drag(struct input_run *run) {
	/* The pointer starts over the headless output. Motion and a button must
	 * be delivered to the surface underneath it. */
	struct tp_client *first = tp_container_of(run->server.clients.next, first, link);
	double target_x = first->geom.x + 0.25, target_y = first->geom.y + 0.25;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, target_x, target_y);
	struct tp_hw_pointer_motion_event motion = {
		.pointer = &run->pointer,
		.time_msec = 30,
		.delta_x = 0,
		.delta_y = 0,
		.unaccel_dx = 0,
		.unaccel_dy = 0,
	};
	tp_signal_emit_mutable(&run->server.cursor->events.motion, &motion);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	motion.time_msec++;
	motion.delta_x = motion.delta_y = 0.25;
	motion.unaccel_dx = motion.unaccel_dy = 0.25;
	tp_signal_emit_mutable(&run->server.cursor->events.motion, &motion);
	struct tp_hw_pointer_button_event button = {
		.pointer = &run->pointer,
		.time_msec = 31,
		.button = BTN_LEFT,
		.state = WL_POINTER_BUTTON_STATE_PRESSED,
	};
	tp_signal_emit_mutable(&run->server.cursor->events.button, &button);
	button.time_msec++;
	button.state = WL_POINTER_BUTTON_STATE_RELEASED;
	tp_signal_emit_mutable(&run->server.cursor->events.button, &button);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.pointer_enters > 0);
	CHECK(run->client.pointer_motions > 0);
	CHECK(run->client.pointer_buttons == 2);

	/* Chromium uses start_drag even for dragging within one window. As a
	 * client, request a data drag using the serial from a held left button. */
	if (!run->client.data_device_mgr || !run->client.pointer_focus)
		return false;
	ih_client_data_device(&run->client);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 33);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	uint32_t drag_serial = run->client.pointer_button_serial;
	CHECK(drag_serial != 0);
	ih_client_data_device_start_drag(&run->client, NULL, run->client.pointer_focus, NULL, drag_serial);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_native_drag_active(&run->server) && tp_native_pointer_busy(&run->server));
	iht_emit_motion(&run->server, &run->pointer, 1, 1, 34);
	CHECK(tp_native_drag_active(&run->server));
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 35);
	CHECK(!tp_native_drag_active(&run->server) && !tp_native_pointer_busy(&run->server));
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	ih_client_data_device_release(&run->client);
	if (!iht_pump(&run->client, &run->server)) return false;

	/* Exercise all tag bindings, including shifted digit symbol handling. */
	struct tp_client *a = tp_focused(&run->server);
	struct tp_client *b;
	tp_list_for_each(b, &run->server.clients, link) if (b != a) break;
	struct tp_monitor *m = a->mon;
	for (unsigned int n = 1; n <= TP_TAG_COUNT; n++) {
		iht_chord(&run->keyboard, KEY_1 + n - 1, true, false);
		CHECK(a->tags == tp_tag_mask(n));
		iht_chord(&run->keyboard, KEY_1 + n - 1, false, false);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		tp_focus(&run->server, a);
		iht_chord(&run->keyboard, KEY_1 + n - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n)); /* cannot remove last tag */
		unsigned int other = n == TP_TAG_COUNT ? 1 : n + 1;
		iht_chord(&run->keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == (tp_tag_mask(n) | tp_tag_mask(other)));
		iht_chord(&run->keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tags_count(tp_tagview_current(&m->view)) == 2);
		iht_chord(&run->keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		iht_chord(&run->keyboard, KEY_1 + n - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		iht_chord(&run->keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n));
	}
	/* The same shared window must not overwrite another tag's memory. */
	tp_client_set_tags(a, tp_tag_mask(1) | tp_tag_mask(2));
	tp_client_set_tags(b, tp_tag_mask(1) | tp_tag_mask(2));
	iht_chord(&run->keyboard, KEY_1, false, false);
	tp_focus(&run->server, a);
	iht_chord(&run->keyboard, KEY_2, false, false);
	tp_focus(&run->server, b);
	iht_chord(&run->keyboard, KEY_1, false, false);
	CHECK(tp_focused(&run->server) == a);
	iht_chord(&run->keyboard, KEY_TAB, false, false);
	CHECK(tp_focused(&run->server) == b);
	iht_chord(&run->keyboard, KEY_1, false, true);
	tp_focus(&run->server, a); /* combined slot */
	iht_chord(&run->keyboard, KEY_2, false, false);
	tp_focus(&run->server, b);
	iht_chord(&run->keyboard, KEY_1, false, true);
	CHECK(tp_focused(&run->server) == a);
	tp_client_set_tags(a, tp_tag_mask(9));
	tp_server_dispatch(&run->server, 0);
	CHECK(tp_focused(&run->server) == b);
	CHECK(m->focus[1] != a && m->focus[2] != a && m->focus[0] != a);
	CHECK(!tp_client_scene_is_enabled(a));
	iht_chord(&run->keyboard, KEY_8, false, false);
	iht_chord(&run->keyboard, KEY_1, false, false);
	CHECK(tp_focused(&run->server) == b);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.keyboard_focus == (b == first ? run->client.windows[1].surface
		: run->client.windows[0].surface));

	/* The close binding must send xdg_toplevel.close to the focused client. */
	iht_send_key(&run->keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	iht_send_key(&run->keyboard, 17, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
	iht_send_key(&run->keyboard, 17, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
	iht_send_key(&run->keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct test_window *focused = run->client.keyboard_focus == run->client.windows[0].surface
		? &run->client.windows[0]
		: run->client.keyboard_focus == run->client.windows[1].surface
			? &run->client.windows[1]
			: NULL;
	CHECK(focused && focused->closed);
	if (focused) destroy_window(focused);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 2; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 1);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m->focus[i] != b);
	iht_chord(&run->keyboard, KEY_9, false, false);
	CHECK(tp_focused(&run->server) == a);

	/* 0.0.4: tiling resize, directional swap/move, floating move/resize, and
	 * grab cleanup on unmap. Put 3 windows on tag 1 as [run->c0 | [run->c1 / c2]]. */
	iht_chord(&run->keyboard, KEY_1, true, false);
	iht_chord(&run->keyboard, KEY_1, false, false);
	tp_cursor_warp(run->server.cursor, &run->pointer.base, 1270.0, 710.0);
	struct test_window *slot1 = run->client.windows[0].surface
		? &run->client.windows[1] : &run->client.windows[0];
	configure_window(&run->client, slot1, "tile-two");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 2; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	run->c1 = tp_focused(&run->server);
	configure_window(&run->client, &run->client.windows[2], "tile-three");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	struct tp_client *c2 = tp_focused(&run->server);
	run->c0 = a;
	CHECK(run->c0 != run->c1 && run->c1 != c2 && run->c0 != c2);
	CHECK(run->c0->geom.x < run->c1->geom.x && run->c1->geom.y < c2->geom.y);

	/* Keyboard split resize: Meta+Alt+Right grows run->c0; Meta+Alt+Down grows run->c1. */
	int32_t w0_before = run->c0->geom.w;
	tp_focus(&run->server, run->c0);
	iht_chord_mod(&run->keyboard, KEY_RIGHT, false, false, true);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.w > w0_before);
	iht_chord_mod(&run->keyboard, KEY_LEFT, false, false, true);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.w == w0_before);

	int32_t h1_before = run->c1->geom.h;
	tp_focus(&run->server, run->c1);
	iht_chord_mod(&run->keyboard, KEY_DOWN, false, false, true);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.h > h1_before);
	iht_chord_mod(&run->keyboard, KEY_UP, false, false, true);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.h == h1_before);

	/* Directional swap: Meta+Shift+Down swaps run->c1 and c2. */
	struct tp_rect g1 = run->c1->geom, g2 = c2->geom;
	tp_focus(&run->server, run->c1);
	iht_chord_mod(&run->keyboard, KEY_DOWN, true, false, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.y == g2.y && c2->geom.y == g1.y);
	CHECK(tp_focused(&run->server) == run->c1);
	iht_chord_mod(&run->keyboard, KEY_UP, true, false, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.y == g1.y && c2->geom.y == g2.y);

	/* Directional move: Meta+Ctrl+Right moves run->c0 into run->c1's slot -> [[run->c0|run->c1]/c2]. */
	tp_focus(&run->server, run->c0);
	iht_chord_mod(&run->keyboard, KEY_RIGHT, false, true, false);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.y == run->c1->geom.y && run->c0->geom.x < run->c1->geom.x);
	CHECK(c2->geom.y > run->c0->geom.y && c2->geom.w > run->c0->geom.w);

	/* Tiled pointer resize: Meta+Right-drag on run->c0 widens run->c0. */
	w0_before = run->c0->geom.w;
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		run->c0->geom.x + 1.0, run->c0->geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 100);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	iht_emit_button(&run->server, &run->pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 102);
	CHECK(run->server.grab.mode == TP_GRAB_RESIZE && run->server.grab.tiled);
	iht_emit_motion(&run->server, &run->pointer, 80.0, 0.0, 103);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.w > w0_before);
	iht_emit_button(&run->server, &run->pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 104);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 105);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* W52 tiled drop: Meta+Left-drag run->c0 and release it on itself, which
	 * changes nothing, then over the right part of c2, which splits c2's
	 * tile and leaves run->c1 alone across the top. */
	struct tp_rect d0 = run->c0->geom, d1 = run->c1->geom, d2 = c2->geom;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, d0.x + 1.0, d0.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 106);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 107);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 108);
	CHECK(run->server.grab.mode == TP_GRAB_MOVE && run->server.grab.tiled &&
		run->server.grab.client == run->c0);
	iht_emit_motion(&run->server, &run->pointer, 5.0, 5.0, 109);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 110);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.x == d0.x && run->c0->geom.w == d0.w && run->c1->geom.x == d1.x &&
		c2->geom.y == d2.y && c2->geom.w == d2.w);

	tp_cursor_warp(run->server.cursor, &run->pointer.base, d0.x + 1.0, d0.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 111);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 111);
	CHECK(run->server.grab.mode == TP_GRAB_MOVE && run->server.grab.client == run->c0);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		d2.x + d2.w * 0.75, d2.y + d2.h / 2.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 112);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 113);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 114);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.y == d1.y && run->c1->geom.x == d0.x);
	CHECK(run->c1->geom.w > d1.w);
	CHECK(run->c0->geom.y == d2.y && c2->geom.y == d2.y);
	CHECK(c2->geom.x == d2.x && run->c0->geom.x > c2->geom.x);
	CHECK(run->c0->geom.w < d2.w && c2->geom.w < d2.w);
	CHECK(tp_focused(&run->server) == run->c0);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Drop run->c0 back on run->c1's left part: [[run->c0|run->c1]/c2] again, evenly split. */
	struct tp_rect e1 = run->c1->geom;
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		run->c0->geom.x + 1.0, run->c0->geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 115);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 116);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 117);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		e1.x + e1.w * 0.25, e1.y + e1.h / 2.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 118);
	CHECK(run->server.grab.drop_preview != NULL);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 119);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 120);
	CHECK(run->server.grab.drop_preview == NULL);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.y == d0.y && run->c1->geom.y == d0.y && run->c0->geom.x == d0.x);
	CHECK(run->c1->geom.x > run->c0->geom.x && c2->geom.y == d2.y && c2->geom.w == d2.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Sibling three-zone drop + live preview: run->c0 and run->c1 are side-by-side
	 * siblings on the top half. Drag run->c0 onto run->c1's top third -> stacked
	 * [run->c0 / run->c1], middle third -> swapped [run->c1 / run->c0], left third -> [run->c0 | run->c1]. */
	struct tp_rect s0 = run->c0->geom, s1 = run->c1->geom;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, s0.x + 1.0, s0.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 121);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 122);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 123);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		s1.x + s1.w / 2.0, s1.y + s1.h * 0.15);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 124);
	CHECK(run->server.grab.drop_preview != NULL);
	CHECK(run->server.grab.drop_preview_box.x == s0.x &&
		run->server.grab.drop_preview_box.y == s0.y &&
		run->server.grab.drop_preview_box.w > s0.w &&
		run->server.grab.drop_preview_box.h < s0.h);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 125);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 126);
	CHECK(run->server.grab.drop_preview == NULL);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.x == s0.x && run->c1->geom.x == s0.x);
	CHECK(run->c0->geom.y == s0.y && run->c1->geom.y > run->c0->geom.y);
	CHECK(run->c0->geom.w == run->c1->geom.w && run->c0->geom.w > s0.w);

	/* Stacked: drag run->c0 onto run->c1's middle third -> swap [run->c1 / run->c0]. */
	struct tp_rect st0 = run->c0->geom, st1 = run->c1->geom;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, st0.x + 1.0, st0.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 127);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 128);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 129);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		st1.x + st1.w * 0.5, st1.y + st1.h * 0.5);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 130);
	CHECK(run->server.grab.drop_preview != NULL);
	CHECK(run->server.grab.drop_preview_box.x == st1.x &&
		run->server.grab.drop_preview_box.y == st1.y &&
		run->server.grab.drop_preview_box.w == st1.w &&
		run->server.grab.drop_preview_box.h == st1.h);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 131);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 132);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c1->geom.y == st0.y && run->c0->geom.y == st1.y);

	/* Stacked: drag run->c0 onto run->c1's left third -> back to [run->c0 | run->c1]. */
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		run->c0->geom.x + 1.0, run->c0->geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 133);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 134);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 135);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		run->c1->geom.x + run->c1->geom.w * 0.15, run->c1->geom.y + run->c1->geom.h * 0.5);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 136);
	CHECK(run->server.grab.drop_preview != NULL);
	CHECK(run->server.grab.drop_preview_box.x == s0.x &&
		run->server.grab.drop_preview_box.y == s0.y &&
		run->server.grab.drop_preview_box.w == s0.w &&
		run->server.grab.drop_preview_box.h == s0.h);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 137);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 138);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->c0->geom.x == s0.x && run->c0->geom.y == s0.y && run->c0->geom.w == s0.w);
	CHECK(run->c1->geom.x == s1.x && run->c1->geom.y == s1.y && run->c1->geom.w == s1.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Floating toggle, keyboard resize, pointer move, and pointer resize. */
	tp_focus(&run->server, c2);
	iht_chord(&run->keyboard, KEY_V, false, false);
	CHECK(c2->floating);
	CHECK(c2->float_geom.w >= TP_FLOAT_MIN_W && c2->float_geom.h >= TP_FLOAT_MIN_H);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* Keyboard resize on floating window. */
	int32_t fw = c2->float_geom.w, fh = c2->float_geom.h;
	iht_chord_mod(&run->keyboard, KEY_RIGHT, false, false, true);
	iht_chord_mod(&run->keyboard, KEY_DOWN, false, false, true);
	CHECK(c2->float_geom.w == fw + run->server.settings.resize_step);
	CHECK(c2->float_geom.h == fh + run->server.settings.resize_step);

	/* Pointer move on floating window (Meta + BTN_LEFT). */
	unsigned int buttons_before = run->client.pointer_buttons;
	int32_t fx = c2->float_geom.x, fy = c2->float_geom.y;
	tp_cursor_warp(run->server.cursor, &run->pointer.base, fx + 1.0, fy + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 110);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 111);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 112);
	CHECK(run->server.grab.mode == TP_GRAB_MOVE && run->server.grab.client == c2);
	iht_emit_motion(&run->server, &run->pointer, 50.0, 30.0, 113);
	CHECK(c2->float_geom.x == fx + 50 && c2->float_geom.y == fy + 30);
	iht_emit_button(&run->server, &run->pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 114);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 115);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.pointer_buttons == buttons_before); /* grab swallowed buttons */

	/* Pointer resize on floating window (Meta + BTN_RIGHT from top-left
	 * quadrant clamps at TP_FLOAT_MIN_W/H while anchoring bottom-right). */
	int32_t right_edge = c2->float_geom.x + c2->float_geom.w;
	int32_t bottom_edge = c2->float_geom.y + c2->float_geom.h;
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		c2->float_geom.x + 1.0, c2->float_geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 120);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 121);
	iht_emit_button(&run->server, &run->pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 122);
	CHECK(run->server.grab.mode == TP_GRAB_RESIZE && !run->server.grab.tiled);
	iht_emit_motion(&run->server, &run->pointer, 2000.0, 2000.0, 123);
	CHECK(c2->float_geom.w == TP_FLOAT_MIN_W && c2->float_geom.h == TP_FLOAT_MIN_H);
	CHECK(c2->float_geom.x + c2->float_geom.w == right_edge);
	CHECK(c2->float_geom.y + c2->float_geom.h == bottom_edge);

	/* Unmapping a grabbed window mid-drag cancels the grab cleanly. */
	destroy_window(&run->client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 124);

	/* A tiled drag survives another window leaving the tree. Open a window,
	 * Meta+Right-drag the window it split, then close the new window
	 * mid-drag: the split the drag was holding is freed, so the next motion
	 * must not touch it, and the drag carries on against the tree that is
	 * left. */
	configure_window(&run->client, &run->client.windows[2], "tile-extra");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	struct tp_client *cx = tp_focused(&run->server);
	CHECK(cx && cx != run->c0 && cx != run->c1 && !cx->floating && cx->mon);
	if (!cx || !cx->mon) return false;
	struct tp_dwindle_node *xn =
		tp_dwindle_find(&tp_monitor_layout(cx->mon)->dwindle, cx);
	CHECK(xn && xn->parent);
	if (!xn || !xn->parent) return false;
	struct tp_dwindle_node *sib = xn->parent->child[xn->parent->child[0] == xn];
	CHECK(sib->item == run->c0 || sib->item == run->c1);
	struct tp_client *cs = sib->item;
	tp_focus(&run->server, cs);
	tp_cursor_warp(run->server.cursor, &run->pointer.base,
		cs->geom.x + 1.0, cs->geom.y + 1.0);
	iht_emit_motion(&run->server, &run->pointer, 0, 0, 140);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 141);
	iht_emit_button(&run->server, &run->pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 142);
	CHECK(run->server.grab.mode == TP_GRAB_RESIZE && run->server.grab.tiled &&
		run->server.grab.client == cs);
	CHECK(run->server.grab.drag.u.dwindle.h_node == xn->parent ||
		run->server.grab.drag.u.dwindle.v_node == xn->parent);
	destroy_window(&run->client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	w0_before = run->c0->geom.w;
	iht_emit_motion(&run->server, &run->pointer, 60.0, 0.0, 143);
	iht_emit_motion(&run->server, &run->pointer, 60.0, 0.0, 144);
	tp_server_dispatch(&run->server, 0);
	CHECK(run->server.grab.mode == TP_GRAB_RESIZE && run->server.grab.tiled);
	CHECK(run->c0->geom.w != w0_before);
	iht_emit_button(&run->server, &run->pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 145);
	iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 146);
	CHECK(run->server.grab.mode == TP_GRAB_NONE);

	/* A new window splits the focused window, not the last leaf (R1
	 * finding 12). In [run->c0 | run->c1], focus run->c0 and open a window: its sibling
	 * must be run->c0. Before 0.1.11 it split run->c1. */
	tp_focus(&run->server, run->c0);
	CHECK(tp_focused(&run->server) == run->c0);
	configure_window(&run->client, &run->client.windows[2], "split-focused");
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	struct tp_client *cn = tp_focused(&run->server);
	CHECK(cn && cn != run->c0 && cn != run->c1 && !cn->floating && cn->mon);
	if (!cn || !cn->mon) return false;
	struct tp_dwindle_node *nn =
		tp_dwindle_find(&tp_monitor_layout(cn->mon)->dwindle, cn);
	CHECK(nn && nn->parent);
	if (!nn || !nn->parent) return false;
	CHECK(nn->parent->child[nn->parent->child[0] == nn]->item == run->c0);
	destroy_window(&run->client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);

	/* Fullscreen across map and remap (R1 finding 4). A window that asks
	 * for fullscreen before its first commit maps fullscreen. Unmapped
	 * (null buffer) and mapped again without the request, it is tiled,
	 * not left marked fullscreen. Before 0.1.12 it mapped tiled, and the
	 * remapped window kept the stale fullscreen flag. */
	configure_window_full(&run->client, &run->client.windows[2], "tam-pane-test",
		"starts-fullscreen", true);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	struct tp_client *cf = tp_focused(&run->server);
	CHECK(cf && cf != run->c0 && cf != run->c1 && cf->mon);
	if (!cf || !cf->mon) return false;
	CHECK(cf->fullscreen);
	CHECK(tp_client_on_layer(cf, TP_LAYER_FULLSCREEN));
	CHECK(cf->geom.x == cf->mon->area.x && cf->geom.y == cf->mon->area.y &&
		cf->geom.w == cf->mon->area.w && cf->geom.h == cf->mon->area.h);
	CHECK(!tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf));

	/* Ask again while mapped (a no-op once the first half works), so the
	 * remap below starts from a fullscreen window either way. */
	ih_client_toplevel_set_fullscreen(run->client.windows[2].toplevel, NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(cf->fullscreen);

	ih_client_surface_attach(run->client.windows[2].surface, NULL, 0, 0);
	ih_client_surface_commit(run->client.windows[2].surface);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);
	CHECK(!cf->fullscreen);
	run->client.windows[2].configured = false;
	ih_client_toplevel_unset_fullscreen(run->client.windows[2].toplevel);
	ih_client_surface_commit(run->client.windows[2].surface);
	for (unsigned int i = 0; i < 1000 && tp_list_length(&run->server.clients) < 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 3);
	CHECK(cf->mapped && !cf->fullscreen && !cf->floating);
	CHECK(tp_client_on_layer(cf, TP_LAYER_TILE));
	CHECK(tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf) != NULL);
	destroy_window(&run->client.windows[2]);
	for (unsigned int i = 0; i < 100 && tp_list_length(&run->server.clients) == 3; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_list_length(&run->server.clients) == 2);

	/* A menu near the screen edge stays on the monitor (R1 finding 5). On
	 * the right-hand window run->c1, open a popup that the positioner would put
	 * past the monitor's right edge, with slide and flip allowed as GTK
	 * and Qt do. Before 0.1.13 the compositor never unconstrained it. */
	/* Clients iterate newest-first, so run->c1 owns windows[0]. */
	struct test_window *w1 = &run->client.windows[0];
	CHECK(w1 != NULL && run->c1->mon && run->c1->geom.x > run->c0->geom.x);
	if (!w1 || !run->c1->mon) return false;
	struct tp_rect u1 = run->c1->mon->usable;
	/* The popup's surface-local origin in layout coordinates. */
	int32_t ox = run->c1->geom.x - tp_wire_window_current(run->c1->wire_window)->geometry.x;
	int32_t oy = run->c1->geom.y - tp_wire_window_current(run->c1->wire_window)->geometry.y;
	int32_t pw = u1.x + u1.w - ox + 100;
	CHECK(pw < u1.w);
	struct test_popup edge = { .client = &run->client };
	ih_client_create_popup_ex(&run->client, &edge, w1->xdg_surface, NULL,
		pw, 60, 0, 0, 1, 1, IH_POS_ANCHOR_BOTTOM_RIGHT,
		IH_POS_GRAVITY_BOTTOM_RIGHT,
		IH_POS_CONSTRAINT_SLIDE_X | IH_POS_CONSTRAINT_FLIP_X |
			IH_POS_CONSTRAINT_SLIDE_Y | IH_POS_CONSTRAINT_FLIP_Y);
	for (unsigned int i = 0; i < 200 && !edge.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(edge.configured);
	CHECK(edge.w == pw && edge.h == 60);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	CHECK(oy + edge.y >= u1.y && oy + edge.y + edge.h <= u1.y + u1.h);

	/* A popup moved after it is mapped stays on the monitor too (B7).
	 * GTK 4 repositions popovers once it knows their size. Shrink the
	 * popup to one that fits, then reposition it to the too-wide one.
	 * Before 0.1.15 the reposition was configured unconstrained. */
	ih_client_popup_reposition(&edge, 40, 60,
		IH_POS_ANCHOR_BOTTOM_RIGHT, IH_POS_GRAVITY_BOTTOM_RIGHT, 0, 1);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 1; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(edge.repositioned == 1 && edge.w == 40);
	ih_client_popup_reposition(&edge, pw, 60,
		IH_POS_ANCHOR_BOTTOM_RIGHT, IH_POS_GRAVITY_BOTTOM_RIGHT,
		IH_POS_CONSTRAINT_SLIDE_X | IH_POS_CONSTRAINT_FLIP_X |
			IH_POS_CONSTRAINT_SLIDE_Y | IH_POS_CONSTRAINT_FLIP_Y, 2);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 2; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(edge.repositioned == 2 && edge.w == pw);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	native_popup_destroy(&edge);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	return true;
}
