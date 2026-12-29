/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* A bar as wide as its display, with real content on it. */
static void bar_open(struct test_client *client, struct tp_server *s,
	struct test_layer *bar, struct wl_output *output, struct tp_monitor *m,
	uint32_t edge) {
	create_layer_on(client, bar, output, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		edge | IH_LAYER_ANCHOR_LEFT | IH_LAYER_ANCHOR_RIGHT, 0, 30, 30,
		IH_LAYER_KB_NONE);
	for (int i = 0; i < 200 && !bar->configured; i++)
		assert(iht_client_roundtrip(client, s));
	CHECK((int)bar->width == m->area.w);
	ih_client_surface_attach(bar->surface,
		create_sized_buffer(client, (int)bar->width, 30), 0, 0);
	ih_client_surface_commit(bar->surface);
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(client, s));
}

void iht_rounds(struct test_client *client, struct tp_server *s) {
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(client, s));
}

/* A panel as another program than the bar's opens it: it takes the keyboard,
 * then asks only on demand. */
static void panel_open(struct test_client *client, struct tp_server *s,
	struct test_layer *panel, uint32_t keyboard) {
	create_layer_on(client, panel, client->outputs[0], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		IH_LAYER_ANCHOR_TOP | IH_LAYER_ANCHOR_LEFT, 50, 40, 0, keyboard);
	for (int i = 0; i < 200 && !panel->configured; i++)
		assert(iht_client_roundtrip(client, s));
	ih_client_surface_attach(panel->surface, create_sized_buffer(client, 50, 40), 0, 0);
	ih_client_surface_damage(panel->surface, 0, 0, 50, 40);
	ih_client_surface_commit(panel->surface);
	iht_rounds(client, s);
	if (keyboard != IH_LAYER_KB_EXCLUSIVE)
		return;
	CHECK(client->keyboard_focus == panel->surface);
	ih_client_layer_set_keyboard(panel->layer_surface, IH_LAYER_KB_ON_DEMAND);
	ih_client_surface_commit(panel->surface);
	iht_rounds(client, s);
	CHECK(client->keyboard_focus == panel->surface);
}

static void press_at(struct test_client *client, struct tp_server *s,
	struct tp_hw_pointer *pointer, double x, double y) {
	iht_emit_motion(s, pointer, x - s->cursor->x, y - s->cursor->y, 70);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 71);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 72);
	iht_rounds(client, s);
}

int iht_test_panel_keyboard(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(iht_client_roundtrip(&client, s));
	struct tp_monitor *m = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(m->output->backend, 640, 480);
	struct tp_monitor *empty = extra ? extra->data : NULL;
	assert(empty);
	iht_rounds(&client, s);
	CHECK(create_shm_buffer(&client) == 0);
	struct test_window first, second;
	configure_window_app(&client, &first, "panel.first", "First");
	configure_window_app(&client, &second, "panel.second", "Second");
	first.buffer = create_sized_buffer(&client, 96, 72);
	second.buffer = create_sized_buffer(&client, 96, 72);
	iht_rounds(&client, s);
	iht_rounds(&client, s);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!strcmp(tp_client_app_id(c), "panel.first"))
			a = c;
		else
			b = c;
	}
	assert(a && b);
	s->settings.focus_follows_mouse = true;
	struct test_layer bar, panel;
	bar_open(&client, s, &bar, client.outputs[0], m, IH_LAYER_ANCHOR_BOTTOM);
	tp_focus(s, b);
	iht_rounds(&client, s);
	CHECK(client.keyboard_focus == second.surface);

	/* A layer that only ever asks on demand does not take the keyboard. */
	panel_open(&client, s, &panel, IH_LAYER_KB_ON_DEMAND);
	CHECK(client.keyboard_focus == second.surface);
	destroy_layer(&panel);
	iht_rounds(&client, s);

	/* The pointer passing over the other window leaves the panel its keys. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	/* Inside the windows' small buffers and clear of the panel. */
	const double ax = a->geom.x + 60, ay = a->geom.y + 60;
	iht_emit_motion(s, pointer, ax - s->cursor->x, ay - s->cursor->y, 69);
	iht_rounds(&client, s);
	CHECK(client.keyboard_focus == panel.surface && tp_focused(s) == b);
	/* So does a press on the bar, which belongs to another program. */
	press_at(&client, s, pointer, m->area.x + 5, m->area.y + m->area.h - 5);
	CHECK(client.keyboard_focus == panel.surface);
	/* So does a press on the panel, which reaches it and not the window. */
	CHECK(tp_rect_intersection(&(struct tp_rect){0}, &a->geom,
		&(struct tp_rect){m->area.x, m->area.y, 50, 40}));
	tp_focus(s, b);
	destroy_layer(&panel);
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	unsigned buttons = client.pointer_buttons;
	press_at(&client, s, pointer, m->area.x + 25, m->area.y + 20);
	CHECK(client.keyboard_focus == panel.surface && tp_focused(s) == b);
	CHECK(client.pointer_buttons == buttons + 2);
	/* A press on the window takes them and does nothing else. */
	buttons = client.pointer_buttons;
	press_at(&client, s, pointer, ax, ay);
	CHECK(client.keyboard_focus == first.surface && tp_focused(s) == a);
	CHECK(client.pointer_buttons == buttons);
	/* The next one reaches the window. */
	press_at(&client, s, pointer, ax, ay);
	CHECK(client.pointer_buttons == buttons + 2);
	/* The panel has let go: focus follows the pointer again. */
	iht_emit_motion(s, pointer, b->geom.x + 60 - s->cursor->x,
		b->geom.y + 60 - s->cursor->y, 73);
	iht_rounds(&client, s);
	CHECK(client.keyboard_focus == second.surface);
	destroy_layer(&panel);
	iht_rounds(&client, s);

	/* A press on the empty desktop only lets the panel go. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	iht_watch_desktop_clicks(s);
	press_at(&client, s, pointer, empty->area.x + 20, empty->area.y + 20);
	CHECK(client.keyboard_focus == second.surface);
	CHECK(!iht_has_hook_event("desktop-click"));
	press_at(&client, s, pointer, empty->area.x + 20, empty->area.y + 20);
	CHECK(iht_has_hook_event("desktop-click"));
	destroy_layer(&panel);
	iht_rounds(&client, s);

	/* A command that focuses a window takes the keyboard too. */
	tp_focus(s, b);
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	tp_focus(s, a);
	iht_rounds(&client, s);
	CHECK(client.keyboard_focus == first.surface);
	destroy_layer(&panel);

	/* Closing the panel gives the keyboard back. */
	panel_open(&client, s, &panel, IH_LAYER_KB_EXCLUSIVE);
	destroy_layer(&panel);
	iht_rounds(&client, s);
	CHECK(client.keyboard_focus == first.surface);

	destroy_layer(&bar);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_panel_keyboard");
}

static void composer_point(struct test_client *client, struct tp_server *s,
	struct tp_hw_pointer *pointer, double x, double y) {
	iht_emit_motion(s, pointer, x - s->cursor->x, y - s->cursor->y, 80);
	iht_rounds(client, s);
}

/* The composer stays open while the mouse moves (B59), PrtSc photographs it,
 * and its text is drawn at the display's own pixel size (B60). */
int iht_test_composer(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(iht_client_roundtrip(&client, s));
	struct tp_monitor *m = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(m->output->backend, 1600, 900);
	struct tp_monitor *scaled = extra ? extra->data : NULL;
	assert(scaled);
	CHECK(tp_monitor_set_scale(s, extra->name, 1.25f));
	iht_rounds(&client, s);
	CHECK(create_shm_buffer(&client) == 0);
	const char binds[] =
		"tp.config{ focus_follows_mouse = true }\n"
		"tp.bind('Print', function() tp.spawn('picture') end, { desc = 'Picture' })\n"
		"tp.bind('Meta+Print', function() tp.spawn('color') end)\n";
	CHECK(tp_lua_exec_string(s->lua, binds, sizeof(binds) - 1, "composer-binds",
		100000, 100, &s->settings, &s->settings, NULL, 0));
	tp_lua_set_spawn_fn(s->lua, iht_record_hook_spawn);
	struct test_window first, second;
	configure_window_app(&client, &first, "composer.first", "First");
	configure_window_app(&client, &second, "composer.second", "Second");
	first.buffer = create_sized_buffer(&client, 600, 600);
	second.buffer = create_sized_buffer(&client, 600, 600);
	iht_rounds(&client, s);
	iht_rounds(&client, s);
	struct tp_client *a = NULL, *b = NULL, *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!strcmp(tp_client_app_id(c), "composer.first"))
			a = c;
		else
			b = c;
	}
	assert(a && b);
	/* The panel is in the middle of the display, over both windows. */
	const double ux = m->area.x + m->area.w / 2 + 60, uy = m->area.y + m->area.h / 2;
	CHECK(tp_rect_contains(b->geom, ux, uy));
	const struct { double x, y; const char *what; } moves[] = {
		{ux + 1, uy, "under the panel"},
		{a->geom.x + 20, a->geom.y + 20, "into another window"},
		{scaled->area.x + 50, scaled->area.y + 50, "onto another display"},
	};
	for (int prtsc = 0; prtsc < 2; prtsc++) {
		for (size_t i = 0; i < sizeof(moves) / sizeof(moves[0]); i++) {
			composer_point(&client, s, pointer, ux, uy);
			CHECK(tp_focused(s) == b && s->selmon == m);
			iht_hook_event_count = 0;
			iht_tap_key(keyboard, KEY_CAPSLOCK);
			CHECK(tp_chord_is_composing(&s->chord));
			if (prtsc)
				iht_tap_key(keyboard, KEY_SYSRQ);
			CHECK(iht_hook_event_count == prtsc);
			composer_point(&client, s, pointer, moves[i].x, moves[i].y);
			bool open = s->chord.mode == TP_CHORD_PLURIPOTENT &&
				tp_focused(s) == b && s->selmon == m;
			CHECK(open);
			if (!open)
				fprintf(stderr, "composer: mouse moved %s, PrtSc %d: %s\n",
					moves[i].what, prtsc, tp_chord_mode_name(s->chord.mode));
			/* The chord still runs on the window that had the keyboard. */
			if (tp_chord_is_composing(&s->chord))
				iht_tap_key(keyboard, KEY_CAPSLOCK);
			CHECK(s->chord.mode == TP_CHORD_IDLE);
		}
	}
	/* Closed again: focus follows the next move. */
	composer_point(&client, s, pointer, a->geom.x + 21, a->geom.y + 20);
	CHECK(tp_focused(s) == a);

	/* A press on another window still closes it. */
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	composer_point(&client, s, pointer, b->geom.x + b->geom.w - 60, b->geom.y + 30);
	CHECK(tp_chord_is_composing(&s->chord));
	press_at(&client, s, pointer, b->geom.x + 500, b->geom.y + 30);
	CHECK(s->chord.mode == TP_CHORD_IDLE && tp_focused(s) == b);

	/* PrtSc acts at once in every state and leaves the state alone. */
	iht_hook_event_count = 0;
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	iht_tap_key(keyboard, KEY_DOWN);
	iht_tap_key(keyboard, KEY_P);
	iht_tap_key(keyboard, KEY_SYSRQ);
	CHECK(iht_hook_event_count == 1 && iht_has_hook_event("picture"));
	CHECK(s->chord.mode == TP_CHORD_BUILDING && !strcmp(s->chord.filter, "p"));
	iht_tap_key(keyboard, KEY_BACKSPACE);
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	CHECK(s->chord.mode == TP_CHORD_IDLE && iht_hook_event_count == 1);
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	iht_tap_key(keyboard, KEY_ENTER);
	iht_tap_key(keyboard, KEY_SYSRQ);
	CHECK(s->chord.mode == TP_CHORD_SEQUENCE && iht_hook_event_count == 2);
	iht_tap_key(keyboard, KEY_ESC);
	CHECK(s->chord.mode == TP_CHORD_IDLE);
	/* With a modifier it is a chord to confirm, as before. */
	iht_hook_event_count = 0;
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	iht_tap_key(keyboard, KEY_LEFTMETA);
	iht_tap_key(keyboard, KEY_SYSRQ);
	CHECK(iht_hook_event_count == 0 && s->chord.sym == TAM_KEYSYM_Print);
	iht_tap_key(keyboard, KEY_CAPSLOCK);
	CHECK(iht_hook_event_count == 1 && iht_has_hook_event("color"));

	/* The frozen screen the picker works on shows the composer once; the live
	 * one waits under it, and the keys go to the picker. */
	for (int d = 0; d < 2; d++) {
		struct tp_monitor *on = d ? scaled : m;
		if (d) {
			composer_point(&client, s, pointer, on->area.x + 50, on->area.y + 50);
			CHECK(s->selmon == on);
		} else {
			tp_focus(s, b);
		}
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		iht_tap_key(keyboard, KEY_LEFTSHIFT);
		iht_rounds(&client, s);
		struct tp_rect box;
		CHECK(tp_chord_overlay_box(s, &box));
		CHECK(tp_rect_contains(on->area, box.x, box.y));
		/* Its corners are on whole pixels of the display. */
		double px = (box.x - on->area.x) * (double)on->output->scale;
		double py = (box.y - on->area.y) * (double)on->output->scale;
		CHECK(fabs(px - round(px)) < 0.01 && fabs(py - round(py)) < 0.01);
		uint8_t live[3], still[3];
		CHECK(tp_capture_sample_pixel(s, box.x + box.w / 2, box.y, live, NULL, 0));
		CHECK(live[0] == 0x56 && live[1] == 0xB6 && live[2] == 0xC2);
		CHECK(tp_capture_freeze(s));
		CHECK(!tp_chord_overlay_box(s, NULL));
		CHECK(tp_capture_sample_pixel(s, box.x + box.w / 2, box.y, still, NULL, 0));
		CHECK(!memcmp(live, still, 3));
		if (!d) {
			struct test_layer picker;
			panel_open(&client, s, &picker, IH_LAYER_KB_EXCLUSIVE);
			CHECK(client.keyboard_focus == picker.surface);
			client.key_events = 0;
			iht_send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_PRESSED, 81);
			iht_rounds(&client, s);
			CHECK(client.key_events == 1 && client.keys[0] == KEY_ESC);
			/* The picker ends on the press; the release still arrives. */
			tp_capture_unfreeze(s);
			iht_send_key(keyboard, KEY_ESC, WL_KEYBOARD_KEY_STATE_RELEASED, 82);
			iht_rounds(&client, s);
			CHECK(client.key_events == 2);
			destroy_layer(&picker);
			iht_rounds(&client, s);
		} else {
			tp_capture_unfreeze(s);
		}
		struct tp_rect again;
		CHECK(tp_chord_overlay_box(s, &again) && !memcmp(&box, &again, sizeof(box)));
		CHECK(s->chord.mode == TP_CHORD_BUILDING && s->chord.mods == TP_MOD_SHIFT);
		iht_tap_key(keyboard, KEY_CAPSLOCK);
		CHECK(s->chord.mode == TP_CHORD_IDLE && !tp_chord_overlay_box(s, NULL));
	}
	destroy_window(&first);
	destroy_window(&second);
	iht_rounds(&client, s);
	ih_client_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	puts("headless: the composer stays open and can be photographed");
	CHECK_DONE("test_composer");
}

/* Where the bar is drawn, which during a drag is not where it rests. The
 * outline is in front of it, so look without the outline. */
static int bar_drawn_y(struct tp_server *s, struct tp_monitor *m) {
	struct tp_native_bar bar;
	double x = s->cursor->x, y = s->cursor->y;
	int found = -1;
	enum tp_grab_mode mode = s->grab.mode;
	s->grab.mode = TP_GRAB_NONE;
	if (s->grab.drop_preview)
		tp_scene_node_set_enabled(s->grab.drop_preview, false);
	for (int at = m->area.y; at < m->area.y + m->area.h && found < 0; at++) {
		s->cursor->x = m->area.x + 5;
		s->cursor->y = at + 0.5;
		if (tp_native_bar_at(s, &bar) && bar.monitor == m)
			found = at - m->area.y;
	}
	s->grab.mode = mode;
	if (s->grab.drop_preview)
		tp_scene_node_set_enabled(s->grab.drop_preview, true);
	s->cursor->x = x;
	s->cursor->y = y;
	return found;
}

static void bar_point(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_monitor *m, double y) {
	double to = m->area.y + y;
	iht_emit_motion(s, pointer, m->area.x + 40 - s->cursor->x, to - s->cursor->y, 60);
}

static int bar_moves(struct test_client *client, struct tp_server *s) {
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(client, s));
	return iht_hook_event_count;
}

int iht_test_bar_drag(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	assert(ih_client_connect_native_socket(&client, s->socket));
	assert(iht_client_roundtrip(&client, s));
	struct tp_monitor *one = s->selmon;
	struct tp_hw_output *extra = tp_headless_add_output(one->output->backend, 1280, 960);
	struct tp_monitor *two = extra ? extra->data : NULL;
	assert(two);
	CHECK(tp_monitor_set_scale(s, two->output->name, 1.25f));
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(&client, s));
	CHECK(create_shm_buffer(&client) == 0);

	char config[PATH_MAX];
	snprintf(config, sizeof(config), "%s/bar-drag.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *file = fopen(config, "wb");
	assert(file);
	fputs("tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.mouse_bind('Meta+mouse:273', tp.dsp.mouse_move('start-menu'))\n"
		"tp.on('layer.move', function(ev)\n"
		"  tp.spawn(ev.name .. ' ' .. ev.monitor .. ' ' .. ev.edge)\n"
		"end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(s->lua, config, true, &s->settings, &s->settings));
	unlink(config);
	tp_lua_set_spawn_fn(s->lua, iht_record_hook_spawn);

	struct test_layer bar, other;
	bar_open(&client, s, &bar, client.outputs[0], one, IH_LAYER_ANCHOR_TOP);
	bar_open(&client, s, &other, client.outputs[1], two, IH_LAYER_ANCHOR_BOTTOM);
	const int h1 = one->area.h, h2 = two->area.h;
	CHECK(bar_drawn_y(s, one) == 0 && bar_drawn_y(s, two) == h2 - 30);
	char expect[128];
	iht_hook_event_count = 0;

	/* A plain press belongs to the bar. */
	bar_point(s, pointer, one, 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 61);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 62);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 2);
	CHECK(client.pointer_focus == bar.surface);

	/* So does Meta with the right button. */
	iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 63);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 64);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 65);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 4);

	/* Meta and a click without a drag changes nothing. */
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 66);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 67);
	CHECK(s->grab.mode == TP_GRAB_NONE);
	CHECK(bar_moves(&client, s) == 0 && client.pointer_buttons == 4);

	/* Down: the bar follows, the windows' area waits, the bar is told once. */
	const struct tp_rect usable = one->usable;
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 68);
	for (int i = 0; i < 4; i++)
		assert(iht_client_roundtrip(&client, s));
	CHECK(!client.pointer_focus);
	bar_point(s, pointer, one, 60);
	CHECK(bar_drawn_y(s, one) == 50);
	CHECK(s->grab.drop_preview && s->grab.drop_preview_box.y == one->area.y);
	bar_point(s, pointer, one, h1 / 2 + 5);
	CHECK(bar_drawn_y(s, one) == h1 / 2 - 5);
	CHECK(s->grab.drop_preview_box.y == one->area.y + h1 - 30);
	CHECK(s->grab.drop_preview_box.h == 30);
	bar_point(s, pointer, one, h1 - 1);
	CHECK(bar_drawn_y(s, one) == h1 - 30);
	CHECK(!memcmp(&usable, &one->usable, sizeof(usable)));
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 69);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s bottom", one->output->name);
	CHECK(!strcmp(iht_hook_events[0], expect));
	/* This client ignores the event, so its bar is back where it was. */
	CHECK(bar_drawn_y(s, one) == 0 && !s->grab.drop_preview);

	/* Now let the client answer, as the dock does: one commit, one arrange. */
	ih_client_layer_set_anchor_size(bar.layer_surface, IH_LAYER_ANCHOR_BOTTOM |
		IH_LAYER_ANCHOR_LEFT | IH_LAYER_ANCHOR_RIGHT, 0, 30);
	ih_client_surface_commit(bar.surface);
	for (int i = 0; i < 8; i++)
		assert(iht_client_roundtrip(&client, s));
	CHECK(bar_drawn_y(s, one) == h1 - 30);
	CHECK(one->usable.y == one->area.y && one->usable.h == h1 - 30);

	/* Down and back again keeps the edge. */
	iht_hook_event_count = 0;
	bar_point(s, pointer, one, h1 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 70);
	bar_point(s, pointer, one, 20);
	bar_point(s, pointer, one, h1 - 60);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 71);
	CHECK(bar_moves(&client, s) == 0 && bar_drawn_y(s, one) == h1 - 30);

	/* Up, with other buttons ignored until the drag ends. */
	bar_point(s, pointer, one, h1 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 72);
	bar_point(s, pointer, one, 20);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 73);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 74);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 75);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s top", one->output->name);
	CHECK(!strcmp(iht_hook_events[0], expect));

	/* The scaled display: the pointer may wander onto the other display. */
	iht_hook_event_count = 0;
	bar_point(s, pointer, two, h2 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 76);
	CHECK(s->grab.bar_monitor == two);
	bar_point(s, pointer, two, 40);
	CHECK(bar_drawn_y(s, two) == 20);
	iht_emit_motion(s, pointer, one->area.x + 5 - s->cursor->x, 0, 77);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 78);
	CHECK(bar_moves(&client, s) == 1);
	snprintf(expect, sizeof(expect), "test-panel %s top", two->output->name);
	CHECK(!strcmp(iht_hook_events[0], expect));

	/* Mirror Mode: each display still has its own bar to drag. */
	iht_hook_event_count = 0;
	while (s->desktop_mode != TP_DESKTOP_MIRROR)
		CHECK(tp_desktop_cycle(s));
	CHECK(tp_mirror_active(s));
	bar_point(s, pointer, two, h2 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 79);
	bar_point(s, pointer, two, 40);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 80);
	CHECK(bar_moves(&client, s) == 1 && !strcmp(iht_hook_events[0], expect));

	/* A cancelled drag, as when the screen locks, puts the bar back. */
	iht_hook_event_count = 0;
	bar_point(s, pointer, two, h2 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 81);
	bar_point(s, pointer, two, 40);
	tp_pointer_cancel_grab(s, NULL);
	CHECK(s->grab.mode == TP_GRAB_NONE && bar_drawn_y(s, two) == h2 - 30);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 82);
	CHECK(bar_moves(&client, s) == 0);

	/* So does the bar closing, and the display going away. */
	bar_point(s, pointer, one, h1 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 83);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	bar_point(s, pointer, one, 40);
	destroy_layer(&bar);
	for (int i = 0; i < 4; i++)
		assert(iht_client_roundtrip(&client, s));
	CHECK(s->grab.mode == TP_GRAB_NONE && !s->grab.bar);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 84);
	bar_point(s, pointer, two, h2 - 10);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 85);
	bar_point(s, pointer, two, 40);
	CHECK(s->grab.mode == TP_GRAB_BAR);
	tp_hw_output_destroy(extra);
	for (int i = 0; i < 4; i++)
		assert(iht_client_roundtrip(&client, s));
	CHECK(s->grab.mode == TP_GRAB_NONE && !s->grab.bar);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 86);
	CHECK(bar_moves(&client, s) == 0);
	iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 87);

	destroy_layer(&other);
	ih_client_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(s, 0);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_bar_drag");
}
