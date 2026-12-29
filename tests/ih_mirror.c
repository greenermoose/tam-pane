/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* Mirror mode with several windows (B58). Every display must show the same
 * arrangement, and no window may be stretched. */
struct mirror_rig {
	struct tp_server *s;
	struct test_client tc;
	struct tp_monitor *mons[3];
	int displays;
	struct test_window win[4];
	struct tp_client *c[4];
};

static void mirror_settle(struct mirror_rig *r) {
	for (int i = 0; i < 20; i++)
		assert(iht_pump(&r->tc, r->s));
	tp_arrange_flush(r->s);
}

static struct tp_monitor *mirror_display(struct mirror_rig *r,
		struct tp_hw_backend *backend, int w, int h, float scale) {
	struct tp_hw_output *o = tp_headless_add_output(backend, w, h);
	assert(o && o->data);
	CHECK(tp_monitor_set_scale(r->s, o->name, scale));
	return o->data;
}

/* Windows a and b must relate to each other the same way on every display:
 * the same shape, and the same place at one even scale. Rounding may move an
 * edge by a pixel. */
static bool mirror_same(struct mirror_rig *r, const char *when) {
	bool same = true;
	const struct tp_client *base = r->c[0];
	struct tp_rect a0 = tp_presentation_geometry(base, r->mons[0]);
	for (int i = 0; i < r->displays; i++) {
		struct tp_monitor *m = r->mons[i];
		struct tp_rect a = tp_presentation_geometry(base, m);
		double scale = a0.w > 0 ? (double)a.w / a0.w : 0;
		double slack = 2.0 + 2.0 * scale;
		for (int w = 0; w < 4; w++) {
			struct tp_rect want = tp_presentation_geometry(r->c[w], r->mons[0]);
			struct tp_rect got = tp_presentation_geometry(r->c[w], m);
			bool ok = got.w > 0 && got.h > 0 &&
				fabs(got.w - want.w * scale) <= slack &&
				fabs(got.h - want.h * scale) <= slack &&
				fabs((got.x - a.x) - (want.x - a0.x) * scale) <= slack &&
				fabs((got.y - a.y) - (want.y - a0.y) * scale) <= slack;
			if (!ok) {
				fprintf(stderr, "mirror: %s: window %d is %dx%d+%d+%d on %s, "
					"%dx%d+%d+%d on %s\n", when, w, want.w, want.h, want.x,
					want.y, r->mons[0]->output->name, got.w, got.h, got.x,
					got.y, m->output->name);
				same = false;
			}
		}
	}
	return same;
}

static void mirror_rounds(struct mirror_rig *r, const char *displays) {
	struct tp_server *s = r->s;
	char when[96];
	struct tp_rect before[4];
	for (int w = 0; w < 4; w++)
		before[w] = r->c[w]->geom;
	while (s->desktop_mode != TP_DESKTOP_MIRROR)
		CHECK(tp_desktop_cycle(s));
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, on entering", displays);
	CHECK(mirror_same(r, when));
	for (int w = 0; w < 4; w++) {
		struct tp_rect now = tp_presentation_geometry(r->c[w], r->mons[0]);
		CHECK(memcmp(&now, &before[w], sizeof(now)) == 0);
	}

	/* Each command acts on one display and must show on all of them. */
	for (int i = 0; i < r->displays; i++) {
		struct tp_monitor *m = r->mons[i];
		tp_monitor_focus(s, m);
		mirror_settle(r);
		snprintf(when, sizeof(when), "%s, focus on %s", displays, m->output->name);
		CHECK(mirror_same(r, when));
		CHECK(tp_layout_resize(tp_monitor_layout(m), r->c[0], TP_DIR_RIGHT,
			i % 2 ? -90 : 120));
		tp_arrange(m);
		mirror_settle(r);
		snprintf(when, sizeof(when), "%s, resize on %s", displays, m->output->name);
		CHECK(mirror_same(r, when));
		for (int k = 1; k <= TP_LAYOUT_COUNT; k++) {
			tp_layout_cycle(tp_monitor_layout(m), 1);
			tp_arrange(m);
			mirror_settle(r);
			enum tp_layout_kind kind = tp_monitor_layout(m)->kind;
			for (int j = 0; j < r->displays; j++)
				CHECK(tp_monitor_layout(r->mons[j])->kind == kind);
			/* Scroller and monocle hide windows, which have no box. */
			if (kind == TP_LAYOUT_SCROLLER || kind == TP_LAYOUT_MONOCLE)
				continue;
			snprintf(when, sizeof(when), "%s, %s on %s", displays,
				tp_layout_kind_name(kind), m->output->name);
			CHECK(mirror_same(r, when));
		}
	}

	/* Moving a window to a display that already shows it changes nothing. */
	struct tp_rect placed = tp_presentation_geometry(r->c[1], r->mons[0]);
	tp_client_set_monitor(r->c[1], r->mons[r->displays - 1], true);
	mirror_settle(r);
	CHECK(r->c[1]->mon == r->mons[r->displays - 1]);
	struct tp_rect after = tp_presentation_geometry(r->c[1], r->mons[0]);
	CHECK(memcmp(&after, &placed, sizeof(after)) == 0);

	tp_client_set_floating(r->c[2], true);
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, floating", displays);
	CHECK(mirror_same(r, when));
	tp_client_set_floating(r->c[2], false);
	mirror_settle(r);
	snprintf(when, sizeof(when), "%s, tiled again", displays);
	CHECK(mirror_same(r, when));
}

/* Hold Meta and drag on display m with the pointer. */
static void mirror_drag(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, uint32_t button, double x, double y,
		double dx, double dy) {
	struct tp_server *s = r->s;
	CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	iht_emit_motion(s, pointer, 0, 0, 300);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 301);
	iht_emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_PRESSED, 302);
	CHECK(s->grab.mode != TP_GRAB_NONE);
	iht_emit_motion(s, pointer, dx / 2, dy / 2, 303);
	iht_emit_motion(s, pointer, dx / 2, dy / 2, 304);
	mirror_settle(r);
	iht_emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_RELEASED, 305);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 306);
	mirror_settle(r);
}

/* Drags on a display that does not lead must land where the pointer is. */
static void mirror_drags(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct tp_monitor *m = r->mons[1];
	while (tp_monitor_layout(m)->kind != TP_LAYOUT_DWINDLE)
		tp_layout_cycle(tp_monitor_layout(m), 1);
	tp_arrange(m);
	mirror_settle(r);
	struct tp_client *moved = r->c[0], *target = NULL;
	struct tp_rect from = tp_presentation_geometry(moved, m), to = {0};
	/* A target that is not the moved window's sibling is split in two. */
	for (int w = 1; w < 4; w++) {
		struct tp_rect b = tp_presentation_geometry(r->c[w], m);
		if (b.x != from.x && b.y != from.y) {
			target = r->c[w];
			to = b;
		}
	}
	CHECK(target != NULL);
	if (!target)
		return;
	/* The windows draw only the top left part of their tiles. */
	double x = from.x + 40, y = from.y + 40;
	double px = to.x + to.w - 12.0, py = to.y + to.h - 12.0;
	mirror_drag(r, kb, pointer, BTN_LEFT, x, y, px - x, py - y);
	CHECK(mirror_same(r, "drop on the second display"));
	CHECK(tp_rect_contains(tp_presentation_geometry(moved, m), px, py));

	/* An edge follows the pointer, though the lead has another scale. */
	struct tp_dwindle_node *node = tp_dwindle_find(
		&tp_monitor_layout(m)->dwindle, moved);
	CHECK(node && node->parent);
	if (!node || !node->parent)
		return;
	bool across = node->parent->split_h;
	struct tp_rect was = tp_presentation_geometry(moved, m);
	mirror_drag(r, kb, pointer, BTN_RIGHT, was.x + 40, was.y + 40,
		across ? 60 : 0, across ? 0 : 60);
	struct tp_rect now = tp_presentation_geometry(moved, m);
	int moved_by = across ? abs(now.w - was.w) : abs(now.h - was.h);
	CHECK(moved_by >= 57 && moved_by <= 63);
	CHECK(mirror_same(r, "resize drag on the second display"));
}

/* A fullscreen copy keeps its shape, and black covers the rest. */
static void mirror_fullscreen(struct mirror_rig *r, struct tp_monitor *odd) {
	struct tp_client *c = r->c[0];
	uint8_t rgb[3] = {0};
	/* A floating window lies where the upper strip will be. */
	tp_client_set_floating(r->c[2], true);
	tp_client_set_monitor(r->c[2], odd, true);
	tp_client_move_exact(r->c[2], 0, 0);
	tp_monitor_focus(r->s, r->mons[0]);
	tp_focus(r->s, c);
	mirror_settle(r);
	int x = odd->area.x + 60, y = odd->area.y + 40;
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
	tp_client_set_fullscreen(c, true);
	mirror_settle(r);
	CHECK(c->mon == r->mons[0]);
	struct tp_rect box = tp_presentation_geometry(c, odd), area = odd->area;
	CHECK(box.w == area.w && box.h < area.h);
	CHECK(fabs((double)box.w / box.h - (double)c->mon->area.w / c->mon->area.h) < 0.01);
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] < 8 && rgb[1] < 8 && rgb[2] < 8);
	tp_client_set_fullscreen(c, false);
	mirror_settle(r);
	CHECK(tp_capture_sample_pixel(r->s, x, y, rgb, NULL, 0));
	CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
	tp_client_set_floating(r->c[2], false);
	mirror_settle(r);
}

int iht_test_mirror_mode(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct mirror_rig r = { .s = s, .tc = { .shm_fd = -1 } };
	assert(ih_client_connect(&r.tc, s->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&r.tc); i++)
		assert(iht_pump(&r.tc, s));
	assert(ih_globals_ready(&r.tc) && create_shm_buffer(&r.tc) >= 0);

	/* The sizes and scales of the displays on bosgame. */
	struct tp_hw_output *first = s->selmon->output;
	struct tp_hw_backend *backend = first->backend;
	r.mons[0] = mirror_display(&r, backend, 1920, 1080, 1.25f);
	r.mons[1] = mirror_display(&r, backend, 2560, 1440, 1.25f);
	r.displays = 2;
	tp_hw_output_destroy(first);
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	struct wp_viewport *viewports[4];
	for (int i = 0; i < 4; i++) {
		char title[] = "mirror-0";
		title[7] = (char)('0' + i);
		struct tp_client *before = tp_focused(s);
		configure_window(&r.tc, &r.win[i], title);
		viewports[i] = ih_client_get_viewport(&r.tc, r.win[i].surface);
		ih_client_viewport_set_destination(viewports[i], 600, 400);
		for (int j = 0; j < 1000 && tp_focused(s) == before; j++)
			assert(iht_pump(&r.tc, s));
		r.c[i] = tp_focused(s);
		assert(r.c[i] && r.c[i] != before);
		mirror_settle(&r);
		/* Open the last window beside the first, so that adding them again
		 * in order would give another arrangement. */
		if (i == 2)
			tp_focus(s, r.c[0]);
	}
	mirror_rounds(&r, "two displays");
	while (s->desktop_mode != TP_DESKTOP_TUPLE)
		CHECK(tp_desktop_cycle(s));
	r.mons[2] = mirror_display(&r, backend, 1920, 1080, 1.0f);
	r.displays = 3;
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	for (int w = 0; w < 4; w++)
		CHECK(r.c[w]->mon == r.mons[0]);
	mirror_rounds(&r, "three displays");
	mirror_drags(&r, kb, pointer);

	/* One of the displays has another shape. */
	struct tp_hw_output *gone = r.mons[2]->output;
	tp_monitor_focus(s, r.mons[0]);
	r.mons[2] = mirror_display(&r, backend, 800, 640, 1.0f);
	tp_hw_output_destroy(gone);
	mirror_settle(&r);
	CHECK(mirror_same(&r, "a display of another shape"));
	tp_focus(s, r.c[0]);
	mirror_settle(&r);
	mirror_fullscreen(&r, r.mons[2]);

	/* The arrangement outlives the display it was made on. */
	gone = r.mons[0]->output;
	r.mons[0] = r.mons[1];
	r.mons[1] = r.mons[2];
	r.displays = 2;
	tp_hw_output_destroy(gone);
	mirror_settle(&r);
	CHECK(mirror_same(&r, "after losing a display"));

	for (int i = 0; i < 4; i++) {
		ih_client_viewport_destroy(viewports[i]);
		destroy_window(&r.win[i]);
	}
	CHECK(iht_client_roundtrip(&r.tc, s));
	CHECK(tp_list_empty(&s->clients) && tp_list_empty(&s->presentations));
	ih_client_display_disconnect(&r.tc);
	munmap(r.tc.shm_data, 16);
	close(r.tc.shm_fd);
	puts("headless: Mirror mode shows one arrangement on every display");
	CHECK_DONE("test_mirror_mode");
}

/* Meta+left drag window c to x,y and release it there. The window must land
 * exactly where the indicator was (B61). */
static bool drop_lands(struct mirror_rig *r, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, struct tp_client *c, double x, double y) {
	struct tp_server *s = r->s;
	struct tp_rect from = tp_presentation_geometry(c, c->mon);
	const char *home = c->mon->output->name;
	assert(tp_cursor_warp(s->cursor, &pointer->base, from.x + 40, from.y + 40));
	iht_emit_motion(s, pointer, 0, 0, 400);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 401);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 402);
	bool began = s->grab.mode == TP_GRAB_MOVE && s->grab.client == c;
	assert(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	iht_emit_motion(s, pointer, 0, 0, 403);
	bool shown = s->grab.drop_preview != NULL;
	struct tp_rect want = s->grab.drop_preview_box;
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 404);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 405);
	mirror_settle(r);
	struct tp_rect got = tp_presentation_geometry(c, c->mon);
	if (began && (!shown || memcmp(&want, &got, sizeof(got)) == 0))
		return true;
	fprintf(stderr, "drop: %s to %.0f,%.0f on %s: began %d, shown at "
		"%dx%d+%d+%d, landed at %dx%d+%d+%d\n", home, x, y,
		c->mon->output->name, began, want.w, want.h, want.x, want.y,
		got.w, got.h, got.x, got.y);
	return false;
}

int iht_test_tiled_drop(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer) {
	struct mirror_rig r = { .s = s, .tc = { .shm_fd = -1 } };
	assert(ih_client_connect(&r.tc, s->socket));
	for (int i = 0; i < 1000 && !ih_globals_ready(&r.tc); i++)
		assert(iht_pump(&r.tc, s));
	assert(ih_globals_ready(&r.tc) && create_shm_buffer(&r.tc) >= 0);

	/* A desktop session listens for focus changes, and telling it about one
	 * arranges the windows at once. */
	char config[PATH_MAX];
	snprintf(config, sizeof(config), "%s/drop.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *file = fopen(config, "wb");
	assert(file);
	fputs("tp.mouse_bind('Meta+mouse:272', tp.dsp.mouse_move())\n"
		"tp.on('window.focus', function() end)\n", file);
	fclose(file);
	CHECK(tp_lua_load_file(s->lua, config, true, &s->settings, &s->settings));
	unlink(config);

	struct tp_hw_output *first = s->selmon->output;
	struct tp_hw_backend *backend = first->backend;
	r.mons[0] = mirror_display(&r, backend, 1920, 1080, 1.25f);
	r.mons[1] = mirror_display(&r, backend, 2560, 1440, 1.25f);
	r.displays = 2;
	tp_hw_output_destroy(first);
	tp_monitor_focus(s, r.mons[0]);
	mirror_settle(&r);
	struct wp_viewport *viewports[4];
	for (int i = 0; i < 4; i++) {
		char title[] = "drop-0";
		title[5] = (char)('0' + i);
		struct tp_client *before = tp_focused(s);
		configure_window(&r.tc, &r.win[i], title);
		viewports[i] = ih_client_get_viewport(&r.tc, r.win[i].surface);
		ih_client_viewport_set_destination(viewports[i], 120, 80);
		for (int j = 0; j < 1000 && tp_focused(s) == before; j++)
			assert(iht_pump(&r.tc, s));
		r.c[i] = tp_focused(s);
		assert(r.c[i] && r.c[i] != before);
		mirror_settle(&r);
		if (i != 1)
			continue;

		/* One window on each display, the second with a window that had the
		 * keyboard there. Drop the other on its left part, halfway down, as
		 * Fred did: it must land on the left. */
		tp_client_set_monitor(r.c[0], r.mons[1], true);
		mirror_settle(&r);
		struct tp_rect t = tp_presentation_geometry(r.c[0], r.mons[1]);
		CHECK(drop_lands(&r, kb, pointer, r.c[1], t.x + t.w * 0.25,
			t.y + t.h * 0.5));
		CHECK(r.c[1]->mon == r.mons[1] && r.c[1]->geom.x < r.c[0]->geom.x);
		tp_monitor_focus(s, r.mons[0]);
	}

	/* Then many drops, within a display and between the two. */
	uint32_t seed = 61;
	int across = 0, missed = 0;
	for (int i = 0; i < 300; i++) {
		uint32_t roll[4];
		for (int k = 0; k < 4; k++) {
			seed = seed * 1664525u + 1013904223u;
			roll[k] = seed >> 16;
		}
		struct tp_client *c = r.c[roll[0] % 4];
		struct tp_monitor *home = c->mon, *to = r.mons[roll[1] % 2];
		if (!drop_lands(&r, kb, pointer, c,
				to->usable.x + 1 + roll[2] % (uint32_t)(to->usable.w - 2),
				to->usable.y + 1 + roll[3] % (uint32_t)(to->usable.h - 2)))
			missed++;
		across += c->mon != home;
	}
	CHECK(missed == 0);
	CHECK(across > 50);

	for (int i = 0; i < 4; i++) {
		ih_client_viewport_destroy(viewports[i]);
		destroy_window(&r.win[i]);
	}
	CHECK(iht_client_roundtrip(&r.tc, s));
	CHECK(tp_list_empty(&s->clients));
	ih_client_display_disconnect(&r.tc);
	munmap(r.tc.shm_data, 16);
	close(r.tc.shm_fd);
	puts("headless: a dragged window lands where the indicator was");
	CHECK_DONE("test_tiled_drop");
}

bool iht_native_capture_fails(struct tp_server *server,
	struct test_client *capture) {
	struct test_screencopy_state shot = {0};
	void *frame = ih_client_screencopy_capture(capture, false, &shot);
	assert(iht_client_roundtrip(capture, server));
	struct wl_buffer *buffer = NULL;
	if (shot.buffer_done) {
		buffer = native_pixels(capture, shot.width, shot.height,
			shot.stride, shot.format, 0, NULL);
		ih_client_screencopy_copy(frame, buffer);
	}
	for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
		assert(iht_pump(capture, server));
	if (buffer)
		ih_client_buffer_destroy(buffer);
	ih_client_screencopy_destroy(frame);
	return shot.failed;
}

static uint32_t native_capture_pixel_with_cursor(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y, bool cursor) {
	struct test_screencopy_state shot = {0};
	void *frame = ih_client_screencopy_capture(capture, cursor, &shot);
	assert(iht_client_roundtrip(capture, server));
	assert(shot.buffer_done && x < shot.width && y < shot.height);
	bool bgr = ih_shm_format_is_bgr(shot.format);
	assert(bgr || shot.format == WL_SHM_FORMAT_XRGB8888 ||
		shot.format == WL_SHM_FORMAT_ARGB8888);
	uint32_t *pixels;
	struct wl_buffer *buffer = native_pixels(capture, shot.width, shot.height,
		shot.stride, shot.format, 0, &pixels);
	ih_client_screencopy_copy(frame, buffer);
	tp_hw_output_send_frame(server->selmon->output);
	for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
		assert(iht_pump(capture, server));
	assert(shot.ready);
	if (shot.flags & IH_SCREENCOPY_Y_INVERT)
		y = shot.height - y - 1;
	uint32_t pixel = pixels[y * (shot.stride / 4) + x] & 0xffffff;
	munmap(pixels, (size_t)shot.stride * shot.height);
	ih_client_buffer_destroy(buffer);
	ih_client_screencopy_destroy(frame);
	return bgr ? ((pixel & 0xff) << 16) | (pixel & 0xff00) | (pixel >> 16) : pixel;
}

uint32_t iht_native_capture_pixel(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y) {
	return native_capture_pixel_with_cursor(server, capture, x, y, false);
}


void iht_test_native_seat(struct tp_server *server, struct test_client *native,
	struct test_client *public, struct wl_surface *surface, struct wl_buffer *cursor_buffer,
	struct tp_hw_keyboard *keyboard, struct tp_hw_pointer *pointer) {
	CHECK(native->valid_keymap && native->keymaps == 1);
	tp_keyboards_apply_settings(server);
	assert(iht_client_roundtrip(native, server));
	CHECK(native->valid_keymap && native->keymaps == 2);
	struct tp_monitor *monitor = server->selmon;
	assert(tp_cursor_warp(server->cursor, &pointer->base, monitor->area.x + 8, monitor->area.y + 8));
	iht_emit_motion(server, pointer, 1, 1, 10);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(iht_client_roundtrip(native, server));
	assert(iht_client_roundtrip(public, server));
	CHECK(native->pointer_focus == surface && native->keyboard_focus == surface);
	CHECK(native->key_events == 2 && native->keys[0] == KEY_A);
	CHECK(public->key_events == 0 && public->pointer_buttons == 0);
	server->change_vt = iht_mock_change_vt;
	iht_last_vt = 0;
	iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 14);
	iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 15);
	iht_send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 16);
	iht_send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 17);
	iht_send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 18);
	iht_send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 19);
	server->change_vt = NULL;
	assert(iht_client_roundtrip(native, server));
	CHECK(iht_last_vt == 2 && native->key_events == 6);
	struct wl_surface *cursor = ih_client_create_surface(native);
	ih_client_pointer_set_cursor(native, native->pointer_enter_serial, cursor, 2, 2);
	native_set_buffer(cursor, cursor_buffer);
	assert(iht_client_roundtrip(native, server));
	struct tp_rect cursor_box;
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 7 && cursor_box.y == 7 && cursor_box.w == 16 && cursor_box.h == 16);
	CHECK(native_capture_pixel_with_cursor(server, public, 7, 7, true) == 0x0000ff);
	CHECK(native_capture_pixel_with_cursor(server, public, 6, 6, true) == 0xff0000);
	ih_client_surface_offset(cursor, 1, 0);
	ih_client_surface_commit(cursor);
	assert(iht_client_roundtrip(native, server));
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 8 && cursor_box.y == 7);
	ih_client_surface_destroy(cursor);
	assert(iht_client_roundtrip(native, server));
	struct tp_hw_pointer_axis_event axis = {
		.pointer = pointer, .time_msec = 14, .source = WL_POINTER_AXIS_SOURCE_WHEEL,
		.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL, .delta = 15, .delta_discrete = 120,
	};
	tp_signal_emit_mutable(&server->cursor->events.axis, &axis);
	tp_signal_emit_mutable(&server->cursor->events.frame, pointer);
	iht_emit_motion(server, pointer, 100, 100, 15);
	assert(iht_client_roundtrip(native, server));
	CHECK(native->pointer_focus == surface && native->pointer_x > 64);
	CHECK(native->pointer_axes == 1 && native->pointer_frames > 1);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 16);
	assert(iht_client_roundtrip(native, server));
	CHECK(!native->pointer_focus && native->pointer_buttons == 2);
}
