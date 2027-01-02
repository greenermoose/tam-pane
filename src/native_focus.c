/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native_scene_private.h"

void tp_ns_update_ime_geometry(struct tp_native_scene *scene,
	struct tp_wire_surface *target) {
	struct surface_tree *tree = tp_wire_surface_data(target);
	struct tp_rect visible = {0};
	int x, y;
	if (!tree || !tp_ns_surface_visible(target, &visible.x, &visible.y) ||
		!tp_scene_node_coords(tree->content, &x, &y)) {
		tp_wire_ime_geometry(target, 0, 0, NULL);
		return;
	}
	tp_scene_node_wh(tree->buffer, &visible.w, &visible.h);
	struct native_output *entry, *best = NULL;
	int64_t best_area = 0;
	tp_list_for_each(entry, &scene->outputs, link) {
		struct tp_rect area = entry->monitor->area, hit;
		if (!entry->monitor->output->enabled ||
			!tp_rect_intersection(&hit, &visible, &area))
			continue;
		int64_t overlap = (int64_t)hit.w * hit.h;
		if (overlap > best_area) {
			best = entry;
			best_area = overlap;
		}
	}
	if (!best) {
		tp_wire_ime_geometry(target, x, y, NULL);
		return;
	}
	struct tp_rect area = best->monitor->area;
	tp_wire_ime_geometry(target, x, y,
		&(struct tp_wire_shell_box){area.x, area.y, area.w, area.h});
}

void tp_ns_keyboard_focus(struct tp_native_scene *scene) {
	struct tp_wire_surface *target = scene->grab ? tp_wire_window_surface(scene->grab) :
		scene->keyboard;
	int x, y;
	if (scene->grab && !tp_ns_surface_visible(target, &x, &y))
		target = scene->keyboard;
	/* A layer that held the keyboard has closed: return it to the window. */
	if (!tp_ns_surface_visible(target, &x, &y))
		target = scene->server->native_public ?
			tp_client_wire_surface(tp_focused(scene->server)) : NULL;
	if (!tp_ns_surface_visible(target, &x, &y))
		target = NULL;
	if (!scene->server->locked && !scene->finishing)
		target = tp_wire_layer_keyboard_focus(scene->display, target);
	else
		target = !scene->finishing && scene->server->native_lock ?
			tp_ns_lock_keyboard(scene) : NULL;
	struct tp_server *s = scene->server;
	bool had_focus = scene->owns_keyboard;
	scene->owns_keyboard = target != NULL && !tp_list_empty(&s->keyboards);
	bool route_ime = scene->owns_keyboard && !s->locked;
	if (!route_ime)
		tp_wire_seat_set_ime_routing(scene->seat, false);
	tp_wire_seat_keyboard_focus(scene->seat, scene->owns_keyboard ? target : NULL);
	if (route_ime)
		tp_wire_seat_set_ime_routing(scene->seat, true);
	struct tp_wire_surface *ime_focus = route_ime ? target : NULL;
	if (ime_focus && ime_focus != scene->ime_focus)
		tp_ns_update_ime_geometry(scene, ime_focus);
	scene->ime_focus = ime_focus;
	if (!s->native_public && had_focus && !scene->owns_keyboard && !s->locked && !s->stopping)
		tp_focus_refresh(s);
	tp_ns_publish_desktop_windows(scene);
}

void tp_native_focus_client(struct tp_server *s, struct tp_client *c) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene && s->native_public && !scene->finishing) {
		scene->keyboard = tp_client_wire_surface(c);
		tp_ns_schedule_sync(scene);
	}
}

void tp_ns_layer_focus_changed(void *data) {
	tp_ns_schedule_sync(data);
}

/* A panel that took the keyboard and then asks only on demand keeps it, until
 * a press or a command gives it to something else. The pointer passing over a
 * window does not count (tp_native_pointer_busy). */
void tp_ns_layer_yielded(struct tp_wire_layer *layer, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	if (tp_wire_seat_keyboard_focused(scene->display) == surface)
		scene->keyboard = scene->panel = surface;
}

void tp_ns_grab_changed(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	scene->grab = window;
	tp_ns_schedule_sync(scene);
}

void tp_ns_select_layer_output(struct tp_native_scene *scene) {
	struct native_output *selected = tp_ns_find_output(scene, scene->server->selmon);
	if (!selected)
		selected = scene->placement;
	tp_wire_layer_selected_output(scene->display, selected ? selected->wire : NULL);
}

static int32_t fixed(double value) {
	double scaled = value * 256.0;
	if (scaled > INT32_MAX)
		return INT32_MAX;
	if (scaled < INT32_MIN)
		return INT32_MIN;
	return (int32_t)llround(scaled);
}

static struct tp_wire_surface *pointer_hit_at(struct tp_native_scene *scene,
	double px, double py, double *x, double *y) {
	struct tp_server *s = scene->server;
	if ((s->locked && !s->native_lock) || s->grab.mode != TP_GRAB_NONE)
		return NULL;
	if (!tp_monitor_at(s, px, py))
		return NULL;
	for (int layer = TP_LAYER_LOCK; layer >= (s->locked ? TP_LAYER_LOCK : TP_LAYER_BACKGROUND); --layer) {
		if (!s->layer_enabled[layer])
			continue;
		struct tp_scene_hit hit;
		if (tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_AFTER, px, py, &hit) ||
			tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_BEFORE, px, py, &hit)) {
			*x = hit.sx;
			*y = hit.sy;
			return hit.wire_surface;
		}
	}
	return NULL;
}

static struct tp_wire_surface *pointer_hit(struct tp_native_scene *scene, double *x, double *y) {
	struct tp_cursor *cursor = scene->server->cursor;
	return pointer_hit_at(scene, cursor->x, cursor->y, x, y);
}

/* The role and buffer have both moved. Check the new position against the
 * actual scene, including clipping, output edges and intervening surfaces. */
void tp_ns_preserve_panel_hover(struct tp_native_scene *scene, struct tp_wire_surface *surface) {
	double x, y;
	if (!tp_wire_seat_resize_hover(scene->seat, surface, &x, &y))
		return;
	struct tp_server *s = scene->server;
	struct tp_wire_window *popup = tp_wire_surface_window(surface);
	bool panel_popup = popup && popup == scene->grab && tp_wire_window_current(popup)->layer_parent;
	int lx, ly;
	if ((!panel_popup && surface != scene->panel) || s->locked || scene->button_count ||
	    scene->dragging || scene->pointer != surface || !tp_ns_surface_visible(surface, &lx, &ly))
		return;
	double px = lx + x, py = ly + y;
	if (tp_monitor_at(s, px, py) != tp_monitor_at(s, s->cursor->x, s->cursor->y) ||
	    pointer_hit_at(scene, px, py, &x, &y) != surface ||
	    !tp_cursor_warp(s->cursor, NULL, px, py))
		return;
	tp_native_pointer_motion(s, (uint32_t)tam_monotonic_ms());
	tp_native_pointer_frame(s);
}

/* Move the seat pointer onto a keyboard-focused native surface when requested
 * by a privileged client (tam_pointer_warp_v1). */
void tp_ns_warp_pointer(struct tp_wire_surface *surface, double x, double y, void *data) {
	struct tp_native_scene *scene = data;
	if (!scene || !surface)
		return;
	struct tp_server *s = scene->server;
	int lx, ly;
	if (s->locked || scene->finishing || scene->button_count || scene->dragging ||
	    surface != tp_wire_seat_keyboard_focused(scene->display) ||
	    !tp_ns_surface_visible(surface, &lx, &ly))
		return;
	const struct tp_wire_surface_state *st = tp_wire_surface_current(surface);
	if (!st || x < 0 || y < 0 || x >= st->width || y >= st->height)
		return;
	double px = lx + x, py = ly + y, hx = 0, hy = 0;
	struct tp_monitor *m = tp_monitor_at(s, px, py);
	if (!m || pointer_hit_at(scene, px, py, &hx, &hy) != surface ||
	    !tp_cursor_warp(s->cursor, NULL, px, py))
		return;
	if (s->cursor)
		s->cursor_mon = m;
	tp_native_pointer_motion(s, (uint32_t)tam_monotonic_ms());
	tp_native_pointer_frame(s);
}

/* Whether an on-demand panel still has the keyboard it took when it opened. */
static bool panel_holds_keyboard(const struct tp_native_scene *scene) {
	const struct tp_wire_layer *layer = scene->panel && scene->panel == scene->keyboard ?
		tp_wire_surface_layer(scene->panel) : NULL;
	const struct tp_wire_layer_state *state = layer ? tp_wire_layer_current(layer) : NULL;
	return state && state->mapped && state->keyboard != 0;
}

/* A press at the cursor lands on the desktop when no native surface above
 * the background layer is under it and no popup grab would take the press.
 * Legacy tp_client_at cannot see native layer surfaces or popups (B48). */
bool tp_native_pointer_busy(const struct tp_server *s) {
	const struct tp_native_scene *scene = s->native_scene;
	return scene && (scene->grab || tp_wire_seat_buttons_held(scene->seat) ||
		panel_holds_keyboard(scene));
}

bool tp_native_desktop_at(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing || scene->grab || scene->dragging)
		return false;
	for (int layer = TP_LAYER_LOCK; layer > TP_LAYER_BACKGROUND; --layer) {
		if (!s->layer_enabled[layer])
			continue;
		struct tp_scene_hit hit;
		if ((tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_AFTER, s->cursor->x,
				s->cursor->y, &hit) && hit.wire_surface) ||
			(tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_BEFORE, s->cursor->x,
				s->cursor->y, &hit) && hit.wire_surface))
			return false;
	}
	return true;
}

/* The layer surface at the pointer, itself or through a popup of it. */
static struct tp_wire_surface *layer_at(struct tp_native_scene *scene) {
	double x, y;
	struct tp_wire_surface *surface = pointer_hit(scene, &x, &y);
	while (surface && !tp_wire_surface_layer(surface))
		surface = tp_wire_surface_parent(surface);
	return surface;
}

bool tp_native_layer_at(struct tp_server *s) {
	return s->native_scene && !s->native_scene->finishing && layer_at(s->native_scene);
}

bool tp_native_panel_open(const struct tp_server *s) {
	return s->native_scene && panel_holds_keyboard(s->native_scene);
}

void tp_native_panel_dismiss(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	scene->panel = NULL;
	scene->keyboard = tp_client_wire_surface(tp_focused(s));
	tp_ns_keyboard_focus(scene);
}

bool tp_native_bar_at(struct tp_server *s, struct tp_native_bar *bar) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing || scene->dragging || s->locked)
		return false;
	struct tp_wire_surface *surface = layer_at(scene);
	if (!surface)
		return false;
	const struct tp_wire_layer_state *state =
		tp_wire_layer_current(tp_wire_surface_layer(surface));
	struct native_output *output = tp_ns_find_wire_output(scene, state->output);
	const uint32_t top = 1, bottom = 2;
	uint32_t edge = state->anchor & (top | bottom);
	if (!output || !state->mapped || !state->visible ||
		(edge != top && edge != bottom) ||
		state->box.width + state->margin[1] + state->margin[3] <
			output->monitor->area.w)
		return false;
	*bar = (struct tp_native_bar){
		.surface = surface, .monitor = output->monitor, .name = state->name,
		.x = state->box.x, .y = state->box.y,
		.w = state->box.width, .h = state->box.height,
		.bottom = edge == bottom,
	};
	return true;
}

bool tp_native_bar_hold(struct tp_server *s, uint32_t time) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene->button_count)
		return false;
	if (scene->grab)
		tp_wire_popup_dismiss(scene->grab);
	/* The grab hides every surface from pointer_hit, so this sends leave. */
	tp_native_pointer_motion(s, time);
	return true;
}

void tp_native_bar_draw_at(struct tp_server *s, struct tp_wire_surface *surface,
	int32_t y) {
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!s->native_scene || !tree)
		return;
	int old_x, old_y;
	tp_scene_node_position(tree->outer, &old_x, &old_y);
	if (y == old_y)
		return;
	tp_scene_node_set_position(tree->outer, old_x, y, NULL, NULL);
	tp_ns_schedule_sync(s->native_scene);
}

bool tp_native_pointer_motion(struct tp_server *s, uint32_t time) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing)
		return false;
	double x = 0, y = 0;
	int lx, ly;
	struct tp_wire_surface *hit = NULL;
	if (scene->button_count && !scene->drag_buttons) {
		if ((!s->locked || s->native_lock) && tp_ns_surface_visible(scene->pointer, &lx, &ly)) {
			hit = scene->pointer;
			x = s->cursor->x - lx;
			y = s->cursor->y - ly;
		}
	} else {
		hit = pointer_hit(scene, &x, &y);
	}
	scene->pointer = scene->dragging ? NULL : hit;
	tp_wire_seat_pointer_focus(scene->seat, hit, fixed(x), fixed(y));
	tp_ns_select_layer_output(scene);
	if (scene->dragging) {
		tp_ns_position_drag_icon(scene);
		if (hit)
			tp_wire_seat_motion(scene->seat, time, fixed(x), fixed(y));
		return true;
	}
	if (!hit)
		return false;
	tp_wire_seat_motion(scene->seat, time, fixed(x), fixed(y));
	if (scene->cursor_surface) {
		struct surface_tree *cursor = tp_wire_surface_data(scene->cursor_surface);
		if (cursor)
			tp_ns_sync_membership(scene, cursor);
	}
	return true;
}

static bool hits_ime_popup(struct tp_native_scene *scene, struct surface_tree *tree) {
	for (struct tp_scene_node *node = tree ? tree->outer : NULL;
		node; node = tp_scene_node_parent(node)) {
		if (node == scene->ime_overlay)
			return true;
	}
	return false;
}

bool tp_native_pointer_button(struct tp_server *s, uint32_t time, uint32_t button, bool pressed) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing || button >= KEY_CNT)
		return false;
	bool native = tp_native_pointer_motion(s, time);
	bool dragging = scene->dragging;
	if (!dragging && pressed && !s->locked && scene->grab &&
		!tp_wire_popup_has_client(scene->grab, native ? scene->pointer : NULL)) {
		tp_wire_popup_dismiss(scene->grab);
		return true;
	}
	if (pressed && native && s->native_lock) {
		struct surface_tree *tree = tp_wire_surface_data(scene->pointer);
		scene->lock_keyboard = tree ? tree->keyboard_owner : NULL;
		tp_ns_keyboard_focus(scene);
	}
	if (!dragging && pressed && !s->locked) {
		struct surface_tree *tree = native ? tp_wire_surface_data(scene->pointer) : NULL;
		struct tp_wire_surface *requested = tree ? tree->keyboard_owner : NULL;
		/* An exclusive layer answers for any request. Another layer pressed
		 * meanwhile must not be remembered as the keyboard's owner. */
		struct tp_wire_surface *allowed = requested && !hits_ime_popup(scene, tree) ?
			tp_wire_layer_keyboard_focus(scene->display, requested) : NULL;
		if ((!native && !s->native_public) || (allowed &&
			(allowed == requested || !tp_wire_surface_layer(requested))))
			scene->keyboard = requested;
		struct surface_tree *owner = tp_wire_surface_data(requested);
		if (s->native_public && owner && owner->client && tp_client_visible(owner->client))
			tp_focus(s, owner->client);
		tp_ns_keyboard_focus(scene);
	}
	uint64_t bit = UINT64_C(1) << (button % 64);
	uint64_t *word = &scene->buttons[button / 64];
	if (!native && !(*word & bit))
		return false;
	if (!!(*word & bit) != pressed) {
		*word ^= bit;
		if (pressed)
			scene->button_count++;
		else
			scene->button_count--;
		tp_wire_seat_button(scene->seat, time, button, pressed);
	}
	if (!scene->button_count && !pressed) {
		scene->drag_buttons = false;
		tp_pointer_refocus(s, time);
	} else if (dragging && !scene->dragging) {
		tp_pointer_refocus(s, time);
	}
	return true;
}

bool tp_native_pointer_scroll(struct tp_server *s, const struct tp_wire_scroll *scroll) {
	if (!tp_native_pointer_motion(s, scroll->time))
		return false;
	tp_wire_seat_scroll(s->native_scene->seat, scroll);
	return true;
}

void tp_native_pointer_frame(struct tp_server *s) {
	if (s->native_scene)
		tp_wire_seat_pointer_frame(s->native_scene->seat);
}

void tp_native_lock_changed(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene)
		return;
	tp_wire_shell_locked(scene->display, s->locked);
	memset(scene->buttons, 0, sizeof(scene->buttons));
	scene->button_count = 0;
	scene->drag_buttons = false;
	scene->lock_keyboard = NULL;
	if (s->locked)
		tp_wire_seat_lock_reset(scene->display);
	tp_ns_keyboard_focus(scene);
	tp_ns_schedule_sync(scene);
	tp_native_pointer_motion(s, (uint32_t)tam_monotonic_ms());
}

bool tp_native_has_keyboard_focus(const struct tp_server *s) {
	return s->native_scene && s->native_scene->owns_keyboard;
}

bool tp_native_has_client_cursor(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	return scene && scene->client_cursor;
}

void tp_native_input_caps(struct tp_server *s, uint32_t caps) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene && scene->seat) {
		if (!(caps & TP_WIRE_POINTER)) {
			memset(scene->buttons, 0, sizeof(scene->buttons));
			scene->button_count = 0;
			scene->drag_buttons = false;
			scene->pointer = NULL;
		}
		tp_wire_seat_capabilities(scene->seat, caps);
		tp_ns_schedule_sync(scene);
	}
}

void tp_native_keymap(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene && !tp_wire_seat_keymap(scene->seat, &s->tam_keymap, s->settings.repeat_rate,
		s->settings.repeat_delay))
		tam_log_error("native seat: cannot update keymap");
}

bool tp_native_ime_owns_key(const struct tp_server *s, uint32_t key) {
	return s->native_scene && s->native_scene->seat &&
		tp_wire_seat_ime_owns_key(s->native_scene->seat, key);
}

bool tp_native_key(struct tp_server *s, uint32_t time, uint32_t key, bool pressed) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene)
		return false;
	tp_ns_keyboard_focus(scene);
	bool ime_owned = tp_wire_seat_ime_owns_key(scene->seat, key);
	if (!s->locked || s->native_lock || !pressed)
		tp_wire_seat_key(scene->seat, time, key, pressed);
	return scene->owns_keyboard || ime_owned ||
		tp_wire_seat_ime_owns_key(scene->seat, key);
}

bool tp_native_modifiers(struct tp_server *s, const struct tp_hw_keyboard_modifiers *mods) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene)
		return false;
	tp_ns_keyboard_focus(scene);
	tp_wire_seat_modifiers(scene->seat, mods->depressed, mods->latched, mods->locked, mods->group);
	return scene->owns_keyboard;
}

void tp_ns_update_cursor(const struct tp_wire_cursor_request *request, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	scene->cursor_surface = request->surface;
	scene->client_cursor = request->kind == TP_WIRE_CURSOR_SURFACE ||
		request->kind == TP_WIRE_CURSOR_HIDDEN;
	if (request->kind == TP_WIRE_CURSOR_SURFACE) {
		struct surface_tree *tree = tp_ns_surface_tree(scene, request->surface);
		if (!tree)
			return;
		tp_ns_update_buffer(tree, request->surface);
		struct tp_frect source;
		int width, height;
		tp_scene_buffer_source_box(tree->buffer, &source);
		tp_scene_node_wh(tree->buffer, &width, &height);
		tp_cursor_set_client_buffer(s->cursor, tp_scene_node_buffer(tree->buffer),
			request->hotspot_x, request->hotspot_y, width, height, &source,
			tp_scene_node_transform(tree->buffer));
		tp_pointer_invalidate_named_cursor(s);
	} else if (request->kind == TP_WIRE_CURSOR_HIDDEN) {
		tp_cursor_set_buffer(s->cursor, NULL, 0, 0, 1);
		tp_pointer_invalidate_named_cursor(s);
	} else {
		tp_pointer_set_shape(s, request->kind == TP_WIRE_CURSOR_SHAPE ? request->shape : 0);
	}
	tp_native_publish_capture_cursors(scene);
	tp_ns_schedule_sync(scene);
}

void tp_native_frame_done(struct tp_monitor *monitor, uint32_t time) {
	struct native_output *output = tp_ns_monitor_output(monitor);
	struct surface_tree *tree, *next;
	if (output) {
		tp_list_for_each_safe(tree, next, &output->frame_waiters, frame_link) {
			tp_list_remove(&tree->frame_link);
			tp_list_init(&tree->frame_link);
			int x, y;
			if (tp_ns_surface_visible(tree->surface, &x, &y))
				tp_wire_surface_frame_done(tree->surface, time);
		}
	}
	struct tp_native_scene *scene = monitor->server->native_scene;
	struct tp_rect box;
	if (scene && scene->cursor_surface &&
		tp_cursor_output_box(scene->server->cursor, monitor->output, &box))
		tp_wire_surface_frame_done(scene->cursor_surface, time);
}
