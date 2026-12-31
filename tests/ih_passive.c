/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

static struct tp_wire_surface *dock_passive_at(struct tp_server *s, int x, int y);

static bool dock_select_mode(struct tp_server *s, struct test_client *client,
		struct tp_hw_pointer *pointer, int x, int y, enum tp_desktop_mode mode) {
	for (unsigned int i = 0; i < 900 && s->desktop_mode != mode; i++) {
		if (i % 80 == 0) {
			iht_dock_press(s, pointer, x, y, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!iht_pump(client, s))
			return false;
	}
	return s->desktop_mode == mode;
}

bool iht_dock_widget_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	/* Leave room for Go and all workspace buttons on the fractional output. */
	if (bottom && !tp_monitor_set_mode(s, m->output->name, 560, 480, 0, NULL, 0))
		return false;
	char settings[PATH_MAX], dnd[PATH_MAX], unavailable[PATH_MAX], invalid[PATH_MAX];
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(dnd, sizeof(dnd), "%s/dock-dnd", runtime);
	snprintf(invalid, sizeof(invalid), "%s/dock-tags-invalid", runtime);
	snprintf(unavailable, sizeof(unavailable), "%s/dock-dnd-unavailable", runtime);
	unlink(dnd);
	unlink(unavailable);
	const int x = m->area.x + 72; /* First widget after Go. */
	const int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	const int outside = m->area.y + m->area.h / 2;
	char config[160];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.workspaces\"]}}",
		bottom ? "bottom" : "top");
	if (!iht_dock_write_file(layout, config))
		return false;
	while (s->desktop_mode != TP_DESKTOP_TUPLE) {
		if (!tp_desktop_cycle(s))
			return false;
	}
	if (tp_desktop_count(s) != 4 || !tp_desktop_select(m, 1, false))
		return false;
	if (!iht_dock_reload(s, client))
		return false;
	for (unsigned int i = 0; i < 900 && tp_desktop_selection(m) != tp_tag_mask(2); i++) {
		if (i % 80 == 0) {
			if (tp_native_grab_window(s))
				iht_dock_key(keyboard, KEY_ESC);
			iht_dock_press(s, pointer, x + 32, y, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!iht_pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(m->desktop_index + 3) ||
	    tp_tagview_current(&other->view) != tp_tag_mask(other->desktop_index + 3)) {
		fprintf(stderr, "dock workspace: set selection %u, output masks %u and %u\n",
			tp_desktop_selection(m), tp_tagview_current(&m->view),
			tp_tagview_current(&other->view));
		return false;
	}
	CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	iht_emit_motion(s, pointer, 0, 0, 203);
	struct tp_wire_surface *tooltip = NULL;
	for (unsigned int i = 0; i < 900 && !tooltip; i++) {
		if (!iht_pump(client, s))
			return false;
		tooltip = dock_passive_at(s, x, y);
	}
	if (!tooltip || iht_dock_popup_geometry(tooltip).h < 45 || tp_native_grab_window(s)) {
		fputs("dock workspace: expected a multiline set preview\n", stderr);
		return false;
	}
	if (!dock_select_mode(s, client, pointer, x + 4 * 32, y, TP_DESKTOP_MIRROR) ||
	    !dock_select_mode(s, client, pointer, x + 9 * 32, y, TP_DESKTOP_WEND)) {
		fputs("dock workspace: expected mode button after the numbers\n", stderr);
		return false;
	}
	const tp_tags_t other_view = tp_tagview_current(&other->view);
	const tp_tags_t old_view = tp_tagview_current(&m->view);
	unsigned tag = old_view == tp_tag_mask(1) ? 2 : 1;
	for (int i = 0; i < 900 && tp_tagview_current(&m->view) != tp_tag_mask(tag); i++) {
		if (i % 40 == 0) {
			if (tp_native_grab_window(s))
				iht_dock_key(keyboard, KEY_ESC);
			iht_dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!iht_pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(tag) ||
	    tp_tagview_current(&other->view) != other_view || tp_native_grab_window(s)) {
		fprintf(stderr, "dock workspace: tag %u on %s expected (masks %u and %u, popup %d)\n",
			tag, m->output->name, tp_tagview_current(&m->view),
			tp_tagview_current(&other->view), tp_native_grab_window(s) != tp_wire_surface_window(NULL));
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 203);
	if (!iht_dock_settle(s, client))
		return false;
	uint64_t selected = iht_dock_bar_pixels(s, m, y);
	tp_desktop_select(m, tp_tags_first(old_view), false);
	if (!selected || !iht_dock_wait_pixels(s, client, m, y, selected, false)) {
		fputs("dock workspace: restoring the original tag did not redraw the bar\n", stderr);
		return false;
	}
	if (!iht_dock_settle(s, client))
		return false;
	struct tp_client *window = tp_focused(s);
	if (window && window->mon == m) {
		const tp_tags_t previous_tags = window->tags;
		uint64_t pixels = iht_dock_bar_pixels(s, m, y);
		tp_client_set_tags(window, previous_tags | tp_tag_mask(5));
		bool changed = pixels && iht_dock_wait_pixels(s, client, m, y, pixels, false);
		tp_client_set_tags(window, previous_tags);
		if (!changed) {
			fputs("dock workspace: external occupancy update did not reach the bar\n", stderr);
			return false;
		}
	}
	if (!iht_dock_write_file(invalid, ""))
		return false;
	if (!iht_dock_reload(s, client))
		return false;
	iht_dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	if (!iht_dock_settle(s, client))
		return false;
	if (tp_tagview_current(&m->view) != old_view || tp_native_grab_window(s) || unlink(invalid) < 0) {
		fputs("dock workspace: invalid snapshot left a workspace enabled\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 203);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"tamlinux.indicators\"]}}",
		bottom ? "bottom" : "top");
	if (!iht_dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{\"items\":[\"Dnd\"]}}}") ||
	    !iht_dock_write_file(layout, config))
		return false;
	if (!iht_dock_reload(s, client))
		return false;
	/* An indicator shows only while it is on; the pointer reveals nothing. */
	uint64_t hidden = iht_dock_bar_pixels(s, m, y);
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	iht_emit_motion(s, pointer, 0, 0, 204);
	if (!iht_dock_settle(s, client) || !hidden || iht_dock_bar_pixels(s, m, y) != hidden) {
		fputs("dock indicators: entering the bar changed it\n", stderr);
		return false;
	}
	/* The gear's page turns it on. */
	int gear_x, gear_y;
	struct tp_wire_surface *page = iht_dock_open_at(s, client, pointer, m, bottom, &gear_x, &gear_y);
	if (!page || !iht_dock_settle(s, client)) {
		fputs("dock indicators: the gear's page did not open\n", stderr);
		return false;
	}
	/* Indicators are pinned centered at the bottom of the 184 px left rail. */
	iht_dock_click_in(s, pointer, page, m, 100, iht_dock_popup_geometry(page).h - 24);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!iht_pump(client, s)) return false;
	if (access(dnd, F_OK) != 0) {
		fputs("dock indicators: the gear's page did not turn DND on\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	if (!iht_dock_wait_dismissal(s, client) || !iht_dock_settle(s, client) ||
	    !iht_dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: the bar does not show DND\n", stderr);
		return false;
	}
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	for (int i = 0; i < 900 && access(dnd, F_OK) == 0; i++)
		if (!iht_pump(client, s)) return false;
	if (access(dnd, F_OK) == 0 || tp_native_grab_window(s)) {
		fputs("dock indicators: a press in the bar did not clear DND\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 207);
	if (!iht_dock_wait_pixels(s, client, m, y, hidden, true)) {
		fputs("dock indicators: inactive DND still shows\n", stderr);
		return false;
	}
	if (!iht_dock_write_file(unavailable, "") ||
	    !iht_dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{"
		"\"alwaysShow\":true,\"indicators\":[{\"id\":\"Dnd\"}]}}}") ||
	    !iht_dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: alwaysShow did not display DND after reload\n", stderr);
		return false;
	}
	if (!iht_dock_settle(s, client))
		return false;
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	if (!iht_dock_settle(s, client))
		return false;
	bool ok = access(dnd, F_OK) != 0 && !tp_native_grab_window(s);
	if (!ok)
		fputs("dock indicators: unavailable DND accepted a press\n", stderr);
	unlink(unavailable);
	if (!ok)
		return false;
	/* The same inactive control remains keyboard reachable when displaced. */
	struct tp_monitor *narrow = bottom ? m : other;
	if (bottom && !tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0))
		return false;
	if (!iht_dock_crowded_layout(layout, "tamlinux.indicators", bottom))
		return false;
	if (!iht_dock_reload(s, client))
		return false;
	int popup_x, popup_y;
	struct tp_wire_surface *popup = iht_dock_open_at(s, client, pointer, narrow, bottom,
		&popup_x, &popup_y);
	if (!popup) {
		fputs("dock indicators: the gear's page did not open on a crowded bar\n", stderr);
		return false;
	}
	uint32_t seq = iht_dock_wire_seq(popup);
	iht_dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	if (!iht_dock_redrawn(s, client, popup, popup_x, popup_y, seq))
		return false;
	iht_dock_key(keyboard, KEY_ENTER);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!iht_pump(client, s)) return false;
	ok = access(dnd, F_OK) == 0;
	if (!ok)
		fputs("dock indicators: the gear's page did not activate DND by keyboard\n", stderr);
	iht_dock_key(keyboard, KEY_ESC);
	unlink(dnd);
	unlink(settings);
	return ok && iht_dock_wait_dismissal(s, client);
}

struct dock_passive_search {
	const struct tp_wire_layer *bar;
	struct tp_wire_window *grab;
	struct tp_wire_surface *found;
};

static void dock_passive_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_passive_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	if (!w || !iht_dock_wire_is_popup(w))
		return;
	struct tp_wire_window *win = tp_wire_surface_window(w);
	const struct tp_wire_window_state *state = tp_wire_window_current(win);
	if (state->mapped && state->layer_parent == sr->bar && win != sr->grab)
		sr->found = w;
}

/* The tooltip of the bar under x,y. It opens beside the bar and takes no
 * input, so hit-testing cannot find it. */
static struct tp_wire_surface *dock_passive_at(struct tp_server *s, int x, int y)
{
	struct tp_wire_surface *bar = iht_dock_layer_ancestor(iht_dock_wire_at(s, x, y));
	if (!bar)
		return NULL;
	struct dock_passive_search sr = {
		.bar = tp_wire_surface_layer(bar), .grab = tp_native_grab_window(s),
	};
	for (int layer = TP_LAYER_BACKGROUND; layer < TP_LAYER_COUNT; layer++)
		for (int a = 0; a < 2; a++)
			tp_scene_visit_anchored(s, layer,
				a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
				dock_passive_leaf, &sr);
	return sr.found;
}

bool iht_version_popup_fits(struct tp_wire_surface *popup, struct tp_monitor *m, bool bottom)
{
	if (!popup)
		return false;
	struct tp_rect box = iht_dock_popup_geometry(popup);
	return box.x >= 0 && box.x + box.w <= m->area.w &&
		(bottom ? box.y == -box.h : box.y == 34) &&
		box.h + 34 <= m->area.h &&
		iht_dock_wire_input_nonempty(popup);
}

bool iht_dock_agents_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, const char *layout, bool bottom)
{
	char config[256];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.agents\"]}}",
		bottom ? "bottom" : "top");
	int x = m->area.x + 72, bar = m->area.y + (bottom ? m->area.h - 34 : 0);
	if (!iht_dock_write_file(layout, config) || !iht_dock_reload(s, client))
		return false;
	struct tp_wire_surface *popup = iht_dock_hover_panel(s, client, pointer,
		x, bar + 15, bar + (bottom ? -10 : 44), 220);
	if (!popup || !iht_dock_settle(s, client))
		return false;
	struct tp_rect before = iht_dock_popup_geometry(popup);
	int y = bar + before.y + 24;
	/* Hover the first rail row, then move down to the next row. Switching
	 * agents in the left rail must redraw without resizing the popup. */
	x = m->area.x + before.x + 60;
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	iht_emit_motion(s, pointer, 0, 0, 221);
	if (!iht_dock_settle(s, client) || !iht_dock_popup_focused(s, popup))
		return false;
	uint32_t row0_frame = iht_dock_wire_seq(popup);
	y += 32;
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	iht_emit_motion(s, pointer, 0, 0, 222);
	if (!iht_dock_settle(s, client) || !iht_dock_popup_focused(s, popup))
		return false;
	struct tp_rect after = iht_dock_popup_geometry(popup);
	if (iht_dock_wire_seq(popup) <= row0_frame) {
		fprintf(stderr, "agents: expected redraw on rail hover, got %u frames\n",
			iht_dock_wire_seq(popup) - row0_frame);
		return false;
	}
	if (after.w != before.w || after.h != before.h ||
	    s->cursor->x != x || s->cursor->y != y) {
		fprintf(stderr, "agents: size %dx%d -> %dx%d, pointer %d,%d -> %.2f,%.2f\n",
			before.w, before.h, after.w, after.h, x, y, s->cursor->x, s->cursor->y);
		return false;
	}
	return iht_dock_park_edge(s, client, pointer, m, bar + 15) && iht_dock_wait_dismissal(s, client);
}

/* Hover opens a focused ephemeral panel; left-clicking its bar item (even
 * offset from center) pins that exact panel in place without moving it;
 * mouse-out keeps it open; a second left-click toggles it closed. */
static bool hover_click_pin_toggle(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m,
	int x, int y, int click_x, int inside, uint32_t time, const char *label)
{
	struct tp_wire_surface *popup = iht_dock_hover_panel(s, client, pointer,
		x, y, inside, time);
	if (!popup || !iht_dock_popup_focused(s, popup)) {
		fprintf(stderr, "%s: hover did not open a focused panel\n", label);
		return false;
	}
	struct tp_rect before = iht_dock_popup_geometry(popup);
	iht_dock_press(s, pointer, click_x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, time + 1);
	for (int i = 0; i < 60; i++)
		if (!iht_pump(client, s)) return false;
	struct tp_wire_surface *still = iht_dock_popup_at(s, x, inside);
	if (still != popup || !iht_dock_popup_focused(s, still)) {
		fprintf(stderr, "%s: left-click did not keep the same panel open\n", label);
		return false;
	}
	struct tp_rect after = iht_dock_popup_geometry(still);
	if (after.x != before.x || after.y != before.y ||
	    after.w != before.w || after.h != before.h) {
		fprintf(stderr, "%s: left-click moved panel (%d,%d %dx%d -> %d,%d %dx%d)\n",
			label, before.x, before.y, before.w, before.h,
			after.x, after.y, after.w, after.h);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y))
		return false;
	if (!iht_dock_popup_focused(s, popup)) {
		fprintf(stderr, "%s: mouse-out closed the pinned panel\n", label);
		return false;
	}
	iht_dock_press(s, pointer, click_x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, time + 2);
	if (!iht_dock_wait_dismissal(s, client)) {
		fprintf(stderr, "%s: second left-click did not toggle the pinned panel closed\n", label);
		return false;
	}
	return iht_dock_park_edge(s, client, pointer, m, y);
}

bool iht_dock_version_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout,
	const char *notes, bool bottom)
{
	char settings[PATH_MAX], config[256];
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.tamversion\"]}}",
		bottom ? "bottom" : "top");
	if (!iht_dock_write_file(layout, config) || !iht_dock_write_file(notes,
	    "Tamlinux 0.7.8-a version notes\n\nFirst.\nSecond.\nThird.\nFourth.\nFifth.\nSixth.\n"))
		return false;
	int x = m->area.x + 72; /* First widget after Go. */
	int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	int outside = m->area.y + m->area.h / 2;
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 219);
	if (!iht_dock_reload(s, client))
		return false;
	uint64_t before = iht_dock_bar_pixels(s, m, y);
	if (!before || !iht_dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.tamversion\":{\"milestoneVersion\":\"0.7.8\"}}}") ||
	    !iht_dock_wait_pixels(s, client, m, y, before, false))
		return false;
	int inside = y + (bottom ? -28 : 28);
	/* Hover opens the notes panel ephemeral with focus. */
	struct tp_wire_surface *popup = iht_dock_hover_panel(s, client, pointer,
		x, y, inside, 220);
	if (!iht_version_popup_fits(popup, m, bottom) || !iht_dock_popup_focused(s, popup)) {
		struct tp_rect box = popup ? iht_dock_popup_geometry(popup) : (struct tp_rect){0};
		fprintf(stderr, "dock version: hover popup %d at %d,%d %dx%d, grab %d, focus %d\n",
			popup != NULL, box.x, box.y, box.w, box.h, tp_native_grab_window(s) != tp_wire_surface_window(NULL),
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
/* Mouse out closes the untouched ephemeral panel. */
	if (!iht_dock_park_edge(s, client, pointer, m, y) ||
	    !iht_dock_wait_dismissal(s, client)) {
		fputs("dock version: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}
/* Hover again, then click inside pins it: parking out keeps it open. */
	popup = iht_dock_hover_panel(s, client, pointer, x, y, inside, 221);
	if (!popup || !iht_dock_popup_focused(s, popup)) {
		fputs("dock version: hover did not reopen the notes panel\n", stderr);
		return false;
	}
	iht_dock_press(s, pointer, x, inside, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 222);
	if (!iht_dock_park_edge(s, client, pointer, m, y)) return false;
	if (!iht_dock_popup_focused(s, popup)) {
		fputs("dock version: inside click did not pin the panel\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	if (!iht_dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the pinned panel\n", stderr);
		return false;
	}
	if (!hover_click_pin_toggle(s, client, pointer, m, x, y, x + 10, inside, 224,
	    "dock version"))
		return false;
	/* Clicking empty bar while a popup is open dismisses it without opening Go. */
	popup = iht_dock_hover_panel(s, client, pointer, x, y, inside, 227);
	if (!popup || !iht_dock_popup_focused(s, popup)) {
		fputs("dock version: hover did not reopen before empty-bar click\n", stderr);
		return false;
	}
	iht_dock_press(s, pointer, m->area.x + m->area.w - 80, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 228);
	if (!iht_dock_wait_dismissal(s, client)) {
		fputs("dock version: empty-bar click did not dismiss popup\n", stderr);
		return false;
	}
/* Right-click opens the panel permanent. */
	iht_dock_press(s, pointer, x, y, BTN_RIGHT);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 223);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!iht_pump(client, s)) return false;
		popup = iht_dock_popup_at(s, x, inside);
	}
	if (!iht_dock_popup_focused(s, popup)) {
		fputs("dock version: right-click did not open a focused panel\n", stderr);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y)) return false;
	if (!iht_dock_popup_focused(s, popup)) {
		fputs("dock version: right-click panel was not permanent\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	if (!iht_dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the right-click panel\n", stderr);
		return false;
	}
/* Click opens the panel permanent; an outside click closes it. */
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 224);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!iht_pump(client, s)) return false;
		popup = iht_dock_popup_at(s, x, inside);
	}
	if (!iht_version_popup_fits(popup, m, bottom) || !iht_dock_popup_focused(s, popup)) {
		fputs("dock version: click did not open a focused notes panel\n", stderr);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y)) return false;
	if (!iht_dock_popup_focused(s, popup)) {
		fputs("dock version: click panel was not permanent\n", stderr);
		return false;
	}
	iht_dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2,
		BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 225);
	for (int i = 0; i < 900 && (tp_native_grab_window(s) ||
	    client->keyboard_focus != client->windows[0].surface); i++)
		if (!iht_pump(client, s)) return false;
	if (tp_native_grab_window(s) || client->keyboard_focus != client->windows[0].surface) {
		fprintf(stderr, "dock version: outside click left popup %d focus %d\n",
			tp_native_grab_window(s) != tp_wire_surface_window(NULL),
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y)) {
		fputs("dock version: final park failed\n", stderr);
		return false;
	}

	return unlink(settings) == 0 && iht_dock_wait_dismissal(s, client);
}

bool iht_dock_clock_cache(const char *runtime)
{
	char path[PATH_MAX], key[16], json[512];
	const char *const dirs[] = { "tamlinux", "tamlinux/clock", "tamlinux/shell" };
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", runtime, dirs[i]);
		if (mkdir(path, 0700) < 0 && errno != EEXIST)
			return false;
	}
	time_t now = time(NULL);
	struct tm day;
	if (!localtime_r(&now, &day) || !strftime(key, sizeof(key), "%F", &day))
		return false;
	snprintf(json, sizeof(json), "{\"updatedAt\":%lld,\"events\":[{"
		"\"summary\":\"Meet\",\"account\":\"Test\","
		"\"dateKey\":\"%s\",\"startTs\":%lld,\"endTs\":%lld}]}",
		(long long)now, key, (long long)now + 1200, (long long)now + 1800);
	snprintf(path, sizeof(path), "%s/tamlinux/clock/events.json", runtime);
	return iht_dock_write_file(path, json) && chmod(path, 0600) == 0;
}


bool iht_dock_clock_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char settings[PATH_MAX], zone[PATH_MAX], config[256];
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(zone, sizeof(zone), "%s/clock-zone", runtime);
	unlink(zone);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"center\":[\"fred.clock\"]}}",
		bottom ? "bottom" : "top");
	if (!iht_dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.clock\":{\"format\":\"HH:mm\"}}}") ||
	    !iht_dock_write_file(layout, config))
		return false;
	if (!iht_dock_reload(s, client))
		return false;
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int other_y = other->area.y + (bottom ? other->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	uint64_t first = iht_dock_bar_pixels(s, m, y), second = iht_dock_bar_pixels(s, other, other_y);
	iht_dock_press(s, pointer, x, y, BTN_RIGHT);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 231);
	if (!iht_dock_park_edge(s, client, pointer, m, y))
		return false;
	if (!first || !second || !iht_dock_wait_pixels(s, client, m, y, first, false) ||
	    !iht_dock_wait_pixels(s, client, other, other_y, second, false) || tp_native_grab_window(s))
		return false;
	FILE *file = fopen(settings, "r");
	char content[512] = {0};
	if (!file)
		return false;
	fread(content, 1, sizeof(content) - 1, file);
	fclose(file);
	if (!strstr(content, "h:mm AP"))
		return false;

	const uint32_t gestures[] = { BTN_LEFT, BTN_MIDDLE };
	for (size_t i = 0; i < sizeof(gestures) / sizeof(gestures[0]); i++) {
		iht_dock_press(s, pointer, x, y, gestures[i]);
		struct tp_wire_surface *popup = NULL;
		for (int n = 0; n < 400 && !popup; n++) {
			if (!iht_pump(client, s)) return false;
			popup = iht_dock_popup_at(s, x, inside);
		}
		if (i == 0) {
			popup = iht_dock_replaced(s, client, true, x, inside);
			if (!popup || !iht_dock_settle(s, client)) return false;
		}
		iht_emit_button(s, pointer, gestures[i], WL_POINTER_BUTTON_STATE_RELEASED, 232);
		if (!iht_dock_popup_focused(s, popup))
			return false;
		struct tp_rect geometry = iht_dock_popup_geometry(popup);
		if (geometry.x < 0 || geometry.x + geometry.w > m->area.w ||
		    (bottom ? geometry.y != -geometry.h : geometry.y != 34))
			return false;
		if (i == 0) {
			uint32_t seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_ENTER);
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) return false;
			iht_dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 233);
		} else {
			const uint32_t keys[] = { KEY_U, KEY_T, KEY_C, KEY_TAB, KEY_TAB, KEY_ENTER };
			for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
				iht_dock_key(keyboard, keys[k]);
				for (int n = 0; n < 30; n++)
					if (!iht_pump(client, s)) return false;
			}
			if (!iht_dock_park_edge(s, client, pointer, m, y))
				return false;
			for (int n = 0; n < 400 && access(zone, F_OK) != 0; n++)
				if (!iht_pump(client, s)) return false;
			if (access(zone, F_OK) != 0) return false;
			iht_dock_key(keyboard, KEY_ESC);
		}
		if (!iht_dock_wait_dismissal(s, client))
			return false;
		if (!iht_dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	if (!hover_click_pin_toggle(s, client, pointer, m, x, y, x + 6, inside, 234,
	    "dock clock"))
		return false;
	return unlink(settings) == 0 && iht_dock_wait_dismissal(s, client);
}

/* Wait for the panel of an applet, or a popup of the dock, to replace the
 * other one at (x, y) with the keyboard. */
struct tp_wire_surface *iht_dock_replaced(struct tp_server *s,
	struct test_client *client, bool applet, int x, int y)
{
	for (int i = 0; i < 900; i++) {
		struct tp_wire_surface *at = iht_dock_popup_at(s, x, y);
		if (at && !iht_dock_applet_panel(at) == !applet && iht_dock_popup_geometry(at).w > 0 &&
		    iht_dock_popup_focused(s, at))
			return at;
		if (!iht_pump(client, s))
			return NULL;
	}
	return NULL;
}

/* Weather, an applet of tam-lets: passive hover, middle refresh, right-click
 * notice, the inward panel with its location editor, and the same panel from
 * the gear's page and back. */
bool iht_dock_weather_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-weather-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.weather\","
		"\"layout\":{\"center\":[\"fred.weather\"]}}", bottom ? "bottom" : "top");
	if (!iht_dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 240);
	if (!iht_dock_reload(s, client))
		return false;
	/* Hover opens the forecast ephemeral with focus; mouse out closes it. */
	struct tp_wire_surface *hover = iht_dock_hover_panel(s, client, pointer,
		x, y, inside, 241);
	if (!iht_version_popup_fits(hover, m, bottom) || !iht_dock_popup_focused(s, hover)) {
		fputs("dock weather: hover did not open a focused forecast\n", stderr);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y) ||
	    !iht_dock_wait_dismissal(s, client)) {
		fputs("dock weather: mouse-out did not close the ephemeral forecast\n", stderr);
		return false;
	}

	if (!hover_click_pin_toggle(s, client, pointer, m, x, y, x + 10, inside, 246,
	    "dock weather"))
		return false;
	iht_dock_press(s, pointer, x, y, BTN_MIDDLE);
	iht_emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 242);
	if (!iht_pump(client, s) || tp_native_grab_window(s) || access(notice, F_OK) == 0)
		return false;
	iht_dock_press(s, pointer, x, y, BTN_RIGHT);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 243);
	if (!iht_dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!iht_pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char headline[128];
	if (!file) {
		fputs("dock weather: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Fixture City, Maine 50°F\n") == 0;
	fclose(file);
	if (!correct || tp_native_grab_window(s)) {
		fputs("dock weather: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 2; trial++) {
		struct tp_wire_surface *popup = NULL;
		iht_dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!iht_pump(client, s)) return false;
			popup = iht_dock_popup_at(s, x, inside);
		}
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 244);
		if (!iht_dock_popup_focused(s, popup)) {
			fprintf(stderr, "dock weather: forecast popup not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = iht_dock_popup_geometry(popup);
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock weather: forecast bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not open\n", stderr);
				return false;
			}
			seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not dismiss\n", stderr);
				return false;
			}
			iht_dock_key(keyboard, KEY_ESC);
		} else {
			iht_dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 245);
		}
		if (!iht_dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock weather: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!iht_dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	int px, py;
	if (!iht_version_popup_fits(iht_dock_applet_from_gear(s, client, pointer, narrow, layout,
	    "fred.weather", "Weather", bottom, &px, &py), narrow, bottom))
		return false;
	/* Back to System is first, so it follows the hours, which have the
	 * keyboard and are last. */
	iht_dock_key(keyboard, KEY_TAB);
	iht_dock_key(keyboard, KEY_ENTER);
	if (!iht_dock_replaced(s, client, false, px, py)) {
		fputs("dock weather: Back did not return to the gear's page\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ENTER); /* Its tile has the keyboard. */
	if (!iht_dock_replaced(s, client, true, px, py)) {
		fputs("dock weather: forecast did not open again from the gear's page\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	return iht_dock_wait_dismissal(s, client);
}
