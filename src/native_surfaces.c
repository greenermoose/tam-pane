/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native_scene_private.h"

struct native_output *tp_ns_monitor_output(struct tp_monitor *m) {
	struct tp_native_scene *scene = m->server->native_scene;
	return scene ? tp_ns_find_output(scene, m) : NULL;
}

void tp_native_frame_begin(struct tp_monitor *m) {
	struct native_output *output = tp_ns_monitor_output(m);
	if (!output)
		return;
	tp_ns_finish_frame(output, NULL);
	output->submitting = true;
	output->commit_seq = m->output->commit_seq + 1;
	if (m->server->native_lock && !m->server->native_scene->outputs_dirty)
		output->lock_token = tp_wire_lock_frame_token(output->wire);
}

void tp_native_frame_sample(struct tp_monitor *m, struct tp_wire_surface *surface,
	bool direct) {
	if (!tp_wire_surface_has_feedback(surface))
		return;
	struct native_output *output = tp_ns_monitor_output(m);
	if (!output || !output->submitting)
		return;
	struct tp_wire_presentation *sample = tp_wire_surface_sample(surface);
	sample->next = output->samples;
	sample->direct = direct && tp_wire_buffer_dmabuf(tp_wire_surface_current(surface)->buffer);
	output->samples = sample;
}

void tp_native_frame_sample_cursor(struct tp_monitor *m) {
	if (m->server->native_scene)
		tp_native_frame_sample(m, m->server->native_scene->cursor_surface, false);
}

void tp_native_frame_failed(struct tp_monitor *m) {
	struct native_output *output = tp_ns_monitor_output(m);
	if (output) {
		bool retry = tp_wire_lock_frame_token(output->wire) != 0;
		tp_ns_finish_frame(output, NULL);
		if (retry)
			tp_scene_damage_output(m);
	}
}

void tp_native_frame_presented(struct tp_monitor *m,
	const struct tp_hw_output_event_present *ev) {
	struct native_output *output = tp_ns_monitor_output(m);
	if (!output || !ev || !output->submitting || output->commit_seq != ev->commit_seq)
		return;
	uint64_t token = output->lock_token;
	bool presented = ev->presented && m->output->enabled;
	struct tp_wire_presented result = {
		.timestamp = ev->when, .sequence = ev->seq, .flags = ev->flags,
		.refresh_ns = ev->refresh > 0 ? (uint32_t)ev->refresh : 0,
		.variable_refresh = m->output->adaptive_sync_status == TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED,
	};
	tp_ns_finish_frame(output, presented ? &result : NULL);
	if (presented && output->capture) {
		tp_wire_capture_damage(output->capture, TP_WIRE_CAPTURE_CONTENT, NULL);
		tp_wire_capture_damage(output->capture, TP_WIRE_CAPTURE_PAINT_CURSOR, NULL);
	}
	if (presented && !m->server->native_scene->outputs_dirty)
		tp_wire_lock_frame_presented(output->wire, token);
	else if (token)
		tp_scene_damage_output(m);
}

void tp_native_output_committed(struct tp_monitor *m,
	const struct tp_hw_output_event_commit *ev) {
	struct native_output *output = tp_ns_monitor_output(m);
	if (!output || !ev || !ev->state)
		return;
	uint32_t changed = ev->state->committed;
	if (output->submitting && (output->commit_seq != m->output->commit_seq ||
		(changed & (TP_HW_OUTPUT_STATE_ENABLED | TP_HW_OUTPUT_STATE_MODE |
			TP_HW_OUTPUT_STATE_SCALE | TP_HW_OUTPUT_STATE_TRANSFORM))))
		tp_ns_finish_frame(output, NULL);
	if (changed & TP_HW_OUTPUT_STATE_ENABLED) {
		tp_wire_output_power_changed(output->wire, m->output->enabled);
		tp_native_outputs_changed(m->server);
		tp_wire_lock_output_quiescent(output->wire, !m->output->enabled);
	}
}

static int coord(int64_t value) {
	if (value < INT_MIN)
		return INT_MIN;
	if (value > INT_MAX)
		return INT_MAX;
	return (int)value;
}

void tp_ns_surface_destroyed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	tp_ns_schedule_sync(scene);
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	/* Parked descendants can outlive their keyboard owner. */
	struct surface_tree *child;
	tp_list_for_each(child, &scene->surfaces, link)
		if (child->keyboard_owner == surface)
			child->keyboard_owner = NULL;
	if (scene->lock_keyboard == surface)
		scene->lock_keyboard = NULL;
	if (scene->keyboard == surface)
		scene->keyboard = NULL;
	if (scene->panel == surface)
		scene->panel = NULL;
	if (scene->ime_focus == surface)
		scene->ime_focus = NULL;
	if (scene->pointer == surface)
		scene->pointer = NULL;
	if (tree->client) {
		tp_scene_node_reparent(tree->outer, scene->parking);
		tp_client_destroy_native(tree->client);
	}
	tp_list_remove(&tree->frame_link);
	tp_list_remove(&tree->link);
	tp_wire_surface_set_data(surface, NULL);
	tp_scene_node_destroy(tree->outer);
	free(tree);
}

struct surface_tree *tp_ns_surface_tree(struct tp_native_scene *scene,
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
	tp_list_init(&tree->frame_link);
	tp_list_insert(scene->surfaces.prev, &tree->link);
	tp_wire_surface_set_data(surface, tree);
	return tree;
}

void tp_ns_detach(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	tp_scene_node_set_enabled(tree->outer, false);
	tp_scene_node_reparent(tree->outer, scene->parking);
	tp_ns_schedule_sync(scene);
}

void tp_ns_update_buffer(struct surface_tree *tree, struct tp_wire_surface *surface) {
	if (!tp_scene_buffer_apply_wire(tree->buffer, surface)) {
		tp_scene_buffer_apply_wire(tree->buffer, NULL);
		tam_log_error("native scene: cannot apply surface buffer");
	}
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
	struct surface_tree *child = tp_ns_surface_tree(order->scene, surface);
	if (!child)
		return;
	child->keyboard_owner = order->parent->keyboard_owner;
	if (tp_scene_node_parent(child->outer) != order->parent->content) {
		tp_scene_node_reparent(child->outer, order->parent->content);
		tp_ns_update_buffer(child, surface);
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


void tp_ns_surface_committed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	if (surface != scene->cursor_surface)
		tp_ns_update_buffer(tree, surface);
	sync_children(scene, surface, tree);
	if (!tp_list_empty(&scene->server->presentations))
		tp_presentations_schedule(scene->server);
	tp_ns_schedule_sync(scene);
	if (surface == scene->drag_icon || tp_wire_surface_parent(surface))
		tp_scene_node_set_enabled(tree->outer, tp_scene_node_buffer(tree->buffer) != NULL);
	if (tree->window)
		tp_native_publish_window_capture(scene, tree);
	else if (tree->capture)
		tp_wire_capture_damage(tree->capture, TP_WIRE_CAPTURE_CONTENT, NULL);
	if (surface == scene->cursor_surface)
		tp_native_publish_capture_cursors(scene);
	tp_ns_preserve_panel_hover(scene, surface);
}

void tp_ns_place_role(struct tp_native_scene *scene, struct tp_wire_surface *surface,
	struct tp_scene_node *parent, int x, int y, int gx, int gy, bool visible) {
	struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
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
		tp_ns_update_buffer(tree, surface);
		sync_children(scene, surface, tree);
	}
	tp_scene_node_set_enabled(tree->outer, visible);
	tp_ns_schedule_sync(scene);
}

void tp_ns_ime_popup_changed(struct tp_wire_surface *surface,
	const struct tp_wire_shell_box *box, void *data) {
	struct tp_native_scene *scene = data;
	if (!box) {
		tp_ns_detach(surface, scene);
		return;
	}
	if (!scene->finishing)
		tp_ns_place_role(scene, surface, scene->ime_overlay, box->x, box->y, 0, 0, true);
}

void tp_ns_position_drag_icon(struct tp_native_scene *scene) {
	if (!scene->drag_icon)
		return;
	struct surface_tree *tree = tp_wire_surface_data(scene->drag_icon);
	if (!tree)
		return;
	struct tp_cursor *cursor = scene->server->cursor;
	int x = coord((int64_t)floor(cursor->x) + scene->drag_x);
	int y = coord((int64_t)floor(cursor->y) + scene->drag_y);
	int old_x, old_y;
	tp_scene_node_position(tree->outer, &old_x, &old_y);
	if (x == old_x && y == old_y)
		return;
	tp_scene_node_set_position(tree->outer, x, y, NULL, NULL);
	tp_ns_schedule_sync(scene);
}

void tp_ns_drag_icon_changed(struct tp_wire_surface *surface,
	int32_t x, int32_t y, void *data) {
	struct tp_native_scene *scene = data;
	if (scene->drag_icon != surface) {
		if (scene->drag_icon)
			tp_ns_detach(scene->drag_icon, scene);
		if (surface) {
			tp_ns_place_role(scene, surface, scene->drag_overlay, 0, 0, 0, 0,
				tp_wire_surface_current(surface)->buffer != NULL);
			tp_scene_node_raise_to_top(scene->drag_overlay);
		}
		scene->drag_icon = surface;
	}
	scene->drag_x = x;
	scene->drag_y = y;
	tp_ns_position_drag_icon(scene);
}

bool tp_ns_allow_drag(struct tp_wire_surface *origin, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	return !scene->finishing && !s->locked && scene->pointer == origin &&
		!scene->grab && s->grab.mode == TP_GRAB_NONE;
}

void tp_ns_drag_changed(bool active, void *data) {
	struct tp_native_scene *scene = data;
	scene->dragging = active;
	if (active) {
		scene->drag_buttons = true;
		scene->pointer = NULL;
	}
	tp_ns_schedule_sync(scene);
}

bool tp_native_drag_active(const struct tp_server *s) {
	return s->native_scene && s->native_scene->dragging;
}

bool tp_native_surface_on_output(const struct tp_server *s,
	struct tp_wire_surface *surface, const struct tp_hw_output *output) {
	struct tp_native_scene *scene = s->native_scene;
	struct native_output *entry;
	if (!scene || !surface || !output)
		return false;
	tp_list_for_each(entry, &scene->outputs, link)
		if (entry->monitor && entry->monitor->output == output)
			return tp_wire_surface_on_output(surface, entry->wire);
	return false;
}

struct tp_wire_window *tp_native_grab_window(const struct tp_server *s) {
	return s->native_scene ? s->native_scene->grab : NULL;
}

void tp_native_focus_surface(struct tp_server *s, struct tp_wire_surface *surface) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing)
		return;
	scene->keyboard = surface;
	tp_ns_schedule_sync(scene);
}

struct tp_wire_surface *tp_native_keyboard_surface(const struct tp_server *s) {
	if (!s->native_scene || !s->native_scene->owns_keyboard)
		return NULL;
	/* A popup grab or an exclusive layer takes the keys from scene->keyboard. */
	return tp_wire_seat_keyboard_focused(s->native_scene->display);
}

uint64_t tp_native_focus_generation(const struct tp_server *s) {
	return s->native_scene ?
		tp_wire_seat_keyboard_generation(s->native_scene->display) : 0;
}

void tp_ns_client_connected(int pid, void *data) {
	tp_launch_connected(data, pid);
}

/* The window takes over the frame that opened when its program was launched. */
static void take_frame(struct tp_native_scene *scene, struct surface_tree *tree,
	struct tp_wire_window *window, struct tp_client *frame) {
	tree->client = frame;
	frame->wire_buffer = tree->buffer;
	tp_ns_output_hint(tree->surface, tp_ns_find_output(scene, frame->mon));
	tp_client_take_window(frame, window);
}

void tp_ns_window_initial(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	struct native_output *output = scene->placement;
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (state->role == TP_WIRE_TOPLEVEL) {
		if (scene->server->native_public) {
			struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
			struct tp_client *frame = tree && !tree->client && !state->parent ?
				tp_launch_take_frame(scene->server, tp_wire_window_pid(window),
					state->app_id) : NULL;
			if (frame) {
				take_frame(scene, tree, window, frame);
				return;
			}
			if (tree && !tree->client) {
				tree->client = tp_client_create_native(scene->server, window);
				if (tree->client)
					tree->client->wire_buffer = tree->buffer;
			}
			struct native_output *selected = tp_ns_find_output(scene, scene->server->selmon);
			if (selected)
				output = selected;
		}
		tp_ns_output_hint(surface, output);
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.bounds_width = output ? output->usable.width : 0,
			.bounds_height = output ? output->usable.height : 0,
			.floating = true,
		});
	} else if (state->parent || state->layer_parent) {
		struct tp_wire_surface *parent_surface = state->parent ?
			tp_wire_window_surface(state->parent) : tp_wire_layer_surface(state->layer_parent);
		struct surface_tree *parent = tp_wire_surface_data(parent_surface);
		struct surface_tree *owner = parent ? tp_wire_surface_data(parent->keyboard_owner) : NULL;
		if (owner && owner->client)
			output = tp_ns_find_output(scene, owner->client->mon);
		else if (state->layer_parent)
			output = tp_ns_find_wire_output(scene, tp_wire_layer_current(state->layer_parent)->output);
		int x, y;
		if (output && parent && tp_scene_node_coords(parent->outer, &x, &y)) {
			const struct tp_rect area = output->monitor->area;
			struct tp_wire_shell_box bounds = {
				coord((int64_t)area.x - x), coord((int64_t)area.y - y), area.w, area.h,
			};
			tp_ns_output_hint(surface, output);
			tp_wire_popup_bounds(window, &bounds);
		}
	}
}

void tp_ns_window_changed(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (!surface)
		return;
	if (state->role == TP_WIRE_TOPLEVEL) {
		struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
		if (tree) {
			tree->keyboard_owner = surface;
			tree->window = window;
			/* Host-owned fullscreen follows desktop requests. Applied xdg
			 * state can lag a configure, so do not revive it from here. */
		}
		if (scene->server->native_public) {
			struct tp_client *c = tree ? tree->client : NULL;
			if (!c)
				return;
			if (state->mapped) {
				tp_ns_place_role(scene, surface, c->tp_content, 0, 0,
					state->geometry.x, state->geometry.y, true);
				bool taken = tp_launch_is_frame(c);
				if (!c->mapped || taken) {
					bool floating = state->parent || (state->min_width > 0 &&
						state->min_height > 0 && state->min_width == state->max_width &&
						state->min_height == state->max_height);
					if (!taken && !state->parent)
						tp_launch_follow(scene->server, c, tp_wire_window_pid(window));
					(taken ? tp_client_map_taken : tp_client_apply_map)(c,
						(struct tp_rect){0, 0,
						state->geometry.width, state->geometry.height},
						floating, state->requested_fullscreen);
					/* On a tag that is not shown it has drawn all the same. */
					if (!tp_client_visible(c))
						tp_launch_painted(c);
				}
				tp_client_native_commit(c);
			} else if (c->mapped && !tp_launch_is_frame(c)) {
				tp_client_apply_unmap(c);
				tp_ns_detach(surface, scene);
			}
			tp_ns_publish_window(scene, window);
			tp_native_publish_window_capture(scene, tree);
			return;
		}
		tp_ns_place_role(scene, surface, scene->layers[TP_LAYER_TILE],
			0, 0, state->geometry.x, state->geometry.y,
			state->mapped);
		tp_ns_publish_window(scene, window);
		tree = tp_wire_surface_data(surface);
		if (tree)
			tp_native_publish_window_capture(scene, tree);
		return;
	}
	struct tp_wire_surface *parent_surface = state->parent ?
		tp_wire_window_surface(state->parent) : state->layer_parent ?
		tp_wire_layer_surface(state->layer_parent) : NULL;
	struct surface_tree *parent = parent_surface ?
		tp_wire_surface_data(parent_surface) : NULL;
	struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
	if (tree) {
		tree->keyboard_owner = parent ? parent->keyboard_owner : NULL;
		tree->window = window;
	}
	struct tp_scene_node *anchor = scene->parking;
	if (parent && state->mapped)
		anchor = parent->client ? parent->client->tp_popups : parent->outer;
	tp_ns_place_role(scene, surface, anchor,
		state->popup.x, state->popup.y, state->geometry.x, state->geometry.y,
		state->mapped && parent);
}

void tp_ns_window_configured(struct tp_wire_window *window, uint32_t serial, void *data) {
	(void)data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (tree)
		tp_client_native_configured(tree->client, serial);
}

bool tp_ns_window_launched(struct tp_wire_window *window, const char *token, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	struct tp_client *frame;
	bool focus;
	if (s->stopping || !tree || !tree->client ||
		!tp_launch_token(s, token, tree->client, &frame, &focus))
		return false;
	if (frame) {
		tp_client_destroy_native(tree->client);
		take_frame(scene, tree, window, frame);
	} else if (focus && !s->locked && tp_desktop_reveal(tree->client)) {
		tp_focus(s, tree->client);
	}
	return true;
}

void tp_ns_window_activate(struct tp_wire_window *window, const char *app_id, void *data) {
	(void)app_id;
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (!scene->server->locked && !scene->server->stopping && tree && tree->client &&
		tp_desktop_reveal(tree->client))
		tp_focus(scene->server, tree->client);
}

void tp_ns_window_request(struct tp_wire_window *window,
	const struct tp_wire_window_request *request, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (!tree || !tree->client || !tree->client->mapped || scene->server->locked)
		return;
	struct tp_client *c = tree->client;
	if (request->action == TP_WIRE_WINDOW_FULLSCREEN) {
		struct native_output *output = tp_ns_find_wire_output(scene, request->output);
		if (request->enabled && output)
			tp_client_set_monitor(c, output->monitor, false);
		tp_client_set_fullscreen(c, request->enabled);
	}
}

void tp_ns_window_destroyed(struct tp_wire_window *window, void *data) {
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (surface) {
		struct surface_tree *pre_tree = tp_wire_surface_data(surface);
		/* Unmap (and emit window.close with the live title) before
		 * detach discards the window state. */
		if (pre_tree && pre_tree->client && pre_tree->client->mapped &&
			!tp_launch_is_frame(pre_tree->client))
			tp_client_apply_unmap(pre_tree->client);
		tp_ns_detach(surface, data);
		struct surface_tree *tree = tp_wire_surface_data(surface);
		if (tree) {
			if (tp_launch_is_frame(tree->client)) {
				/* It never drew: the frame waits for the next window. */
				tp_client_drop_window(tree->client);
				tree->client = NULL;
			}
			if (tree->client) {
				tp_client_destroy_native(tree->client);
				tree->client = NULL;
			}
			tree->window = NULL;
			tree->capture = NULL; /* Freed when the window unmapped. */
			tree->fullscreen = false;
			tp_ns_update_buffer(tree, surface);
		}
	}
}
