/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/cursor.h"
#include "tam-pane/focus.h"
#include "tam-pane/input.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/output_layout.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/text_input.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <unistd.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_seat.h>

struct native_output {
	struct wl_list link;
	struct tp_monitor *monitor;
	struct tp_wire_output *wire;
	struct tp_wire_shell_box usable;
	bool reserved;
};

struct tp_native_scene {
	struct tp_server *server;
	struct tp_wire_display *display;
	struct tp_scene_node *parking, *layers[TP_LAYER_COUNT];
	struct wl_list outputs, surfaces;
	struct native_output *placement;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *keyboard, *pointer;
	struct tp_wire_surface *cursor_surface;
	struct tp_wire_window *grab;
	uint64_t buttons[(KEY_CNT + 63) / 64];
	unsigned button_count;
	bool finishing, client_cursor, owns_keyboard, outputs_dirty;
};

struct surface_tree {
	struct wl_list link;
	struct tp_wire_surface *surface;
	struct tp_wire_surface *keyboard_owner;
	struct tp_scene_node *outer, *content, *buffer;
};

static void schedule_sync(struct tp_native_scene *);
static void keyboard_focus(struct tp_native_scene *);

static struct native_output *find_output(struct tp_native_scene *scene,
	const struct tp_monitor *monitor) {
	struct native_output *output;
	wl_list_for_each(output, &scene->outputs, link)
		if (output->monitor == monitor)
			return output;
	return NULL;
}

static void preferred(struct tp_wire_surface *surface, float scale, uint32_t transform) {
	tp_wire_surface_preferred(surface, (int32_t)ceilf(scale), transform,
		(uint32_t)lroundf(scale * 120.0f));
}

static void output_hint(struct tp_wire_surface *surface, struct native_output *output) {
	if (output)
		preferred(surface, output->monitor->output->scale,
			output->monitor->output->transform);
}

static int coord(int64_t value) {
	if (value < INT_MIN)
		return INT_MIN;
	if (value > INT_MAX)
		return INT_MAX;
	return (int)value;
}

static void surface_destroyed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	schedule_sync(scene);
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	if (scene->keyboard == surface)
		scene->keyboard = NULL;
	if (scene->pointer == surface)
		scene->pointer = NULL;
	wl_list_remove(&tree->link);
	tp_wire_surface_set_data(surface, NULL);
	tp_scene_node_destroy(tree->outer);
	free(tree);
}

static struct surface_tree *surface_tree(struct tp_native_scene *scene,
	struct tp_wire_surface *surface) {
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (tree)
		return tree;
	tree = calloc(1, sizeof(*tree));
	if (!tree)
		return NULL;
	tree->outer = tp_scene_tree_create(scene->parking);
	if (tree->outer)
		tree->content = tp_scene_tree_create(tree->outer);
	if (tree->content)
		tree->buffer = tp_scene_buffer_create(tree->content, NULL);
	if (!tree->buffer) {
		tp_scene_node_destroy(tree->outer);
		free(tree);
		return NULL;
	}
	tp_scene_node_set_enabled(tree->outer, false);
	tree->surface = surface;
	wl_list_insert(scene->surfaces.prev, &tree->link);
	tp_wire_surface_set_data(surface, tree);
	return tree;
}

static void detach(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	tp_scene_node_set_enabled(tree->outer, false);
	tp_scene_node_reparent(tree->outer, scene->parking);
	schedule_sync(scene);
}

static void update_buffer(struct surface_tree *tree, struct tp_wire_surface *surface) {
	if (!tp_scene_buffer_apply_wire(tree->buffer, surface))
		tam_log_error("native scene: cannot apply surface buffer");
}

struct child_order {
	struct tp_native_scene *scene;
	struct surface_tree *parent;
	struct tp_scene_node *below, *above;
};

static void sync_children(struct tp_native_scene *, struct tp_wire_surface *,
	struct surface_tree *);

static void place_child(struct tp_wire_surface *surface, int32_t x, int32_t y,
	bool above, void *data) {
	struct child_order *order = data;
	struct surface_tree *child = surface_tree(order->scene, surface);
	if (!child)
		return;
	child->keyboard_owner = order->parent->keyboard_owner;
	if (tp_scene_node_parent(child->outer) != order->parent->content) {
		tp_scene_node_reparent(child->outer, order->parent->content);
		update_buffer(child, surface);
		sync_children(order->scene, surface, child);
	}
	tp_scene_node_set_position(child->outer, x, y, NULL, NULL);
	if (above) {
		tp_scene_node_place_above(child->outer, order->above);
		order->above = child->outer;
	} else if (order->below) {
		tp_scene_node_place_above(child->outer, order->below);
		order->below = child->outer;
	} else {
		tp_scene_node_lower_to_bottom(child->outer);
		order->below = child->outer;
	}
	tp_scene_node_set_enabled(child->outer, tp_scene_node_buffer(child->buffer) != NULL);
}

static void sync_children(struct tp_native_scene *scene,
	struct tp_wire_surface *surface, struct surface_tree *tree) {
	struct child_order order = {.scene = scene, .parent = tree, .above = tree->buffer};
	tp_wire_surface_for_each_child(surface, place_child, &order);
}

static void surface_committed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	if (surface != scene->cursor_surface)
		update_buffer(tree, surface);
	sync_children(scene, surface, tree);
	schedule_sync(scene);
	if (tp_wire_surface_parent(surface))
		tp_scene_node_set_enabled(tree->outer, tp_scene_node_buffer(tree->buffer) != NULL);
}

static void place_role(struct tp_native_scene *scene, struct tp_wire_surface *surface,
	struct tp_scene_node *parent, int x, int y, int gx, int gy, bool visible) {
	struct surface_tree *tree = surface_tree(scene, surface);
	if (!tree)
		return;
	if (!visible)
		tp_scene_node_set_enabled(tree->outer, false);
	if (tp_scene_node_parent(tree->outer) != parent)
		tp_scene_node_reparent(tree->outer, parent);
	tp_scene_node_set_position(tree->outer, x, y, NULL, NULL);
	tp_scene_node_set_position(tree->content, coord(-(int64_t)gx),
		coord(-(int64_t)gy), NULL, NULL);
	/* Role updates can arrive outside wl_surface.commit (for example layer
	 * arrangement and popup dismissal). Import newly visible content and
	 * clear a discarded buffer even if there won't be another commit. */
	if (!tp_scene_node_buffer(tree->buffer) || !tp_wire_surface_current(surface)->buffer) {
		update_buffer(tree, surface);
		sync_children(scene, surface, tree);
	}
	tp_scene_node_set_enabled(tree->outer, visible);
	schedule_sync(scene);
}

static void window_initial(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	struct native_output *output = scene->placement;
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (state->role == TP_WIRE_TOPLEVEL) {
		output_hint(surface, output);
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.bounds_width = output ? output->usable.width : 0,
			.bounds_height = output ? output->usable.height : 0,
			.floating = true,
		});
	} else if (state->parent && output) {
		struct surface_tree *parent =
			tp_wire_surface_data(tp_wire_window_surface(state->parent));
		int x, y;
		if (parent && tp_scene_node_coords(parent->outer, &x, &y)) {
			const struct tp_rect area = output->monitor->area;
			struct tp_wire_shell_box bounds = {
				coord((int64_t)area.x - x), coord((int64_t)area.y - y), area.w, area.h,
			};
			output_hint(surface, output);
			tp_wire_popup_bounds(window, &bounds);
		}
	}
}

static void window_changed(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (!surface)
		return;
	if (state->role == TP_WIRE_TOPLEVEL) {
		struct surface_tree *tree = surface_tree(scene, surface);
		if (tree)
			tree->keyboard_owner = surface;
		place_role(scene, surface, scene->layers[TP_LAYER_TILE],
			0, 0, state->geometry.x, state->geometry.y,
			state->mapped);
		return;
	}
	struct tp_wire_surface *parent_surface = state->parent ?
		tp_wire_window_surface(state->parent) : state->layer_parent ?
		tp_wire_layer_surface(state->layer_parent) : NULL;
	struct surface_tree *parent = parent_surface ?
		tp_wire_surface_data(parent_surface) : NULL;
	struct surface_tree *tree = surface_tree(scene, surface);
	if (tree)
		tree->keyboard_owner = parent ? parent->keyboard_owner : NULL;
	place_role(scene, surface, parent ? parent->outer : scene->parking,
		state->popup.x, state->popup.y, state->geometry.x, state->geometry.y,
		state->mapped && parent);
}

static void window_destroyed(struct tp_wire_window *window, void *data) {
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (surface) {
		detach(surface, data);
		struct surface_tree *tree = tp_wire_surface_data(surface);
		if (tree)
			update_buffer(tree, surface);
	}
}

static void layer_created(struct tp_wire_layer *layer, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	struct native_output *entry;
	wl_list_for_each(entry, &scene->outputs, link) {
		if (entry->wire == state->output) {
			output_hint(tp_wire_layer_surface(layer), entry);
			break;
		}
	}
}

static void layer_changed(struct tp_wire_layer *layer, void *data) {
	static const enum tp_layer scene_layer[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TOP, TP_LAYER_OVERLAY,
	};
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	struct surface_tree *tree = surface_tree(scene, surface);
	if (tree)
		tree->keyboard_owner = surface;
	place_role(scene, surface, scene->layers[scene_layer[state->layer]],
		state->box.x, state->box.y, 0, 0, state->mapped && state->visible);
}

static void layer_destroyed(struct tp_wire_layer *layer, void *data) {
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	detach(surface, data);
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (tree)
		update_buffer(tree, surface);
}

static void layer_usable(struct tp_wire_output *output,
	const struct tp_wire_shell_box *box, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry;
	wl_list_for_each(entry, &scene->outputs, link) {
		if (entry->wire != output)
			continue;
		entry->usable = *box;
		entry->reserved = true;
		if (entry == scene->placement)
			tp_scene_node_set_position(scene->layers[TP_LAYER_TILE],
				box->x, box->y, NULL, NULL);
		break;
	}
	schedule_sync(scene);
}

static void remove_output(struct tp_native_scene *scene, struct native_output *entry) {
	if (scene->placement == entry)
		scene->placement = NULL;
	wl_list_remove(&entry->link);
	tp_wire_output_remove(entry->wire);
	free(entry);
}

static bool sync_outputs(struct tp_native_scene *scene) {
	struct tp_monitor *m;
	bool ok = true;
	wl_list_for_each(m, &scene->server->monitors, link) {
		struct native_output *entry = find_output(scene, m);
		struct wlr_output *o = m->output;
		struct tp_rect area = m->area;
		if (m->disabled || area.w <= 0 || area.h <= 0 ||
			!tp_output_layout_get(scene->server->output_layout, o)) {
			if (entry)
				remove_output(scene, entry);
			continue;
		}
		struct tp_wire_output_state state = {
			.name = o->name, .description = o->description ? o->description : o->name,
			.make = o->make ? o->make : "", .model = o->model ? o->model : "",
			.width = o->width, .height = o->height, .refresh_mhz = o->refresh,
			.mm_width = o->phys_width, .mm_height = o->phys_height,
			.subpixel = o->subpixel, .transform = o->transform, .scale = (int32_t)ceilf(o->scale),
			.x = area.x, .y = area.y, .logical_width = area.w, .logical_height = area.h,
		};
		if (entry) {
			if (!tp_wire_output_update(entry->wire, &state))
				ok = false;
			if (!entry->reserved)
				entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
			continue;
		}
		entry = calloc(1, sizeof(*entry));
		if (entry)
			entry->wire = tp_wire_output_create(scene->display, &state);
		if (!entry || !entry->wire) {
			free(entry);
			ok = false;
			continue;
		}
		entry->monitor = m;
		entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
		wl_list_insert(scene->outputs.prev, &entry->link);
	}
	if (!scene->placement && !wl_list_empty(&scene->outputs))
		scene->placement = wl_container_of(scene->outputs.next, scene->placement, link);
	struct tp_scene_node *root = scene->layers[TP_LAYER_TILE];
	tp_scene_node_set_enabled(root, scene->placement != NULL);
	if (scene->placement) {
		const struct tp_wire_shell_box *box = &scene->placement->usable;
		tp_scene_node_set_position(root, box->x, box->y, NULL, NULL);
	}
	return ok;
}

static bool surface_visible(struct tp_wire_surface *surface, int *x, int *y) {
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	return tree && tp_scene_node_buffer(tree->buffer) &&
		tp_scene_node_coords(tree->buffer, x, y);
}

static void sync_membership(struct tp_native_scene *scene, struct surface_tree *tree) {
	struct tp_rect box = {0};
	bool visible = surface_visible(tree->surface, &box.x, &box.y);
	tp_scene_node_wh(tree->buffer, &box.w, &box.h);
	struct native_output *entry, *best = NULL;
	wl_list_for_each(entry, &scene->outputs, link) {
		struct tp_rect hit;
		bool entered = visible && tp_rect_intersection(&hit, &box, &entry->monitor->area);
		if (scene->cursor_surface == tree->surface)
			entered = tp_cursor_output_box(scene->server->cursor, entry->monitor->output, &hit);
		tp_wire_surface_output(tree->surface, entry->wire, entered);
		if (entered && (!best || entry->monitor->output->scale > best->monitor->output->scale))
			best = entry;
	}
	output_hint(tree->surface, best);
}

static void keyboard_focus(struct tp_native_scene *scene) {
	struct tp_wire_surface *target = scene->grab ? tp_wire_window_surface(scene->grab) :
		scene->keyboard;
	int x, y;
	if (!surface_visible(target, &x, &y))
		target = NULL;
	if (!scene->server->locked && !scene->finishing)
		target = tp_wire_layer_keyboard_focus(scene->display, target);
	else
		target = NULL;
	struct tp_server *s = scene->server;
	bool had_focus = scene->owns_keyboard;
	scene->owns_keyboard = target != NULL && !wl_list_empty(&s->keyboards);
	if (scene->owns_keyboard && !had_focus) {
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		tp_text_input_set_focus(s, NULL);
	}
	tp_wire_seat_keyboard_focus(scene->seat, scene->owns_keyboard ? target : NULL);
	if (had_focus && !scene->owns_keyboard && !s->locked && !s->stopping)
		tp_focus_refresh(s);
}

static void layer_focus_changed(void *data) {
	schedule_sync(data);
}

static void grab_changed(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	scene->grab = window;
	schedule_sync(scene);
}

static void select_layer_output(struct tp_native_scene *scene) {
	struct native_output *selected = find_output(scene, scene->server->selmon);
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

static struct tp_wire_surface *pointer_hit(struct tp_native_scene *scene, double *x, double *y) {
	struct tp_server *s = scene->server;
	if (s->locked || s->grab.mode != TP_GRAB_NONE || s->seat->drag || s->layer_popup ||
		s->seat->pointer_state.button_count || wlr_seat_pointer_has_grab(s->seat))
		return NULL;
	if (!tp_monitor_at(s, s->cursor->x, s->cursor->y))
		return NULL;
	for (int layer = TP_LAYER_LOCK; layer >= TP_LAYER_BACKGROUND; --layer) {
		if (!s->layer_enabled[layer])
			continue;
		struct tp_scene_hit hit;
		if (tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_AFTER, s->cursor->x, s->cursor->y, &hit) ||
			tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_BEFORE, s->cursor->x, s->cursor->y, &hit)) {
			*x = hit.sx;
			*y = hit.sy;
			return hit.wire_surface;
		}
	}
	return NULL;
}

bool tp_native_pointer_motion(struct tp_server *s, uint32_t time) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing)
		return false;
	double x = 0, y = 0;
	int lx, ly;
	struct tp_wire_surface *hit = NULL;
	if (scene->button_count) {
		if (!s->locked && surface_visible(scene->pointer, &lx, &ly)) {
			hit = scene->pointer;
			x = s->cursor->x - lx;
			y = s->cursor->y - ly;
		}
	} else {
		hit = pointer_hit(scene, &x, &y);
	}
	scene->pointer = hit;
	tp_wire_seat_pointer_focus(scene->seat, hit, fixed(x), fixed(y));
	select_layer_output(scene);
	if (!hit)
		return false;
	wlr_seat_pointer_clear_focus(s->seat);
	tp_wire_seat_motion(scene->seat, time, fixed(x), fixed(y));
	if (scene->cursor_surface) {
		struct surface_tree *cursor = tp_wire_surface_data(scene->cursor_surface);
		if (cursor)
			sync_membership(scene, cursor);
	}
	return true;
}

bool tp_native_pointer_button(struct tp_server *s, uint32_t time, uint32_t button, bool pressed) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing || button >= KEY_CNT)
		return false;
	bool native = tp_native_pointer_motion(s, time);
	if (pressed && !native && !s->locked && scene->grab) {
		tp_wire_popup_dismiss(scene->grab);
		return true;
	}
	if (pressed && !s->locked) {
		struct surface_tree *tree = native ? tp_wire_surface_data(scene->pointer) : NULL;
		struct tp_wire_surface *requested = tree ? tree->keyboard_owner : NULL;
		if (!native || tp_wire_layer_keyboard_focus(scene->display, requested))
			scene->keyboard = requested;
		keyboard_focus(scene);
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
	if (!scene->button_count && !pressed)
		tp_pointer_refocus(s, time);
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
	keyboard_focus(scene);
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
		tp_wire_seat_capabilities(scene->seat, caps);
		schedule_sync(scene);
	}
}

void tp_native_keymap(struct tp_server *s) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene && !tp_wire_seat_keymap(scene->seat, &s->tam_keymap, s->settings.repeat_rate,
		s->settings.repeat_delay))
		tam_log_error("native seat: cannot update keymap");
}

bool tp_native_key(struct tp_server *s, uint32_t time, uint32_t key, bool pressed) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene)
		return false;
	keyboard_focus(scene);
	if (!s->locked || !pressed)
		tp_wire_seat_key(scene->seat, time, key, pressed);
	return scene->owns_keyboard;
}

bool tp_native_modifiers(struct tp_server *s, const struct wlr_keyboard_modifiers *mods) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene)
		return false;
	keyboard_focus(scene);
	tp_wire_seat_modifiers(scene->seat, mods->depressed, mods->latched, mods->locked, mods->group);
	return scene->owns_keyboard;
}

static void update_cursor(const struct tp_wire_cursor_request *request, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	scene->cursor_surface = request->surface;
	scene->client_cursor = request->kind == TP_WIRE_CURSOR_SURFACE ||
		request->kind == TP_WIRE_CURSOR_HIDDEN;
	if (request->kind == TP_WIRE_CURSOR_SURFACE) {
		struct surface_tree *tree = surface_tree(scene, request->surface);
		if (!tree)
			return;
		update_buffer(tree, request->surface);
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
	schedule_sync(scene);
}

void tp_native_cursor_frame(struct tp_monitor *monitor, uint32_t time) {
	struct tp_native_scene *scene = monitor->server->native_scene;
	struct tp_rect box;
	if (scene && scene->cursor_surface &&
		tp_cursor_output_box(scene->server->cursor, monitor->output, &box))
		tp_wire_surface_frame_done(scene->cursor_surface, time);
}

static void sync_scene(void *data) {
	struct tp_native_scene *scene = data;
	if (scene->outputs_dirty) {
		scene->outputs_dirty = false;
		if (!sync_outputs(scene))
			tam_log_error("native scene: cannot publish output state");
	}
	select_layer_output(scene);
	struct surface_tree *tree;
	wl_list_for_each(tree, &scene->surfaces, link)
		sync_membership(scene, tree);
	keyboard_focus(scene);
	if (scene->pointer || !scene->server->seat->pointer_state.focused_surface)
		tp_pointer_refocus_now(scene->server);
	else
		tp_native_pointer_motion(scene->server, (uint32_t)tam_monotonic_ms());
	tp_wire_seat_pointer_frame(scene->seat);
}

static void schedule_sync(struct tp_native_scene *scene) {
	if (!scene->finishing && tam_loop_defer(scene->server->event_loop, sync_scene, scene) < 0)
		tam_log_error("native scene: cannot schedule scene update");
}

void tp_native_outputs_changed(struct tp_server *server) {
	if (server->native_scene) {
		server->native_scene->outputs_dirty = true;
		schedule_sync(server->native_scene);
	}
}

void tp_native_output_removed(struct tp_monitor *monitor) {
	struct tp_native_scene *scene = monitor->server->native_scene;
	if (!scene)
		return;
	struct native_output *entry = find_output(scene, monitor);
	if (entry)
		remove_output(scene, entry);
	tp_native_outputs_changed(monitor->server);
}

void tp_server_finish_native_scene(struct tp_server *server) {
	struct tp_native_scene *scene = server->native_scene;
	if (!scene)
		return;
	scene->finishing = true;
	tam_loop_defer_cancel(server->event_loop, sync_scene, scene);
	server->native_scene = NULL;
	tp_wire_display_destroy(scene->display);
	if (scene->owns_keyboard && !server->stopping && !server->locked)
		tp_focus_refresh(server);
	struct native_output *entry, *next;
	wl_list_for_each_safe(entry, next, &scene->outputs, link) {
		wl_list_remove(&entry->link);
		free(entry);
	}
	for (int i = 0; i < TP_LAYER_COUNT; i++)
		tp_scene_node_destroy(scene->layers[i]);
	tp_scene_node_destroy(scene->parking);
	free(scene);
}

bool tp_server_adopt_native_scene(struct tp_server *server, int fd) {
	struct tp_monitor *monitor = server->selmon;
	if (!server->socket || server->stopping || server->native_scene ||
		server->backends.len != 1 || server->backends.entries[0].kind != TP_BACKEND_HEADLESS ||
		!monitor)
		goto fail_fd;
	struct tp_native_scene *scene = calloc(1, sizeof(*scene));
	if (!scene)
		goto fail_fd;
	server->native_scene = scene;
	scene->server = server;
	wl_list_init(&scene->outputs);
	wl_list_init(&scene->surfaces);
	const enum tp_layer layers[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TILE, TP_LAYER_TOP, TP_LAYER_OVERLAY,
	};
	for (size_t i = 0; i < sizeof(layers) / sizeof(layers[0]); i++) {
		scene->layers[layers[i]] = tp_scene_tree_anchor(server, layers[i], TP_SCENE_ANCHOR_AFTER);
		if (!scene->layers[layers[i]])
			goto fail_scene;
	}
	/* Keep parked textures associated with the compositor's renderer
	 * generation so teardown handles a renderer reset while hidden. */
	scene->parking = tp_scene_tree_anchor(server, TP_LAYER_TILE, TP_SCENE_ANCHOR_BEFORE);
	if (!scene->parking)
		goto fail_scene;
	tp_scene_node_set_enabled(scene->parking, false);
	scene->display = tp_wire_display_create(server->event_loop);
	if (!scene->display ||
		!tp_wire_surface_enable(scene->display, &(struct tp_wire_surface_options){
			.committed = surface_committed, .destroyed = surface_destroyed,
			.subsurface_detached = detach, .data = scene,
		}) ||
		!tp_wire_shell_enable(scene->display, &(struct tp_wire_shell_options){
			.initial = window_initial, .changed = window_changed,
			.destroyed = window_destroyed, .grab_changed = grab_changed, .data = scene,
		}) ||
		!tp_wire_layer_enable(scene->display, &(struct tp_wire_layer_options){
			.created = layer_created, .changed = layer_changed, .destroyed = layer_destroyed,
			.usable = layer_usable, .focus_changed = layer_focus_changed, .data = scene,
		}))
		goto fail_scene;
	scene->seat = tp_wire_seat_enable(scene->display, &(struct tp_wire_seat_options){
		.name = "seat0", .cursor = update_cursor, .data = scene,
	});
	if (!scene->seat || !tp_wire_seat_keymap(scene->seat, &server->tam_keymap,
			server->settings.repeat_rate, server->settings.repeat_delay) ||
		!sync_outputs(scene))
		goto fail_scene;
	scene->placement = find_output(scene, monitor);
	if (!scene->placement || !sync_outputs(scene))
		goto fail_scene;
	select_layer_output(scene);
	tp_input_update_caps(server);
	if (server->kb_group) {
		struct wlr_keyboard *keyboard = &server->kb_group->keyboard;
		tp_native_modifiers(server, &keyboard->modifiers);
		uint32_t time = (uint32_t)tam_monotonic_ms();
		for (size_t i = 0; i < keyboard->num_keycodes; i++)
			if (!tp_keyboard_key_consumed(server, keyboard->keycodes[i]))
				tp_wire_seat_key(scene->seat, time, keyboard->keycodes[i], true);
	}
	if (tp_wire_display_adopt(scene->display, fd, 0))
		return true;
	tp_server_finish_native_scene(server);
	return false;

fail_scene:
	tp_server_finish_native_scene(server);
fail_fd:
	close(fd);
	return false;
}
