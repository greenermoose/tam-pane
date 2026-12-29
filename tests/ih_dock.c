/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

struct tp_wire_surface *iht_dock_wire_at(struct tp_server *s, int x, int y)
{
	for (int layer = TP_LAYER_LOCK; layer >= TP_LAYER_BACKGROUND; layer--) {
		if (!s->layer_enabled[layer])
			continue;
		for (int a = 0; a < 2; a++) {
			struct tp_scene_hit hit = {0};
			if (tp_scene_anchored_at(s, layer,
					a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
					x, y, &hit) && hit.wire_surface)
				return hit.wire_surface;
		}
	}
	return NULL;
}

bool iht_dock_wire_is_popup(struct tp_wire_surface *w)
{
	struct tp_wire_window *win = w ? tp_wire_surface_window(w) : NULL;
	return win && tp_wire_window_current(win)->role == TP_WIRE_POPUP;
}

/* The panel an applet of the dock opens is a layer surface, not a popup. */
const struct tp_wire_layer_state *iht_dock_applet_panel(struct tp_wire_surface *w)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	const struct tp_wire_layer_state *st = layer ? tp_wire_layer_current(layer) : NULL;
	return st && st->name && !strncmp(st->name, "org.tamlinux.lets.", 18) ? st : NULL;
}

/* Relative to the bar, for a popup and an applet's panel alike. */
struct tp_rect iht_dock_popup_geometry(struct tp_wire_surface *popup)
{
	const struct tp_wire_layer_state *st = iht_dock_applet_panel(popup);
	if (st && st->mapped && st->output) {
		const struct tp_wire_output_state *o = tp_wire_output_current(st->output);
		const int bar = st->anchor & 2 /* bottom */ ?
			o->y + o->logical_height - 34 : o->y;
		return (struct tp_rect){.x = st->box.x - o->x, .y = st->box.y - bar,
			.w = st->box.width, .h = st->box.height};
	}
	struct tp_wire_window *win = popup ? tp_wire_surface_window(popup) : NULL;
	if (!win)
		return (struct tp_rect){0};
	struct tp_wire_shell_box b = tp_wire_window_current(win)->popup;
	return (struct tp_rect){.x = b.x, .y = b.y, .w = b.width, .h = b.height};
}

bool iht_dock_wire_input_nonempty(struct tp_wire_surface *w)
{
	const struct tp_region *input = tp_wire_surface_current(w)->input;
	return !input || tp_region_not_empty(input);
}

uint32_t iht_dock_wire_seq(struct tp_wire_surface *w)
{
	return (uint32_t)tp_wire_surface_current(w)->attachment;
}

struct tp_wire_surface *iht_dock_layer_ancestor(struct tp_wire_surface *w)
{
	for (; w; w = tp_wire_surface_parent(w))
		if (tp_wire_surface_layer(w))
			return w;
	return NULL;
}

/* Copies the scene's own snapshot, which is what gets drawn. The server
 * releases the client's buffer as soon as it has taken that snapshot. */
bool iht_dock_surface_pixels(struct tp_wire_surface *w, uint32_t **out,
	int *out_w, int *out_h, uint32_t *out_fmt)
{
	struct surface_tree *tree = w ? tp_wire_surface_data(w) : NULL;
	struct tp_hw_buffer *buffer = tree ? tp_scene_node_buffer(tree->buffer) : NULL;
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	if (!buffer || !tp_hw_buffer_begin_data_ptr_access(buffer,
			TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride))
		return false;
	size_t row = (size_t)buffer->width * 4;
	uint32_t *px = malloc(row * (size_t)buffer->height);
	for (int y = 0; px && y < buffer->height; y++)
		memcpy((char *)px + row * (size_t)y, (const char *)data + stride * (size_t)y, row);
	tp_hw_buffer_end_data_ptr_access(buffer);
	if (!px)
		return false;
	*out = px;
	*out_w = buffer->width;
	*out_h = buffer->height;
	*out_fmt = format;
	return true;
}

struct dock_popup_search {
	struct tp_wire_surface *found;
	struct tp_wire_surface *parent;
};

static void dock_popup_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_popup_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	struct tp_wire_window *win = w ? tp_wire_surface_window(w) : NULL;
	/* Production popup surfaces carry no surface parent; match via
	 * the window state's parent window surface. */
	struct tp_wire_window *pwin = win ? tp_wire_window_current(win)->parent : NULL;
	if (!sr->found && pwin &&
	    tp_wire_window_current(win)->role == TP_WIRE_POPUP &&
	    tp_wire_window_surface(pwin) == sr->parent)
		sr->found = w;
}

struct tp_wire_surface *iht_dock_find_popup_of(struct tp_client *c)
{
	struct dock_popup_search sr = {.parent = tp_client_wire_surface(c)};
	/* Production popups anchor under the parent client's tp_popups
	 * tree, not inside its content tree. */
	if (c->tp_popups)
		tp_scene_visit_node(c->tp_popups, 0, 0, dock_popup_leaf, &sr);
	return sr.found;
}

struct tp_wire_surface *iht_dock_popup_at(struct tp_server *s, int x, int y)
{
	struct tp_wire_surface *w = iht_dock_wire_at(s, x, y);
	return w && (iht_dock_wire_is_popup(w) || iht_dock_applet_panel(w)) ? w : NULL;
}

void iht_dock_press(struct tp_server *s, struct tp_hw_pointer *pointer,
	int x, int y, unsigned button)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	iht_emit_motion(s, pointer, 0, 0, 200);
	iht_emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_PRESSED, 201);
}


/* Park the pointer on the bar's leading edge piece: every row variant
 * starts with one, it never matches a panel widget, and panels never cover
 * the bar, so an ephemeral popup always closes out its grace here. Pinned
 * popups stay open; closure is asserted separately. */
bool iht_dock_park_edge(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, int bar_y)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + 1, bar_y);
	iht_emit_motion(s, pointer, 0, 0, 197);
	return iht_dock_settle(s, client);
}

bool iht_dock_popup_focused(struct tp_server *s, struct tp_wire_surface *popup)
{
	return popup && tp_native_keyboard_surface(s) == popup && (iht_dock_applet_panel(popup) ||
		tp_native_grab_window(s) == tp_wire_surface_window(popup));
}

/* Hover the bar widget at (x, y) through the hover dwell and return the
 * mapped, focused grabbing panel popup, or NULL. Probes (x, inside), which
 * the panel covers. The popup must have a seat grab, keyboard focus and a
 * configured geometry: a scene node exists before its first map. */
struct tp_wire_surface *iht_dock_hover_panel(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	int x, int y, int inside, uint32_t time)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	iht_emit_motion(s, pointer, 0, 0, time);
	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 500; i++) {
		if (!iht_pump(client, s))
			return NULL;
		struct tp_wire_surface *at = iht_dock_popup_at(s, x, inside);
		if (at && iht_dock_popup_geometry(at).w > 0 &&
		    iht_dock_popup_focused(s, at) &&
		    iht_dock_wire_input_nonempty(at)) {
			popup = at;
			break;
		}
	}
	return popup;
}

bool iht_dock_layout(const char *path, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\"}\n", bottom ? "bottom" : "top");
	return fclose(file) == 0;
}


void iht_dock_key(struct tp_hw_keyboard *keyboard, uint32_t code)
{
	iht_send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_PRESSED, 205);
	iht_send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_RELEASED, 206);
}

bool iht_dock_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *popup, int x, int y, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!iht_pump(client, s) || iht_dock_popup_at(s, x, y) != popup)
			return false;
		if (iht_dock_wire_seq(popup) != seq)
			return true;
	}
	return false;
}

/* A bar with id and more pinned programs than any display here has room for. */
bool iht_dock_crowded_layout(const char *path, const char *id, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"%s\"",
		bottom ? "bottom" : "top", id);
	for (int i = 0; i < 18; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("],\"center\":[\"fred.clock\"],\"right\":[\"fred.tamversion\"]}}\n", file);
	return fclose(file) == 0;
}

/* Press the gear, at the right end of the bar. */
struct tp_wire_surface *iht_dock_open_at(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	struct tp_monitor *m, bool bottom, int *x, int *y)
{
	*x = m->area.x + m->area.w - 20;
	*y = m->area.y + (bottom ? m->area.h - 39 : 39);
	int bar_y = m->area.y + (bottom ? m->area.h - 15 : 15);
	struct tp_wire_surface *surface = NULL;
	for (int i = 0; i < 200; i++) {
		surface = iht_dock_wire_at(s, *x, bar_y);
		if (surface && iht_dock_layer_ancestor(surface) &&
		    tp_wire_surface_current(surface)->width == m->area.w)
			break;
		if (!iht_pump(client, s))
			return NULL;
	}
	if (!surface || !iht_dock_layer_ancestor(surface) ||
	    tp_wire_surface_current(surface)->width != m->area.w)
		return NULL;
	iht_dock_press(s, pointer, *x, bar_y, BTN_LEFT);
	struct tp_wire_surface *popup = NULL;
	for (int i = 0; i < 200 && !popup; i++) {
		if (!iht_pump(client, s))
			break;
		popup = iht_dock_popup_at(s, *x, *y);
	}
	iht_emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	return popup;
}

bool iht_dock_wait_dismissal(struct tp_server *s, struct test_client *client)
{
	for (int i = 0; i < 900; i++) {
		/* The client's view lags until it reads the leave event, so the
		 * server must have handed the keyboard back as well. */
		if (!tp_native_grab_window(s) && client->keyboard_focus == client->windows[0].surface &&
		    tp_native_keyboard_surface(s) == tp_client_wire_surface(tp_focused(s)))
			return true;
		if (!iht_pump(client, s))
			break;
	}
	return false;
}


/* The gear's page, by pointer and keyboard. */
bool iht_dock_gear_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *narrow, struct tp_monitor *wide, bool bottom)
{
	int x, y;
	struct tp_wire_surface *popup = iht_dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup || tp_native_keyboard_surface(s) != popup) {
		fprintf(stderr, "gear: no focused popup (mapped %d)\n", popup != NULL);
		return false;
	}
	struct tp_rect geometry = iht_dock_popup_geometry(popup);
	if (geometry.x < 0 || geometry.x + geometry.w > narrow->area.w ||
	    (bottom ? geometry.y != -geometry.h : geometry.y != 34)) {
		fprintf(stderr, "gear: popup geometry %d,%d %dx%d\n",
			geometry.x, geometry.y, geometry.w, geometry.h);
		return false;
	}
	if (!iht_dock_settle(s, client))
		return false;
	/* Focus runs from the network through the final pin, including rows
	 * out of sight. */
	for (int i = 0; i < 20; i++) {
		uint32_t seq = iht_dock_wire_seq(popup);
		iht_dock_key(keyboard, KEY_TAB);
		if (!iht_dock_redrawn(s, client, popup, x, y, seq)) {
			fprintf(stderr, "gear: Tab %d did not move focus\n", i + 1);
			return false;
		}
	}
	iht_dock_key(keyboard, KEY_ESC);
	if (!iht_dock_wait_dismissal(s, client)) {
		fprintf(stderr, "gear: Escape did not restore focus\n");
		return false;
	}
	popup = iht_dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup || !iht_dock_settle(s, client)) {
		fprintf(stderr, "gear: did not reopen\n");
		return false;
	}
	/* Enter opens the network, and Enter on Back returns, in one popup. */
	for (int i = 0; i < 2; i++) {
		uint32_t seq = iht_dock_wire_seq(popup);
		iht_dock_key(keyboard, KEY_ENTER);
		if (!iht_dock_redrawn(s, client, popup, x, y, seq) || !iht_dock_settle(s, client)) {
			fprintf(stderr, "gear: Enter %d did nothing\n", i + 1);
			return false;
		}
	}
	/* A click on the first More opens the network too. */
	geometry = iht_dock_popup_geometry(popup);
	uint32_t seq = iht_dock_wire_seq(popup);
	iht_dock_click_in(s, pointer, popup, narrow, geometry.w - 46, 35);
	if (!iht_dock_redrawn(s, client, popup, x, y, seq) || !iht_dock_settle(s, client) ||
	    iht_dock_ask(s, client, "systemBack", "page") != 1) {
		fprintf(stderr, "gear: a click on More did not open the network\n");
		return false;
	}

	/* Widen while the popup is open, then prove that the gear is at the end
	 * of both bars. */
	if (!tp_monitor_set_mode(s, narrow->output->name, 1600, 480, 0, NULL, 0) ||
	    !iht_dock_wait_dismissal(s, client)) {
		fprintf(stderr, "gear: resize did not close the popup and return focus\n");
		return false;
	}
	struct tp_monitor *outputs[] = { narrow, wide };
	for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
		popup = iht_dock_open_at(s, client, pointer, outputs[i], bottom, &x, &y);
		if (!popup || !iht_dock_settle(s, client) ||
		    iht_dock_ask_with(s, client, "systemPick", "Network", "panel") != 1) {
			fprintf(stderr, "gear: no page on %s after widening\n",
				outputs[i]->output->name);
			return false;
		}
		iht_dock_key(keyboard, KEY_ESC);
		if (!iht_dock_wait_dismissal(s, client))
			return false;
		/* Resting on it opens the page too, and moving off closes it. */
		int bar_y = outputs[i]->area.y + (bottom ? outputs[i]->area.h - 15 : 15);
		if (!iht_dock_park_edge(s, client, pointer, outputs[i], bar_y) ||
		    !iht_dock_hover_panel(s, client, pointer, x, bar_y, y, 207) ||
		    !iht_dock_park_edge(s, client, pointer, outputs[i], bar_y) ||
		    !iht_dock_wait_dismissal(s, client)) {
			fprintf(stderr, "gear: hover failed on %s\n", outputs[i]->output->name);
			return false;
		}
	}
	return tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0);
}

/* Open the gear's page on a bar with no room for the applet id, then the
 * applet's panel from the page. */
struct tp_wire_surface *iht_dock_applet_from_gear(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer, struct tp_monitor *m,
	const char *layout, const char *id, const char *name, bool bottom, int *x, int *y)
{
	if (!iht_dock_crowded_layout(layout, id, bottom) || !iht_dock_reload(s, client))
		return NULL;
	struct tp_wire_surface *popup = iht_dock_open_at(s, client, pointer, m, bottom, x, y);
	if (!popup || tp_native_grab_window(s) != tp_wire_surface_window(popup) ||
	    !iht_dock_settle(s, client)) {
		fprintf(stderr, "%s: the gear's page did not open\n", id);
		return NULL;
	}
	if (iht_dock_ask_with(s, client, "systemPick", name, "applet") != 1) {
		fprintf(stderr, "%s: the gear's page does not have it\n", id);
		return NULL;
	}
	popup = iht_dock_replaced(s, client, true, *x, *y);
	if (!popup)
		fprintf(stderr, "%s: no panel from the gear's page\n", id);
	return popup;
}

bool iht_dock_layer_on_monitor(struct tp_wire_surface *w, struct tp_monitor *m)
{
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	struct tp_wire_output *wo = layer ? tp_wire_layer_current(layer)->output : NULL;
	const char *name = wo ? tp_wire_output_current(wo)->name : NULL;
	return name && m->output && !strcmp(name, m->output->name);
}

struct dock_menu_search {
	struct tp_wire_surface *found;
	const char *name;
};

static void dock_menu_leaf(struct tp_scene_node *leaf, int lx, int ly, void *data)
{
	(void)lx;
	(void)ly;
	struct dock_menu_search *sr = data;
	struct tp_wire_surface *w = tp_scene_node_wire_surface(leaf);
	struct tp_wire_layer *layer = w ? tp_wire_surface_layer(w) : NULL;
	if (sr->found || !layer)
		return;
	const struct tp_wire_layer_state *st = tp_wire_layer_current(layer);
	if (st->mapped && st->name && !strcmp(st->name, sr->name))
		sr->found = w;
}

struct tp_wire_surface *iht_dock_find_layer_surface(struct tp_server *s,
	const char *name)
{
	struct dock_menu_search sr = {.name = name};
	for (int layer = TP_LAYER_BACKGROUND; layer < TP_LAYER_COUNT && !sr.found; layer++)
		for (int a = 0; a < 2 && !sr.found; a++)
			tp_scene_visit_anchored(s, layer,
				a ? TP_SCENE_ANCHOR_BEFORE : TP_SCENE_ANCHOR_AFTER,
				dock_menu_leaf, &sr);
	return sr.found;
}

struct tp_wire_surface *iht_dock_menu_layer(struct tp_server *s)
{
	return iht_dock_find_layer_surface(s, "org.tamlinux.dock.menu");
}

bool iht_dock_overlay_pixels(struct tp_wire_surface *layer)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!iht_dock_surface_pixels(layer, &pixels, &w, &h, &format))
		return false;
	const uint32_t *row = pixels + (size_t)w * (h / 2);
	bool ok = format == DRM_FORMAT_ARGB8888 && row[0] == 0 &&
		(row[w / 2] >> 24) == 255;
	free(pixels);
	return ok;
}

bool iht_dock_layer_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *layer, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!iht_pump(client, s) || iht_dock_menu_layer(s) != layer)
			return false;
		if (iht_dock_wire_seq(layer) != seq)
			return true;
	}
	return false;
}

void iht_dock_chord(struct tp_hw_keyboard *keyboard, uint32_t mod, uint32_t key)
{
	iht_send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
	iht_dock_key(keyboard, key);
	iht_send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
}

struct tp_rect iht_dock_card_vertical_bounds(struct tp_wire_surface *surface)
{
	uint32_t *pixels = NULL;
	int w = 0, h = 0;
	uint32_t format = 0;
	if (!iht_dock_surface_pixels(surface, &pixels, &w, &h, &format))
		return (struct tp_rect){0};
	int top = h, end = 0;
	if (format == DRM_FORMAT_ARGB8888) {
		for (int y = 0; y < h; y++) {
			const uint32_t *row = pixels + (size_t)w * y;
			if ((row[w / 2] >> 24) == 255) {
				if (top == h)
					top = y;
				end = y + 1;
			}
		}
	}
	free(pixels);
	int height = tp_wire_surface_current(surface)->height;
	struct tp_rect bounds = {0};
	if (end > top) {
		bounds.y = top * height / h;
		bounds.h = (end - top) * height / h;
	}
	return bounds;
}
