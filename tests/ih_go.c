/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* A click on the panel at (x, y) from its top left corner. */
void iht_dock_click_in(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_wire_surface *popup, struct tp_monitor *m, int x, int y)
{
	struct tp_rect bounds = iht_dock_popup_geometry(popup);
	/* A panel on a bottom bar is placed from the top of the bar. */
	int top = bounds.y < 0 ? m->area.y + m->area.h - 34 + bounds.y : m->area.y + bounds.y;
	iht_dock_press(s, pointer, m->area.x + bounds.x + x, top + y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 250);
}

/* Monitors, an applet of tam-lets, with sample displays and no programs: the
 * panel from its bar item, its buttons by pointer and keyboard, the saved
 * layouts list, and the same panel from the gear's page and back. */
bool iht_dock_monitor_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, const char *layout, bool bottom)
{
	char config[256];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.monitor\","
		"\"layout\":{\"center\":[\"fred.monitor\"]}}", bottom ? "bottom" : "top");
	if (!iht_dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, m->area.y + m->area.h / 2);
	iht_emit_motion(s, pointer, 0, 0, 240);
	if (!iht_dock_reload(s, client))
		return false;

	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 200; i++)
		if (!iht_pump(client, s)) return false;
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	for (int i = 0; i < 900 && !popup; i++) {
		if (!iht_pump(client, s)) return false;
		popup = iht_dock_popup_at(s, x, inside);
	}
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 244);
	if (!iht_dock_popup_focused(s, popup) || !iht_dock_settle(s, client)) {
		fprintf(stderr, "dock monitor: panel not focused (%d)\n", popup != NULL);
		return false;
	}
	struct tp_rect bounds = iht_dock_popup_geometry(popup);

	/* Align: by pointer, then by keyboard; each stages and redraws. */
	uint32_t seq = iht_dock_wire_seq(popup);
	iht_dock_click_in(s, pointer, popup, m, 379, 28);
	if (!iht_dock_redrawn(s, client, popup, x, inside, seq) || !iht_dock_settle(s, client)) {
		fputs("dock monitor: a click on Align did nothing\n", stderr);
		return false;
	}
	/* The bar of staged changes makes the panel taller. */
	if (iht_dock_popup_geometry(popup).h <= bounds.h) {
		fputs("dock monitor: Align staged nothing\n", stderr);
		return false;
	}
	/* The saved layouts list, below the bar of staged changes or not: open
	 * and close it; the panel stays. */
	seq = iht_dock_wire_seq(popup);
	iht_dock_click_in(s, pointer, popup, m, 101, 97);
	bool redrawn = iht_dock_redrawn(s, client, popup, x, inside, seq);
	if (!iht_dock_settle(s, client)) return false;
	for (int i = 0; i < 200; i++)
		if (!iht_pump(client, s)) return false;
	if (!redrawn || iht_dock_popup_at(s, x, inside) != popup) {
		fprintf(stderr, "dock monitor: the saved layouts list closed the panel (%d)\n", redrawn);
		return false;
	}
	/* Escape with the list open closes what a popup of the dock's closes. */
	iht_dock_key(keyboard, KEY_ESC);
	for (int i = 0; i < 400; i++)
		if (!iht_pump(client, s)) return false;
	if (iht_dock_popup_at(s, x, inside) != NULL)
		iht_dock_key(keyboard, KEY_ESC);
	if (!iht_dock_wait_dismissal(s, client)) {
		fputs("dock monitor: Escape did not return focus\n", stderr);
		return false;
	}

	/* A click elsewhere with the list open closes the panel too. */
	popup = NULL;
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	for (int i = 0; i < 900 && !popup; i++) {
		if (!iht_pump(client, s)) return false;
		popup = iht_dock_popup_at(s, x, inside);
	}
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 251);
	if (!iht_dock_popup_focused(s, popup) || !iht_dock_settle(s, client)) {
		fputs("dock monitor: panel did not open again\n", stderr);
		return false;
	}
	seq = iht_dock_wire_seq(popup);
	iht_dock_click_in(s, pointer, popup, m, 101, 97);
	if (!iht_dock_redrawn(s, client, popup, x, inside, seq) || !iht_dock_settle(s, client)) {
		fputs("dock monitor: the list did not open again\n", stderr);
		return false;
	}
	for (int clicks = 0; clicks < 2 && iht_dock_popup_at(s, x, inside) != NULL; clicks++) {
		iht_dock_press(s, pointer, m->area.x + 10, m->area.y + m->area.h / 2, BTN_LEFT);
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 252);
		if (!iht_dock_settle(s, client)) return false;
		for (int i = 0; i < 200; i++)
			if (!iht_pump(client, s)) return false;
	}
	if (!iht_dock_wait_dismissal(s, client)) {
		fputs("dock monitor: a click elsewhere did not close the panel\n", stderr);
		return false;
	}

	/* From the gear's page: Display, then Arrange displays below Back. */
	int px, py;
	if (!iht_dock_crowded_layout(layout, "fred.monitor", bottom) || !iht_dock_reload(s, client))
		return false;
	popup = iht_dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || !iht_dock_settle(s, client) ||
	    iht_dock_ask_with(s, client, "systemPick", "Display", "page") != 1 ||
	    !iht_dock_settle(s, client)) {
		fputs("dock monitor: the gear's page did not open Display\n", stderr);
		return false;
	}
	/* Move from the rail into Display's right panel and press Arrange displays. */
	iht_dock_key(keyboard, KEY_TAB);
	iht_dock_key(keyboard, KEY_TAB);
	iht_dock_key(keyboard, KEY_ENTER);
	popup = iht_dock_replaced(s, client, true, px, py);
	for (int i = 0; i < 200; i++)
		if (!iht_pump(client, s)) return false;
	if (!popup) {
		fputs("dock monitor: no panel from the gear's page\n", stderr);
		return false;
	}
	bounds = iht_dock_popup_geometry(popup);
	/* Back to System is at the top of the panel. A click there is the
	 * applet's, so the dock has no input to open a popup with: the page is
	 * then a surface of its own, with the keyboard. */
	iht_dock_click_in(s, pointer, popup, narrow, 60 - (bounds.x < 0 ? bounds.x : 0), 25);
	struct tp_wire_surface *back = NULL;
	for (int i = 0; i < 900 && !back; i++) {
		if (!iht_pump(client, s)) return false;
		/* Its address can be that of the panel, which is gone by then. */
		struct tp_wire_surface *at = iht_dock_wire_at(s, px, py);
		if (at && !iht_dock_applet_panel(at) &&
		    tp_native_keyboard_surface(s) == at)
			back = at;
	}
	if (!back) {
		fputs("dock monitor: Back did not return to the gear's page\n", stderr);
		return false;
	}
	for (int i = 0; i < 100; i++)
		if (!iht_pump(client, s)) return false;
	/* Display is already selected inline on the rail. */
	if (!iht_dock_settle(s, client) ||
	    iht_dock_ask_with(s, client, "systemPick", "Display", "page") != 1) {
		fputs("dock monitor: Display did not stay selected on return\n", stderr);
		return false;
	}
	for (int i = 0; i < 100; i++)
		if (!iht_pump(client, s)) return false;
	iht_dock_key(keyboard, KEY_ESC);
	return iht_dock_wait_dismissal(s, client);
}

/* Tides, an applet of tam-lets: passive hover, middle refresh, right-click notice, the
 * inward panel with its location editor and keyboard curve scrubbing, and
 * the same panel from the gear's page. */
bool iht_dock_tides_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-tides-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.tides\","
		"\"layout\":{\"center\":[\"fred.tides\"]}}", bottom ? "bottom" : "top");
	if (!iht_dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	iht_emit_motion(s, pointer, 0, 0, 250);
	if (!iht_dock_reload(s, client))
		return false;
	/* Hover opens the tides panel ephemeral with focus; mouse out closes it. */
	struct tp_wire_surface *hover = iht_dock_hover_panel(s, client, pointer,
		x, y, inside, 251);
	if (!iht_version_popup_fits(hover, m, bottom) || !iht_dock_popup_focused(s, hover)) {
		fputs("dock tides: hover did not open a focused panel\n", stderr);
		return false;
	}
	if (!iht_dock_park_edge(s, client, pointer, m, y) ||
	    !iht_dock_wait_dismissal(s, client)) {
		fputs("dock tides: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}

	iht_dock_press(s, pointer, x, y, BTN_MIDDLE);
	iht_emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 252);
	if (!iht_pump(client, s) || tp_native_grab_window(s) || access(notice, F_OK) == 0)
		return false;
	iht_dock_press(s, pointer, x, y, BTN_RIGHT);
	iht_emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 253);
	if (!iht_dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!iht_pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char title[64], headline[128];
	if (!file) {
		fputs("dock tides: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(title, sizeof(title), file) && strcmp(title, "Tides\n") == 0 &&
		fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Tides for Fixture Bay, Maine\n") == 0;
	fclose(file);
	if (!correct || tp_native_grab_window(s)) {
		fputs("dock tides: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 3; trial++) {
		struct tp_wire_surface *popup = NULL;
		iht_dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!iht_pump(client, s)) return false;
			popup = iht_dock_popup_at(s, x, inside);
		}
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 254);
		if (!iht_dock_popup_focused(s, popup)) {
			fprintf(stderr, "dock tides: panel not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = iht_dock_popup_geometry(popup);
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock tides: panel bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not open\n", stderr);
				return false;
			}
			seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not dismiss\n", stderr);
				return false;
			}
			/* Location, Units, Refresh, Notify, then the curve. */
			for (int i = 0; i < 4; i++)
				iht_dock_key(keyboard, KEY_TAB);
			if (!iht_dock_settle(s, client))
				return false;
			seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_RIGHT); /* Scrub the curve forward. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not scrub by keyboard\n", stderr);
				return false;
			}
			seq = iht_dock_wire_seq(popup);
			iht_dock_key(keyboard, KEY_HOME); /* Back to now. */
			if (!iht_dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not return to now\n", stderr);
				return false;
			}
			iht_dock_key(keyboard, KEY_ESC);
		} else if (trial == 1) {
			iht_dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 255);
		} else {
			/* Locking the screen closes the panel for good. */
			tp_session_lock_set_native(s, true);
			for (int i = 0; i < 400 && iht_dock_popup_at(s, x, inside); i++)
				if (!iht_pump(client, s)) return false;
			bool closed = !iht_dock_popup_at(s, x, inside);
			/* Off the item, or unlocking counts as hovering over it. Unlocking
			 * looks for a window on the selected display, which can be empty. */
			struct tp_client *window = tp_focused(s);
			tp_cursor_warp(s->cursor, &pointer->base, x, outside);
			tp_session_lock_set_native(s, false);
			tp_focus(s, window);
			if (!closed || !iht_dock_settle(s, client) || iht_dock_popup_at(s, x, inside)) {
				fprintf(stderr, "dock tides: the panel stayed open (%d) under the lock\n", closed);
				return false;
			}
		}
		if (!iht_dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock tides: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!iht_dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	int px, py;
	struct tp_wire_surface *panel = iht_dock_applet_from_gear(s, client, pointer, narrow, layout,
		"fred.tides", "Tides", bottom, &px, &py);
	if (!iht_version_popup_fits(panel, narrow, bottom)) {
		struct tp_rect box = iht_dock_popup_geometry(panel);
		fprintf(stderr, "dock tides: panel from the gear's page %d,%d %dx%d on %dx%d, input %d\n",
			box.x, box.y, box.w, box.h, narrow->area.w, narrow->area.h,
			panel && iht_dock_wire_input_nonempty(panel));
		return false;
	}
	/* Back to System and the header close X sit before Location, which has the keyboard. */
	iht_dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	iht_dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
	iht_dock_key(keyboard, KEY_ENTER);
	if (!iht_dock_replaced(s, client, false, px, py)) {
		fputs("dock tides: Back did not return to the gear's page\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ENTER); /* Its tile has the keyboard. */
	if (!iht_dock_replaced(s, client, true, px, py)) {
		fputs("dock tides: panel did not open again from the gear's page\n", stderr);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	return iht_dock_wait_dismissal(s, client);
}

static bool go_test_failed(int line)
{
	fprintf(stderr, "Go seat check failed at line %d\n", line);
	return false;
}

bool iht_dock_go_hover_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom)
{
	int x = m->area.x + 20;
	int bar = m->area.y + (bottom ? m->area.h - 16 : 16);
	int inside = m->area.y + (bottom ? m->area.h - 36 : 36);
	for (int pin = 0; pin < 3; pin++) {
		struct tp_wire_surface *popup =
			iht_dock_hover_panel(s, client, pointer, x, bar, inside, 210);
		if (!popup)
			return go_test_failed(__LINE__);
		tp_cursor_warp(s->cursor, &pointer->base, x, inside);
		iht_emit_motion(s, pointer, 0, 0, 211);
		if (!iht_dock_settle(s, client))
			return go_test_failed(__LINE__);
		if (!iht_dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		if (pin == 1) {
			iht_dock_press(s, pointer, x, inside, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 212);
		}
		if (pin == 2)
			iht_dock_key(keyboard, KEY_G);
		if (!iht_dock_park_edge(s, client, pointer, m, bar))
			return go_test_failed(__LINE__);
		if (pin) {
			if (!iht_dock_popup_focused(s, popup))
				return go_test_failed(__LINE__);
			/* Go steps out: the first Esc clears a search. */
			if (pin == 2)
				iht_dock_key(keyboard, KEY_ESC);
			iht_dock_key(keyboard, KEY_ESC);
		}
		if (!iht_dock_wait_dismissal(s, client))
			return go_test_failed(__LINE__);
	}
	return true;
}

/* Move in steps of at most 6 pixels, as a hand does. */
static bool dock_go_glide(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, int from_x, int from_y, int x, int y)
{
	int steps = (abs(x - from_x) > abs(y - from_y) ? abs(x - from_x) : abs(y - from_y)) / 6 + 1;
	for (int i = 0; i <= steps; i++) {
		tp_cursor_warp(s->cursor, &pointer->base, from_x + (x - from_x) * i / steps,
			from_y + (y - from_y) * i / steps);
		iht_emit_motion(s, pointer, 0, 0, 215);
		if (!iht_pump(client, s))
			return false;
	}
	return iht_dock_settle(s, client);
}

/* The right side of the menu below its search field, which has a caret. */
static uint64_t dock_go_list_hash(struct tp_wire_surface *popup)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!iht_dock_surface_pixels(popup, &pixels, &w, &h, &format))
		return 0;
	uint64_t hash = 14695981039346656037u;
	for (int y = h / 4; y < h; y++)
		for (int x = w / 2; x < w; x++)
			hash = (hash ^ pixels[(size_t)w * y + x]) * 1099511628211u;
	free(pixels);
	return hash;
}

/* The menu's corner stays where it is while the pointer goes down the rail.
 * It never shrinks, and Learn, longer than the display, fills the height
 * there is. From a bar at the bottom it has that height from the start,
 * because growing up would move the rail. From System, a move towards the right
 * side crosses Learn and keeps System; a move straight up shows Learn. */
bool iht_dock_go_rail_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom)
{
	int bar = m->area.y + (bottom ? m->area.h - 16 : 16);
	int inside = m->area.y + (bottom ? m->area.h - 36 : 36);
	for (int straight = 0; straight < 2; straight++) {
		struct tp_wire_surface *popup =
			iht_dock_hover_panel(s, client, pointer, m->area.x + 20, bar, inside, 214);
		if (!popup)
			return go_test_failed(__LINE__);
		struct tp_rect box = iht_dock_popup_geometry(popup);
		int left = m->area.x + box.x;
		int top = m->area.y + (bottom ? m->area.h - 34 : 0) + box.y;
		int x = left + GO_RAIL_X, system = top + GO_ROW_Y(GO_SYSTEM);
		int list = left + GO_LIST_X, lock = top + GO_ROW_Y(GO_LOCK);
		if (bottom && !dock_go_glide(s, client, pointer, m->area.x + 20, inside, x, inside))
			return go_test_failed(__LINE__);
		for (int row = 0; row <= GO_SYSTEM; row++) {
			int y = top + GO_ROW_Y(row);
			if (!dock_go_glide(s, client, pointer, x, row ? y - 34 : y - 6, x, y))
				return go_test_failed(__LINE__);
			struct tp_rect now = iht_dock_popup_geometry(popup);
			if (now.x != box.x || now.y != box.y || now.w != box.w || now.h < box.h ||
			    ((bottom || row >= GO_LEARN) && now.h < m->area.h - 34 - 16)) {
				fprintf(stderr, "Go: %dx%d at %d,%d became %dx%d at %d,%d on rail row %d\n",
					box.w, box.h, box.x, box.y, now.w, now.h, now.x, now.y, row);
				return go_test_failed(__LINE__);
			}
		}
		if (straight) {
			/* About is a section to read. A click on it, or on what it
			 * says, must not run its command and close the menu. */
			int about = top + GO_ROW_Y(GO_ABOUT);
			if (!dock_go_glide(s, client, pointer, x, system, x, about))
				return go_test_failed(__LINE__);
			iht_dock_go_click(s, pointer, x, about);
			iht_dock_go_click(s, pointer, list, top + GO_ROW_Y(0));
			if (!iht_dock_settle(s, client) || !iht_dock_popup_focused(s, popup))
				return go_test_failed(__LINE__);
			/* The keys scroll it, though it has no row to pick. */
			uint64_t first = dock_go_list_hash(popup);
			iht_dock_key(keyboard, KEY_PAGEDOWN);
			if (!iht_dock_settle(s, client) || dock_go_list_hash(popup) == first)
				return go_test_failed(__LINE__);
			iht_dock_key(keyboard, KEY_PAGEUP);
			if (!iht_dock_settle(s, client) || dock_go_list_hash(popup) != first ||
			    !dock_go_glide(s, client, pointer, x, about, x, system))
				return go_test_failed(__LINE__);
		}
		if (straight && (!dock_go_glide(s, client, pointer, x, system, x, system - 34) ||
		    !dock_go_glide(s, client, pointer, x, system - 34, list, system - 34)))
			return go_test_failed(__LINE__);
		if (!dock_go_glide(s, client, pointer, straight ? list : x,
			straight ? system - 34 : system, list, lock))
			return go_test_failed(__LINE__);
		/* Lock closes the menu. A row of Learn only leads elsewhere in it. */
		iht_dock_go_click(s, pointer, list, lock);
		if (!straight) {
			if (!iht_dock_wait_dismissal(s, client))
				return go_test_failed(__LINE__);
			continue;
		}
		if (!iht_dock_settle(s, client) || !iht_dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		iht_dock_key(keyboard, KEY_ESC); /* back to Learn */
		if (!iht_dock_settle(s, client) || !iht_dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		iht_dock_key(keyboard, KEY_ESC);
		if (!iht_dock_wait_dismissal(s, client))
			return go_test_failed(__LINE__);
	}
	return true;
}

static bool dock_desktop_open(struct tp_server *s)
{
	/* Open means it holds the keyboard, not only that it is in the scene. */
	struct tp_wire_surface *go = iht_dock_find_layer_surface(s, "org.tamlinux.dock.go");
	return go && tp_native_keyboard_surface(s) == go;
}

bool iht_dock_desktop_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *primary, struct tp_monitor *empty, bool bottom_bar)
{
	int x = empty->area.x + empty->area.w - 4;
	int y = empty->area.y + empty->area.h / 2;
	struct tp_client *app = tp_focused(s);
	if (!app || app->mon != primary)
		return go_test_failed(__LINE__);
	int app_x, app_y;
	if (!app->tp_content ||
		!tp_scene_node_coords(app->tp_content, &app_x, &app_y))
		return go_test_failed(__LINE__);
	/* The test toplevel attaches a 2×2 buffer. */
	app_x++;
	app_y++;
	struct tp_wire_surface *hit = iht_dock_wire_at(s, app_x, app_y);
	if (hit != tp_client_wire_surface(app))
		return go_test_failed(__LINE__);
	for (int trial = 0; trial < 2; trial++) {
		iht_dock_press(s, pointer, x, y, BTN_LEFT);
		iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		/* Moving immediately must not retarget Go to the primary output. */
		tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
		iht_emit_motion(s, pointer, 0, 0, 203);
		for (int i = 0; i < 400 && !dock_desktop_open(s); i++)
			if (!iht_pump(client, s))
				return go_test_failed(__LINE__);
		if (!dock_desktop_open(s) ||
		    !iht_dock_layer_on_monitor(iht_dock_find_layer_surface(s, "org.tamlinux.dock.go"), empty))
			return go_test_failed(__LINE__);
		if (trial == 0) {
			/* The short display compresses Go to the usable height. */
			int inside = empty->area.y + empty->area.h - (bottom_bar ? 36 : 2);
			/* The initial layer configure uses the work area. Wait for the
			 * full-output configure after the non-reserving zone applies. */
			struct tp_wire_surface *surface = iht_dock_find_layer_surface(s, "org.tamlinux.dock.go");
			for (int i = 0; i < 200 && (!surface || tp_wire_surface_current(surface)->height != empty->area.h); i++) {
				if (!iht_pump(client, s))
					return go_test_failed(__LINE__);
				surface = iht_dock_find_layer_surface(s, "org.tamlinux.dock.go");
			}
			if (!surface || tp_wire_surface_current(surface)->height != empty->area.h)
				return go_test_failed(__LINE__);
			iht_dock_press(s, pointer, x, inside, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			if (!iht_dock_settle(s, client))
				return go_test_failed(__LINE__);
			if (!dock_desktop_open(s))
				return go_test_failed(__LINE__);
			unsigned buttons = client->pointer_buttons;
			iht_dock_press(s, pointer, app_x, app_y, BTN_LEFT);
			iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
			if (!iht_dock_wait_dismissal(s, client) || client->pointer_buttons != buttons)
				return go_test_failed(__LINE__);
		} else {
			/* Exclusive layer focus selects its output when it maps.
			 * Move back to the app output before testing focus return. */
			tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
			iht_emit_motion(s, pointer, 0, 0, 207);
			iht_dock_key(keyboard, KEY_ESC);
		}
		if (!iht_dock_wait_dismissal(s, client) || dock_desktop_open(s))
			return go_test_failed(__LINE__);
	}
	iht_dock_press(s, pointer, app_x, app_y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	if (!iht_dock_settle(s, client))
		return go_test_failed(__LINE__);
	if (dock_desktop_open(s))
		return go_test_failed(__LINE__);

	/* Go fits below the original click on the wide display and shifts left
	 * at the right edge. Probe just inside and just above the expected card. */
	x = primary->area.x + primary->area.w - 4;
	y = primary->area.y + 100;
	iht_dock_press(s, pointer, x, y, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	struct tp_wire_surface *go_surface = NULL;
		for (int i = 0; i < 400; i++) {
			go_surface = iht_dock_find_layer_surface(s, "org.tamlinux.dock.go");
			if (go_surface && tp_wire_surface_current(go_surface)->height == primary->area.h)
				break;
			if (!iht_pump(client, s))
				return go_test_failed(__LINE__);
		}
	if (!dock_desktop_open(s) ||
	    !iht_dock_layer_on_monitor(iht_dock_find_layer_surface(s, "org.tamlinux.dock.go"), primary))
		return go_test_failed(__LINE__);
	iht_dock_press(s, pointer, x, y + 499, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
	if (!iht_dock_settle(s, client))
		return go_test_failed(__LINE__);
	if (!dock_desktop_open(s))
		return go_test_failed(__LINE__);
	iht_dock_press(s, pointer, x, y - 1, BTN_LEFT);
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 210);
	return iht_dock_wait_dismissal(s, client) && !dock_desktop_open(s);
}

static bool dock_reserved(struct tp_monitor *m, bool bottom)
{
	return m->area.h - m->usable.h == 34 &&
		m->usable.y - m->area.y == (bottom ? 0 : 34);
}

/* Meta+left drag the real dock from one edge to the other. */
bool iht_dock_drag_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, struct tp_monitor *other, const char *layout, bool bottom)
{
	int x = m->area.x + 1;
	int from_y = m->area.y + (bottom ? m->area.h - 10 : 10);
	int to_y = m->area.y + (bottom ? 10 : m->area.h - 10);
	struct tp_wire_surface *bar = iht_dock_layer_ancestor(iht_dock_wire_at(s, x, from_y));
	if (!bar || !dock_reserved(m, bottom) || !dock_reserved(other, bottom))
		return false;

	/* An open Go menu closes when the drag starts. */
	iht_dock_press(s, pointer, x, from_y, BTN_LEFT);
	for (int i = 0; i < 200 && !tp_native_grab_window(s); i++)
		if (!iht_pump(client, s)) return false;
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	if (!tp_native_grab_window(s))
		return false;
	iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
	iht_dock_press(s, pointer, x, from_y, BTN_LEFT);
	if (s->grab.mode != TP_GRAB_BAR || tp_native_grab_window(s)) {
		fputs("dock drag: did not start\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, to_y);
	iht_emit_motion(s, pointer, 0, 0, 204);
	for (int i = 0; i < 20; i++)
		if (!iht_pump(client, s)) return false;
	if (!dock_reserved(m, bottom))
		return false;
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
	iht_send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 206);

	/* The windows make room once: the space is never given up in between. */
	for (int i = 0; i < 5000 && !(dock_reserved(m, !bottom) &&
			dock_reserved(other, !bottom)); i++) {
		if (!iht_pump(client, s)) return false;
		if (m->usable.h != m->area.h - 34 || other->usable.h != other->area.h - 34) {
			fputs("dock drag: the bar closed on its way\n", stderr);
			return false;
		}
		usleep(1000);
	}
	if (!dock_reserved(m, !bottom) || !dock_reserved(other, !bottom) ||
	    iht_dock_layer_ancestor(iht_dock_wire_at(s, x, to_y)) != bar) {
		fputs("dock drag: the bar did not arrive\n", stderr);
		return false;
	}
	char saved[4096] = {0};
	FILE *file = fopen(layout, "r");
	if (!file)
		return false;
	size_t length = fread(saved, 1, sizeof(saved) - 1, file);
	fclose(file);
	if (!length || !strstr(saved, bottom ? "\"position\": \"top\"" : "\"position\": \"bottom\"")) {
		fprintf(stderr, "dock drag: saved %s\n", saved);
		return false;
	}

	/* Its menu now opens the other way. */
	iht_dock_press(s, pointer, x, to_y, BTN_LEFT);
	struct tp_wire_surface *popup = NULL;
	int popup_y = m->area.y + (bottom ? 39 : m->area.h - 39);
	for (int i = 0; i < 200 && !popup; i++) {
		if (!iht_pump(client, s)) return false;
		popup = iht_dock_popup_at(s, x, popup_y);
	}
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	struct tp_rect box = iht_dock_popup_geometry(popup);
	if (!popup || (bottom ? box.y != 34 : box.y != -box.h)) {
		fprintf(stderr, "dock drag: menu %d at %d\n", popup != NULL, box.y);
		return false;
	}
	iht_dock_key(keyboard, KEY_ESC);
	for (int i = 0; i < 900 && tp_native_grab_window(s); i++)
		if (!iht_pump(client, s)) return false;
	return !tp_native_grab_window(s);
}
