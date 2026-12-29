/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/cursor.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/input.h"
#include "tam-pane/idle.h"
#include "tam-pane/launch.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/scene.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/swapchain.h"
#include "tam-pane/wire/capture.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/output_layout.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/output_power.h"
#include "tam-pane/presentation.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/tags.h"
#include "tam-pane/tp_backend.h"
#include "tam-pane/tp_output.h"
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/desktop.h"
#include "tam-pane/wire/ime.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/output_control.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/workspace.h"
#include <drm/drm_fourcc.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>
#include "tam-pane/platform/native.h"

#include "native_scene_internal.h"

/* XDG_TOPLEVEL_STATE_FULLSCREEN bit in the wire configure states field. */
enum { NATIVE_FULLSCREEN = 1u << 2 };

static void schedule_sync(struct tp_native_scene *);
static void keyboard_focus(struct tp_native_scene *);
static void lock_surface_changed(struct tp_wire_output *, struct tp_wire_surface *, void *);
static void publish_tags(struct tp_native_scene *);
static void publish_desktop_windows(struct tp_native_scene *);
static bool publish_control(struct tp_native_scene *);
static struct native_output *find_wire_output(struct tp_native_scene *,
	struct tp_wire_output *);

static struct native_output *find_output(struct tp_native_scene *scene,
	const struct tp_monitor *monitor) {
	struct native_output *output;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->monitor == monitor)
			return output;
	return NULL;
}

static struct native_output *find_wire_output(struct tp_native_scene *scene,
	struct tp_wire_output *wire) {
	struct native_output *output;
	if (!wire)
		return NULL;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->wire == wire)
			return output;
	return NULL;
}

static void publish_tags(struct tp_native_scene *scene) {
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link)
		tp_wire_desktop_tags(entry->wire,
			tp_desktop_selection(entry->monitor) & TP_TAG_ALL);
}

static bool window_activated(struct tp_native_scene *scene,
	struct surface_tree *tree) {
	return scene->keyboard && tree &&
		(scene->keyboard == tree->surface || scene->keyboard == tree->keyboard_owner);
}

static void publish_window(struct tp_native_scene *scene, struct tp_wire_window *window) {
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	if (!tree || !state || state->role != TP_WIRE_TOPLEVEL || !state->mapped)
		return;
	struct tp_client *c = tree->client;
	struct native_output *output = c ? find_output(scene, c->mon) : scene->placement;
	tp_wire_desktop_window_state(window, output ? output->wire : NULL,
		c ? c == tp_focused(scene->server) : window_activated(scene, tree),
		c ? c->fullscreen : tree->fullscreen);
}

static void publish_desktop_windows(struct tp_native_scene *scene) {
	struct surface_tree *tree;
	tp_list_for_each(tree, &scene->surfaces, link)
		if (tree->window)
			publish_window(scene, tree->window);
}

static void desktop_window_request(struct tp_wire_window *window,
	enum tp_wire_desktop_action action, struct tp_wire_output *output,
	bool enabled, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->locked || s->stopping)
		return;
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	if (tree && tree->client) {
		struct tp_client *c = tree->client;
		switch (action) {
		case TP_WIRE_DESKTOP_ACTIVATE:
			if (tp_desktop_reveal(c))
				tp_focus(s, c);
			break;
		case TP_WIRE_DESKTOP_FULLSCREEN: {
			struct native_output *out = find_wire_output(scene, output);
			if (enabled && out)
				tp_client_set_monitor(c, out->monitor, false);
			tp_client_set_fullscreen(c, enabled);
			break;
		}
		case TP_WIRE_DESKTOP_CLOSE:
			tp_client_close(c);
			break;
		}
		publish_window(scene, window);
		return;
	}
	switch (action) {
	case TP_WIRE_DESKTOP_ACTIVATE:
		if (!surface)
			return;
		scene->keyboard = surface;
		keyboard_focus(scene);
		publish_desktop_windows(scene);
		schedule_sync(scene);
		break;
	case TP_WIRE_DESKTOP_FULLSCREEN: {
		struct native_output *out = output ? find_wire_output(scene, output) :
			scene->placement;
		if (tree)
			tree->fullscreen = enabled;
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.width = enabled && out ? out->usable.width : 0,
			.height = enabled && out ? out->usable.height : 0,
			.bounds_width = out ? out->usable.width : 0,
			.bounds_height = out ? out->usable.height : 0,
			.states = enabled ? NATIVE_FULLSCREEN : 0,
			.floating = !enabled,
		});
		tp_wire_desktop_window_state(window, out ? out->wire : NULL,
			window_activated(scene, tree), enabled);
		schedule_sync(scene);
		break;
	}
	case TP_WIRE_DESKTOP_CLOSE:
		tp_wire_window_close(window);
		break;
	}
}

static void desktop_workspace_commit(const struct tp_wire_workspace_request *requests,
	size_t n, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->locked || s->stopping)
		return;
	for (size_t i = 0; i < n; i++) {
		struct native_output *out = find_wire_output(scene, requests[i].output);
		if (!out || !requests[i].tag)
			continue;
		if (!requests[i].activate) {
			tp_tags_t cur = tp_desktop_selection(out->monitor);
			if ((cur & tp_tag_mask(requests[i].tag)) == 0)
				continue;
		}
		tp_desktop_tag(out->monitor, requests[i].tag, !requests[i].activate);
	}
	publish_tags(scene);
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

static void finish_frame(struct native_output *output,
	const struct tp_wire_presented *completion) {
	while (output->samples) {
		struct tp_wire_presentation *sample = output->samples;
		output->samples = sample->next;
		struct tp_wire_presented result;
		if (completion) {
			result = *completion;
			if (!sample->direct)
				result.flags &= ~TP_HW_OUTPUT_PRESENT_ZERO_COPY;
		}
		tp_wire_presentation_finish(sample, completion ? &result : NULL,
			output->wire);
	}
	output->lock_token = 0;
	output->submitting = false;
}

static struct native_output *monitor_output(struct tp_monitor *m) {
	struct tp_native_scene *scene = m->server->native_scene;
	return scene ? find_output(scene, m) : NULL;
}

void tp_native_frame_begin(struct tp_monitor *m) {
	struct native_output *output = monitor_output(m);
	if (!output)
		return;
	finish_frame(output, NULL);
	output->submitting = true;
	output->commit_seq = m->output->commit_seq + 1;
	if (m->server->native_lock && !m->server->native_scene->outputs_dirty)
		output->lock_token = tp_wire_lock_frame_token(output->wire);
}

void tp_native_frame_sample(struct tp_monitor *m, struct tp_wire_surface *surface,
	bool direct) {
	if (!tp_wire_surface_has_feedback(surface))
		return;
	struct native_output *output = monitor_output(m);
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
	struct native_output *output = monitor_output(m);
	if (output) {
		bool retry = tp_wire_lock_frame_token(output->wire) != 0;
		finish_frame(output, NULL);
		if (retry)
			tp_scene_damage_output(m);
	}
}

void tp_native_frame_presented(struct tp_monitor *m,
	const struct tp_hw_output_event_present *ev) {
	struct native_output *output = monitor_output(m);
	if (!output || !ev || !output->submitting || output->commit_seq != ev->commit_seq)
		return;
	uint64_t token = output->lock_token;
	bool presented = ev->presented && m->output->enabled;
	struct tp_wire_presented result = {
		.timestamp = ev->when, .sequence = ev->seq, .flags = ev->flags,
		.refresh_ns = ev->refresh > 0 ? (uint32_t)ev->refresh : 0,
		.variable_refresh = m->output->adaptive_sync_status == TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED,
	};
	finish_frame(output, presented ? &result : NULL);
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
	struct native_output *output = monitor_output(m);
	if (!output || !ev || !ev->state)
		return;
	uint32_t changed = ev->state->committed;
	if (output->submitting && (output->commit_seq != m->output->commit_seq ||
		(changed & (TP_HW_OUTPUT_STATE_ENABLED | TP_HW_OUTPUT_STATE_MODE |
			TP_HW_OUTPUT_STATE_SCALE | TP_HW_OUTPUT_STATE_TRANSFORM))))
		finish_frame(output, NULL);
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

static void surface_destroyed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	schedule_sync(scene);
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
	tp_list_init(&tree->frame_link);
	tp_list_insert(scene->surfaces.prev, &tree->link);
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

static void preserve_panel_hover(struct tp_native_scene *, struct tp_wire_surface *);

static void surface_committed(struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
	if (surface != scene->cursor_surface)
		update_buffer(tree, surface);
	sync_children(scene, surface, tree);
	if (!tp_list_empty(&scene->server->presentations))
		tp_presentations_schedule(scene->server);
	schedule_sync(scene);
	if (surface == scene->drag_icon || tp_wire_surface_parent(surface))
		tp_scene_node_set_enabled(tree->outer, tp_scene_node_buffer(tree->buffer) != NULL);
	if (tree->window)
		tp_native_publish_window_capture(scene, tree);
	else if (tree->capture)
		tp_wire_capture_damage(tree->capture, TP_WIRE_CAPTURE_CONTENT, NULL);
	if (surface == scene->cursor_surface)
		tp_native_publish_capture_cursors(scene);
	preserve_panel_hover(scene, surface);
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

static void ime_popup_changed(struct tp_wire_surface *surface,
	const struct tp_wire_shell_box *box, void *data) {
	struct tp_native_scene *scene = data;
	if (!box) {
		detach(surface, scene);
		return;
	}
	if (!scene->finishing)
		place_role(scene, surface, scene->ime_overlay, box->x, box->y, 0, 0, true);
}

static void position_drag_icon(struct tp_native_scene *scene) {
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
	schedule_sync(scene);
}

static void drag_icon_changed(struct tp_wire_surface *surface,
	int32_t x, int32_t y, void *data) {
	struct tp_native_scene *scene = data;
	if (scene->drag_icon != surface) {
		if (scene->drag_icon)
			detach(scene->drag_icon, scene);
		if (surface) {
			place_role(scene, surface, scene->drag_overlay, 0, 0, 0, 0,
				tp_wire_surface_current(surface)->buffer != NULL);
			tp_scene_node_raise_to_top(scene->drag_overlay);
		}
		scene->drag_icon = surface;
	}
	scene->drag_x = x;
	scene->drag_y = y;
	position_drag_icon(scene);
}

static bool allow_drag(struct tp_wire_surface *origin, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	return !scene->finishing && !s->locked && scene->pointer == origin &&
		!scene->grab && s->grab.mode == TP_GRAB_NONE;
}

static void drag_changed(bool active, void *data) {
	struct tp_native_scene *scene = data;
	scene->dragging = active;
	if (active) {
		scene->drag_buttons = true;
		scene->pointer = NULL;
	}
	schedule_sync(scene);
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
	schedule_sync(scene);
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

static void client_connected(int pid, void *data) {
	tp_launch_connected(data, pid);
}

/* The window takes over the frame that opened when its program was launched. */
static void take_frame(struct tp_native_scene *scene, struct surface_tree *tree,
	struct tp_wire_window *window, struct tp_client *frame) {
	tree->client = frame;
	frame->wire_buffer = tree->buffer;
	output_hint(tree->surface, find_output(scene, frame->mon));
	tp_client_take_window(frame, window);
}

static void window_initial(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	struct native_output *output = scene->placement;
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (state->role == TP_WIRE_TOPLEVEL) {
		if (scene->server->native_public) {
			struct surface_tree *tree = surface_tree(scene, surface);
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
			struct native_output *selected = find_output(scene, scene->server->selmon);
			if (selected)
				output = selected;
		}
		output_hint(surface, output);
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
			output = find_output(scene, owner->client->mon);
		else if (state->layer_parent)
			output = find_wire_output(scene, tp_wire_layer_current(state->layer_parent)->output);
		int x, y;
		if (output && parent && tp_scene_node_coords(parent->outer, &x, &y)) {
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
				place_role(scene, surface, c->tp_content, 0, 0,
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
				detach(surface, scene);
			}
			publish_window(scene, window);
			tp_native_publish_window_capture(scene, tree);
			return;
		}
		place_role(scene, surface, scene->layers[TP_LAYER_TILE],
			0, 0, state->geometry.x, state->geometry.y,
			state->mapped);
		publish_window(scene, window);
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
	struct surface_tree *tree = surface_tree(scene, surface);
	if (tree) {
		tree->keyboard_owner = parent ? parent->keyboard_owner : NULL;
		tree->window = window;
	}
	struct tp_scene_node *anchor = scene->parking;
	if (parent && state->mapped)
		anchor = parent->client ? parent->client->tp_popups : parent->outer;
	place_role(scene, surface, anchor,
		state->popup.x, state->popup.y, state->geometry.x, state->geometry.y,
		state->mapped && parent);
}

static void window_configured(struct tp_wire_window *window, uint32_t serial, void *data) {
	(void)data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (tree)
		tp_client_native_configured(tree->client, serial);
}

static bool window_launched(struct tp_wire_window *window, const char *token, void *data) {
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

static void window_activate(struct tp_wire_window *window, const char *app_id, void *data) {
	(void)app_id;
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (!scene->server->locked && !scene->server->stopping && tree && tree->client &&
		tp_desktop_reveal(tree->client))
		tp_focus(scene->server, tree->client);
}

static void window_request(struct tp_wire_window *window,
	const struct tp_wire_window_request *request, void *data) {
	struct tp_native_scene *scene = data;
	struct surface_tree *tree = tp_wire_surface_data(tp_wire_window_surface(window));
	if (!tree || !tree->client || !tree->client->mapped || scene->server->locked)
		return;
	struct tp_client *c = tree->client;
	if (request->action == TP_WIRE_WINDOW_FULLSCREEN) {
		struct native_output *output = find_wire_output(scene, request->output);
		if (request->enabled && output)
			tp_client_set_monitor(c, output->monitor, false);
		tp_client_set_fullscreen(c, request->enabled);
	}
}

static void window_destroyed(struct tp_wire_window *window, void *data) {
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	if (surface) {
		struct surface_tree *pre_tree = tp_wire_surface_data(surface);
		/* Unmap (and emit window.close with the live title) before
		 * detach discards the window state. */
		if (pre_tree && pre_tree->client && pre_tree->client->mapped &&
			!tp_launch_is_frame(pre_tree->client))
			tp_client_apply_unmap(pre_tree->client);
		detach(surface, data);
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
			update_buffer(tree, surface);
		}
	}
}

static void layer_created(struct tp_wire_layer *layer, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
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
	tp_pointer_cancel_bar(scene->server, surface);
	struct surface_tree *tree = surface_tree(scene, surface);
	if (tree)
		tree->keyboard_owner = surface;
	place_role(scene, surface, scene->layers[scene_layer[state->layer]],
		state->box.x, state->box.y, 0, 0, state->mapped && state->visible);
}

static void layer_destroyed(struct tp_wire_layer *layer, void *data) {
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	struct tp_native_scene *scene = data;
	tp_pointer_cancel_bar(scene->server, surface);
	detach(surface, data);
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (tree)
		update_buffer(tree, surface);
}

static void layer_usable(struct tp_wire_output *output,
	const struct tp_wire_shell_box *box, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
		if (entry->wire != output)
			continue;
		bool changed = !entry->reserved || memcmp(box, &entry->usable, sizeof(*box));
		entry->usable = *box;
		entry->reserved = true;
		if (scene->server->native_public && changed) {
			tp_layers_arrange(entry->monitor);
			tp_arrange(entry->monitor);
		}
		if (entry == scene->placement)
			tp_scene_node_set_position(scene->layers[TP_LAYER_TILE],
				box->x, box->y, NULL, NULL);
		break;
	}
	schedule_sync(scene);
}

bool tp_native_layer_usable(const struct tp_monitor *monitor, struct tp_rect *box) {
	struct tp_native_scene *scene = monitor->server->native_scene;
	struct native_output *entry = scene ? find_output(scene, (struct tp_monitor *)monitor) : NULL;
	if (!entry || !entry->reserved)
		return false;
	*box = (struct tp_rect){entry->usable.x, entry->usable.y,
		entry->usable.width, entry->usable.height};
	return true;
}

static void remove_output(struct tp_native_scene *scene, struct native_output *entry) {
	if (scene->placement == entry)
		scene->placement = NULL;
	finish_frame(entry, NULL);
	struct surface_tree *tree, *next;
	tp_list_for_each_safe(tree, next, &entry->frame_waiters, frame_link) {
		tp_list_remove(&tree->frame_link);
		tp_list_init(&tree->frame_link);
	}
	/* Removal frees the capture target, then closes layers on the output.
	 * Closing one under the pointer updates every capture cursor. */
	entry->capture = NULL;
	tp_wire_output_remove(entry->wire);
	tp_list_remove(&entry->link);
	free(entry);
}

static bool fill_output_state(struct tp_hw_output *output,
	const struct tp_wire_output_config *cfg, struct tp_hw_output_state *state) {
	tp_hw_output_state_init(state);
	tp_hw_output_state_set_enabled(state, cfg->enabled);
	if (!cfg->enabled)
		return true;
	if (cfg->mode.key) {
		struct tp_output snap;
		tp_output_snapshot(output, &snap);
		size_t idx = cfg->mode.key - 1;
		if (idx >= snap.modes_len || !snap.modes[idx].wlr)
			return false;
		tp_hw_output_state_set_mode(state, snap.modes[idx].wlr);
	} else {
		tp_hw_output_state_set_custom_mode(state, cfg->mode.width, cfg->mode.height,
			cfg->mode.refresh_mhz);
	}
	tp_hw_output_state_set_scale(state, (float)cfg->scale / 256.0f);
	tp_hw_output_state_set_transform(state, (enum tp_hw_output_transform)cfg->transform);
	tp_hw_output_state_set_adaptive_sync_enabled(state, cfg->adaptive_sync);
	return true;
}

static bool control_configure(const struct tp_wire_output_config *configs, size_t n,
	bool test, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->stopping || n > TP_BACKEND_STATES_MAX)
		return false;
	struct tp_hw_backend_output_state states[TP_BACKEND_STATES_MAX] = {0};
	size_t states_len = 0;
	for (size_t i = 0; i < n; i++) {
		struct native_output *entry = find_wire_output(scene, configs[i].output);
		if (!entry || !entry->monitor || !entry->monitor->output)
			goto fail;
		if (!fill_output_state(entry->monitor->output, &configs[i], &states[states_len].base))
			goto fail;
		states[states_len].output = entry->monitor->output;
		states_len++;
	}
	bool ok = tp_backend_registry_test_or_commit(&s->backends, states, states_len, !test);
	if (ok && !test) {
		s->output_mgmt_applying = true;
		for (int pass = 0; pass < 2; pass++) {
			for (size_t i = 0; i < n; i++) {
				if ((pass == 0) != configs[i].enabled)
					continue;
				struct native_output *entry = find_wire_output(scene, configs[i].output);
				struct tp_monitor *m = entry->monitor;
				struct tp_hw_output *out = m->output;
				if (configs[i].enabled) {
					tp_output_layout_add(s->output_layout, out, configs[i].x, configs[i].y);
					tp_monitor_output_management_state(s, m, true);
				} else {
					tp_monitor_output_management_state(s, m, false);
					tp_output_layout_remove(s->output_layout, out);
				}
			}
		}
		s->output_mgmt_applying = false;
		tp_desktop_update(s);
		tp_arrange_all(s);
		tp_session_lock_arrange(s);
		tp_focus_refresh(s);
		tp_output_mgmt_update(s);
		tp_native_outputs_changed(s);
	}
	for (size_t i = 0; i < states_len; i++)
		tp_hw_output_state_finish(&states[i].base);
	return ok;

fail:
	for (size_t i = 0; i < states_len; i++)
		tp_hw_output_state_finish(&states[i].base);
	return false;
}

static bool control_set_power(struct tp_wire_output *wire, bool enabled, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry = find_wire_output(scene, wire);
	if (!entry || !entry->monitor || scene->finishing || scene->server->stopping)
		return false;
	return tp_output_power_set(scene->server, entry->monitor->output, enabled);
}

static bool control_set_gamma(struct tp_wire_output *wire, const uint16_t *table,
	uint32_t size, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry = find_wire_output(scene, wire);
	if (!entry || !entry->monitor || scene->finishing || scene->server->stopping)
		return false;
	return tp_gamma_set_native_client(entry->monitor, table, size);
}

static bool publish_control(struct tp_native_scene *scene) {
	size_t n = 0;
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link)
		n++;
	if (n == 0)
		return true;
	struct tp_wire_output_head *specs = calloc(n, sizeof(*specs));
	struct tp_wire_output_mode (*modes)[TP_OUTPUT_MAX_MODES] =
		calloc(n, sizeof(*modes));
	if (!specs || !modes) {
		free(specs);
		free(modes);
		return false;
	}
	size_t i = 0;
	tp_list_for_each(entry, &scene->outputs, link) {
		struct tp_monitor *m = entry->monitor;
		struct tp_hw_output *o = m->output;
		struct tp_rect area = m->area;
		struct tp_output snap;
		tp_output_snapshot(o, &snap);
		uint32_t current_key = 0;
		size_t mode_count = snap.modes_len;
		if (mode_count > TP_OUTPUT_MAX_MODES)
			mode_count = TP_OUTPUT_MAX_MODES;
		for (size_t mi = 0; mi < mode_count; mi++) {
			modes[i][mi] = (struct tp_wire_output_mode){
				.key = (uint32_t)(mi + 1),
				.width = snap.modes[mi].width,
				.height = snap.modes[mi].height,
				.refresh_mhz = snap.modes[mi].refresh,
				.preferred = snap.modes[mi].preferred,
			};
			if (snap.modes[mi].wlr && snap.modes[mi].wlr == o->current_mode)
				current_key = modes[i][mi].key;
		}
		struct tp_wire_output_mode current = {
			.key = current_key,
			.width = o->width,
			.height = o->height,
			.refresh_mhz = o->refresh,
			.preferred = false,
		};
		if (current_key) {
			size_t idx = current_key - 1;
			current = modes[i][idx];
		}
		size_t gamma_size = tp_hw_output_get_gamma_size(o);
		if (gamma_size < 2)
			gamma_size = TP_GAMMA_LUT_SIZE;
		specs[i] = (struct tp_wire_output_head){
			.config = {
				.output = entry->wire,
				.mode = current,
				.x = area.x,
				.y = area.y,
				.transform = o->transform,
				.scale = (int32_t)lroundf(o->scale * 256.0f),
				.enabled = true,
				.adaptive_sync = o->adaptive_sync_status ==
					TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED,
			},
			.modes = mode_count ? modes[i] : NULL,
			.mode_count = mode_count,
			.power_supported = true,
			.powered = o->enabled,
			.gamma_size = (uint32_t)gamma_size,
		};
		i++;
	}
	bool ok = tp_wire_output_control_publish(scene->display, specs, n);
	free(specs);
	free(modes);
	return ok;
}

/* wlroots declares this on the renderer impl; expose the call for format
 * collection without pulling egl internals into the host. */
const struct tp_hw_drm_format_set *tp_hw_renderer_get_render_formats(
	struct tp_hw_renderer *renderer);

static bool dmabuf_importable(const struct tp_wire_dmabuf *dmabuf, void *data) {
	struct tp_native_scene *scene = data;
	if (!dmabuf)
		return false;
	for (size_t i = 0; i < scene->format_count; i++)
		if (scene->formats[i].format == dmabuf->format &&
			scene->formats[i].modifier == dmabuf->modifier)
			return true;
	return false;
}

static bool collect_dmabuf_formats(struct tp_native_scene *scene) {
	struct tp_hw_renderer *renderer = scene->server->renderer;
	int fd = renderer ? tp_hw_renderer_get_drm_fd(renderer) : -1;
	if (fd < 0)
		return true;
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISCHR(st.st_mode))
		return true;
	scene->device = st.st_rdev;
	const struct tp_hw_drm_format_set *set = tp_hw_renderer_get_render_formats(renderer);
	if (!set)
		return true;
	static const uint32_t wanted[] = {
		DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888,
	};
	size_t count = 0;
	for (size_t wi = 0; wi < sizeof(wanted) / sizeof(wanted[0]); wi++) {
		const struct tp_hw_drm_format *fmt = tp_hw_drm_format_set_get(set, wanted[wi]);
		if (!fmt)
			continue;
		count += fmt->len ? fmt->len : 1;
	}
	if (!count)
		return true;
	scene->formats = calloc(count, sizeof(*scene->formats));
	if (!scene->formats)
		return false;
	for (size_t wi = 0; wi < sizeof(wanted) / sizeof(wanted[0]); wi++) {
		const struct tp_hw_drm_format *fmt = tp_hw_drm_format_set_get(set, wanted[wi]);
		if (!fmt)
			continue;
		if (!fmt->len) {
			scene->formats[scene->format_count++] = (struct tp_wire_dmabuf_format){
				.format = fmt->format, .modifier = DRM_FORMAT_MOD_LINEAR,
			};
			continue;
		}
		for (size_t mi = 0; mi < fmt->len; mi++)
			scene->formats[scene->format_count++] = (struct tp_wire_dmabuf_format){
				.format = fmt->format, .modifier = fmt->modifiers[mi],
			};
	}
	return true;
}

static bool sync_outputs(struct tp_native_scene *scene) {
	struct tp_monitor *m;
	bool ok = true;
	tp_list_for_each(m, &scene->server->monitors, link) {
		struct native_output *entry = find_output(scene, m);
		struct tp_hw_output *o = m->output;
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
			if (entry->lock_surface)
				lock_surface_changed(entry->wire, entry->lock_surface, scene);
			if (tp_wire_lock_frame_token(entry->wire))
				tp_scene_damage_output(m);
			if (!entry->reserved)
				entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
			tp_native_publish_output_capture(scene, entry);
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
		tp_list_init(&entry->frame_waiters);
		tp_wire_lock_output_quiescent(entry->wire, !o->enabled);
		entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
		tp_list_insert(scene->outputs.prev, &entry->link);
		tp_native_publish_output_capture(scene, entry);
		if (tp_wire_lock_frame_token(entry->wire))
			tp_scene_damage_output(m);
	}
	if (!scene->placement && !tp_list_empty(&scene->outputs))
		scene->placement = tp_container_of(scene->outputs.next, scene->placement, link);
	struct tp_scene_node *root = scene->layers[TP_LAYER_TILE];
	tp_scene_node_set_enabled(root, scene->placement != NULL);
	if (scene->placement) {
		const struct tp_wire_shell_box *box = &scene->placement->usable;
		tp_scene_node_set_position(root, box->x, box->y, NULL, NULL);
	}
	if (ok)
		ok = publish_control(scene);
	if (ok)
		publish_tags(scene);
	if (ok)
		tp_native_publish_capture_cursors(scene);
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
	int layer = -1;
	for (struct tp_scene_node *node = tree->outer; node && layer < 0;
			node = tp_scene_node_parent(node))
		layer = tp_scene_node_slot_layer(node);
	visible = visible && layer >= 0 && scene->server->layer_enabled[layer];
	bool idle_visible = false;
	tp_scene_node_wh(tree->buffer, &box.w, &box.h);
	struct surface_tree *owner = tp_wire_surface_data(tree->keyboard_owner);
	bool feedback = tp_wire_surface_has_feedback(tree->surface);
	struct native_output *entry, *best = NULL, *pacing = NULL;
	tp_list_for_each(entry, &scene->outputs, link) {
		struct tp_rect hit;
		bool entered = visible && tp_rect_intersection(&hit, &box, &entry->monitor->area);
		if (!entered && owner && owner->client) {
			struct tp_rect copy;
			entered = tp_presentation_copy_bounds(owner->client, entry->monitor,
				tree->buffer, &copy) && tp_rect_intersection(&hit, &copy, &entry->monitor->area);
		}
		if (scene->cursor_surface == tree->surface)
			entered = tp_cursor_output_box(scene->server->cursor, entry->monitor->output, &hit);
		tp_wire_surface_output(tree->surface, entry->wire, entered);
		if (entered && entry->monitor->output->enabled &&
			scene->cursor_surface != tree->surface) {
			idle_visible = true;
			if (!pacing || entry->monitor->output->refresh >
				pacing->monitor->output->refresh)
				pacing = entry;
			if (feedback)
				tp_monitor_schedule_frame(entry->monitor);
		}
		if (entered && (!best || entry->monitor->output->scale > best->monitor->output->scale))
			best = entry;
	}
	tp_list_remove(&tree->frame_link);
	tp_list_init(&tree->frame_link);
	if (pacing && tp_wire_surface_has_frame(tree->surface)) {
		tp_list_insert(pacing->frame_waiters.prev, &tree->frame_link);
		tp_monitor_schedule_frame(pacing->monitor);
	}
	output_hint(tree->surface, best);
	tp_wire_idle_surface_visible(tree->surface, idle_visible);
}

static struct tp_wire_surface *lock_keyboard(struct tp_native_scene *scene) {
	int x, y;
	if (surface_visible(scene->lock_keyboard, &x, &y))
		return scene->lock_keyboard;
	struct native_output *output = find_output(scene, scene->server->selmon);
	if (output && output->monitor->output->enabled &&
		surface_visible(output->lock_surface, &x, &y))
		return output->lock_surface;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->monitor->output->enabled &&
			surface_visible(output->lock_surface, &x, &y))
			return output->lock_surface;
	return NULL;
}

static void update_ime_geometry(struct tp_native_scene *scene,
	struct tp_wire_surface *target) {
	struct surface_tree *tree = tp_wire_surface_data(target);
	struct tp_rect visible = {0};
	int x, y;
	if (!tree || !surface_visible(target, &visible.x, &visible.y) ||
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

static void keyboard_focus(struct tp_native_scene *scene) {
	struct tp_wire_surface *target = scene->grab ? tp_wire_window_surface(scene->grab) :
		scene->keyboard;
	int x, y;
	if (scene->grab && !surface_visible(target, &x, &y))
		target = scene->keyboard;
	/* A layer that held the keyboard has closed: return it to the window. */
	if (!surface_visible(target, &x, &y))
		target = scene->server->native_public ?
			tp_client_wire_surface(tp_focused(scene->server)) : NULL;
	if (!surface_visible(target, &x, &y))
		target = NULL;
	if (!scene->server->locked && !scene->finishing)
		target = tp_wire_layer_keyboard_focus(scene->display, target);
	else
		target = !scene->finishing && scene->server->native_lock ?
			lock_keyboard(scene) : NULL;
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
		update_ime_geometry(scene, ime_focus);
	scene->ime_focus = ime_focus;
	if (!s->native_public && had_focus && !scene->owns_keyboard && !s->locked && !s->stopping)
		tp_focus_refresh(s);
	publish_desktop_windows(scene);
}

void tp_native_focus_client(struct tp_server *s, struct tp_client *c) {
	struct tp_native_scene *scene = s->native_scene;
	if (scene && s->native_public && !scene->finishing) {
		scene->keyboard = tp_client_wire_surface(c);
		schedule_sync(scene);
	}
}

static void layer_focus_changed(void *data) {
	schedule_sync(data);
}

/* A panel that took the keyboard and then asks only on demand keeps it, until
 * a press or a command gives it to something else. The pointer passing over a
 * window does not count (tp_native_pointer_busy). */
static void layer_yielded(struct tp_wire_layer *layer, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	if (tp_wire_seat_keyboard_focused(scene->display) == surface)
		scene->keyboard = scene->panel = surface;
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
static void preserve_panel_hover(struct tp_native_scene *scene, struct tp_wire_surface *surface) {
	double x, y;
	if (!tp_wire_seat_resize_hover(scene->seat, surface, &x, &y))
		return;
	struct tp_server *s = scene->server;
	struct tp_wire_window *popup = tp_wire_surface_window(surface);
	bool panel_popup = popup && popup == scene->grab && tp_wire_window_current(popup)->layer_parent;
	int lx, ly;
	if ((!panel_popup && surface != scene->panel) || s->locked || scene->button_count ||
	    scene->dragging || scene->pointer != surface || !surface_visible(surface, &lx, &ly))
		return;
	double px = lx + x, py = ly + y;
	if (tp_monitor_at(s, px, py) != tp_monitor_at(s, s->cursor->x, s->cursor->y) ||
	    pointer_hit_at(scene, px, py, &x, &y) != surface ||
	    !tp_cursor_warp(s->cursor, NULL, px, py))
		return;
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
	keyboard_focus(scene);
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
	struct native_output *output = find_wire_output(scene, state->output);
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
	schedule_sync(s->native_scene);
}

bool tp_native_pointer_motion(struct tp_server *s, uint32_t time) {
	struct tp_native_scene *scene = s->native_scene;
	if (!scene || scene->finishing)
		return false;
	double x = 0, y = 0;
	int lx, ly;
	struct tp_wire_surface *hit = NULL;
	if (scene->button_count && !scene->drag_buttons) {
		if ((!s->locked || s->native_lock) && surface_visible(scene->pointer, &lx, &ly)) {
			hit = scene->pointer;
			x = s->cursor->x - lx;
			y = s->cursor->y - ly;
		}
	} else {
		hit = pointer_hit(scene, &x, &y);
	}
	scene->pointer = scene->dragging ? NULL : hit;
	tp_wire_seat_pointer_focus(scene->seat, hit, fixed(x), fixed(y));
	select_layer_output(scene);
	if (scene->dragging) {
		position_drag_icon(scene);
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
			sync_membership(scene, cursor);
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
		keyboard_focus(scene);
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
	keyboard_focus(scene);
	schedule_sync(scene);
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
		schedule_sync(scene);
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
	keyboard_focus(scene);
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
	tp_native_publish_capture_cursors(scene);
	schedule_sync(scene);
}

void tp_native_frame_done(struct tp_monitor *monitor, uint32_t time) {
	struct native_output *output = monitor_output(monitor);
	struct surface_tree *tree, *next;
	if (output) {
		tp_list_for_each_safe(tree, next, &output->frame_waiters, frame_link) {
			tp_list_remove(&tree->frame_link);
			tp_list_init(&tree->frame_link);
			int x, y;
			if (surface_visible(tree->surface, &x, &y))
				tp_wire_surface_frame_done(tree->surface, time);
		}
	}
	struct tp_native_scene *scene = monitor->server->native_scene;
	struct tp_rect box;
	if (scene && scene->cursor_surface &&
		tp_cursor_output_box(scene->server->cursor, monitor->output, &box))
		tp_wire_surface_frame_done(scene->cursor_surface, time);
}

static bool lock_allowed(void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->stopping || (s->locked && !s->native_lock))
		return false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link)
		if (!m->disabled && m->output->enabled && !find_output(scene, m))
			return false;
	return true;
}

static bool lock_ready(void *data) {
	struct tp_native_scene *scene = data;
	return !scene->outputs_dirty && !scene->syncing_outputs && lock_allowed(scene);
}

static void lock_changed(bool locked, void *data) {
	struct tp_native_scene *scene = data;
	tp_session_lock_set_native(scene->server, locked);
}

static void lock_frame_needed(struct tp_wire_output *wire, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *output = find_wire_output(scene, wire);
	if (output)
		tp_scene_damage_output(output->monitor);
	/* A freshly created wire output schedules after it is linked below. */
}

static void lock_surface_changed(struct tp_wire_output *wire,
	struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *output = find_wire_output(scene, wire);
	if (!output)
		return;
	if (output->lock_surface && output->lock_surface != surface) {
		if (scene->lock_keyboard == output->lock_surface)
			scene->lock_keyboard = NULL;
		detach(output->lock_surface, scene);
	}
	output->lock_surface = surface;
	if (surface) {
		struct tp_rect area = output->monitor->area;
		struct surface_tree *tree = surface_tree(scene, surface);
		if (tree) {
			tree->keyboard_owner = surface;
			place_role(scene, surface, scene->layers[TP_LAYER_LOCK], area.x, area.y,
				0, 0, output->monitor->output->enabled);
		}
	}
	schedule_sync(scene);
}

static void idle_inhibited_changed(bool inhibited, void *data) {
	struct tp_native_scene *scene = data;
	scene->server->native_idle_inhibited = inhibited;
	if (!scene->finishing && !scene->server->stopping)
		tp_idle_update_inhibit(scene->server);
}

void tp_native_idle_external(struct tp_server *s, bool inhibited) {
	if (s->native_scene)
		tp_wire_idle_external_inhibited(s->native_scene->display, inhibited);
}

void tp_native_idle_activity(struct tp_server *s) {
	if (s->native_scene)
		tp_wire_idle_activity(s->native_scene->display);
}

bool tp_native_shortcuts_inhibited(const struct tp_server *s) {
	return s->native_scene && s->native_scene->owns_keyboard &&
		tp_wire_shortcuts_inhibited(s->native_scene->display);
}

/* The window that asked keeps Meta-drag and Meta-wheel while the pointer is
 * over it. A bar or panel above it, and every other window, do not. */
bool tp_native_mouse_inhibited(struct tp_server *s) {
	if (!tp_native_shortcuts_inhibited(s) || tp_native_layer_at(s))
		return false;
	struct tp_hw_surface *surface = NULL;
	struct tp_client *c =
		tp_client_at(s, s->cursor->x, s->cursor->y, &surface, NULL, NULL);
	return c && tp_wire_shortcuts_inhibited_by(s->native_scene->display,
		tp_client_wire_surface(c));
}

bool tp_native_locker_running(const struct tp_server *s) {
	return s->native_scene && tp_wire_display_has_locker(s->native_scene->display);
}

void tp_native_drop_locker(struct tp_server *s) {
	if (s->native_scene)
		tp_wire_display_drop_locker(s->native_scene->display);
}

bool tp_native_lock_has_owner(const struct tp_server *s) {
	return s->native_scene && tp_wire_lock_has_owner(s->native_scene->display);
}

size_t tp_native_lock_surface_count(const struct tp_server *s) {
	if (!s->native_scene)
		return 0;
	size_t count = 0;
	struct native_output *output;
	tp_list_for_each(output, &s->native_scene->outputs, link)
		if (output->lock_surface && output->monitor->output->enabled)
			count++;
	return count;
}

static void sync_scene(void *data) {
	struct tp_native_scene *scene = data;
	if (scene->outputs_dirty) {
		scene->outputs_dirty = false;
		scene->syncing_outputs = true;
		bool ok = sync_outputs(scene);
		scene->syncing_outputs = false;
		if (ok)
			tp_wire_lock_maybe_ack(scene->display);
		else
			tam_log_error("native scene: cannot publish output state");
	}
	select_layer_output(scene);
	struct surface_tree *tree;
	tp_list_for_each(tree, &scene->surfaces, link)
		sync_membership(scene, tree);
	keyboard_focus(scene);
	if (scene->ime_focus)
		update_ime_geometry(scene, scene->ime_focus);
	tp_pointer_refocus_now(scene->server);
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
	tp_native_outputs_changed(monitor->server);
	if (entry)
		remove_output(scene, entry);
}

void tp_native_tags_changed(struct tp_server *server) {
	if (server->native_scene)
		publish_tags(server->native_scene);
}

void tp_server_finish_native_scene(struct tp_server *server) {
	struct tp_native_scene *scene = server->native_scene;
	if (!scene)
		return;
	scene->finishing = true;
	tam_loop_defer_cancel(server->event_loop, sync_scene, scene);
	/* A physical release can arrive after the private display is gone. */
	if (scene->seat && server->kb_group) {
		struct tp_hw_keyboard *kb = &server->kb_group->keyboard;
		for (size_t i = 0; i < kb->num_keycodes; i++) {
			uint32_t key = kb->keycodes[i];
			if (tp_wire_seat_ime_owns_key(scene->seat, key))
				server->kb_consumed_keys[key / 64] |= UINT64_C(1) << (key % 64);
		}
		tp_wire_seat_set_ime_routing(scene->seat, false);
	}
	server->native_scene = NULL;
	struct native_output *output;
	tp_list_for_each(output, &scene->outputs, link)
		finish_frame(output, NULL);
	tp_wire_display_destroy(scene->display);
	server->native_idle_inhibited = false;
	if (!server->stopping)
		tp_idle_update_inhibit(server);
	if (scene->owns_keyboard && !server->stopping && !server->locked)
		tp_focus_refresh(server);
	struct native_output *entry, *next;
	tp_list_for_each_safe(entry, next, &scene->outputs, link) {
		tp_list_remove(&entry->link);
		free(entry);
	}
	for (int i = 0; i < TP_LAYER_COUNT; i++)
		tp_scene_node_destroy(scene->layers[i]);
	tp_scene_node_destroy(scene->ime_overlay);
	tp_scene_node_destroy(scene->drag_overlay);
	tp_scene_node_destroy(scene->parking);
	free(scene->formats);
	free(scene);
}

bool tp_server_adopt_native_scene(struct tp_server *server, int fd) {
	return tp_server_adopt_native_peer(server, fd, 0);
}

static bool start_native_scene(struct tp_server *server) {
	if (server->native_scene)
		return true;
	struct tp_native_scene *scene = calloc(1, sizeof(*scene));
	if (!scene)
		return false;
	server->native_scene = scene;
	scene->server = server;
	tp_list_init(&scene->outputs);
	tp_list_init(&scene->surfaces);
	if (!collect_dmabuf_formats(scene))
		goto fail_scene;
	const enum tp_layer layers[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TILE, TP_LAYER_TOP, TP_LAYER_OVERLAY,
		TP_LAYER_LOCK,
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
	scene->drag_overlay = tp_scene_tree_anchor(server, TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	scene->ime_overlay = tp_scene_tree_anchor(server, TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	if (!scene->drag_overlay || !scene->ime_overlay)
		goto fail_scene;
	tp_scene_node_set_input_enabled(scene->drag_overlay, false);
	scene->display = tp_wire_display_create(server->event_loop);
	if (scene->display && server->native_public)
		tp_wire_display_on_connect(scene->display, client_connected, server);
	struct tp_wire_surface_options surface_opts = {
		.committed = surface_committed, .destroyed = surface_destroyed,
		.subsurface_detached = detach, .data = scene,
	};
	if (scene->format_count) {
		surface_opts.device = scene->device;
		surface_opts.formats = scene->formats;
		surface_opts.format_count = scene->format_count;
		surface_opts.importable = dmabuf_importable;
	}
	if (!scene->display ||
		!tp_wire_surface_enable(scene->display, &surface_opts) ||
		!tp_wire_shell_enable(scene->display, &(struct tp_wire_shell_options){
			.initial = window_initial, .configured = window_configured, .changed = window_changed,
			.request = window_request, .activate = window_activate,
			.launched = window_launched,
			.destroyed = window_destroyed, .grab_changed = grab_changed, .data = scene,
		}) ||
		!tp_wire_layer_enable(scene->display, &(struct tp_wire_layer_options){
			.created = layer_created, .changed = layer_changed, .destroyed = layer_destroyed,
			.usable = layer_usable, .focus_changed = layer_focus_changed,
			.yielded = layer_yielded, .data = scene,
		}) ||
		!tp_wire_desktop_enable(scene->display, &(struct tp_wire_desktop_options){
			.window_request = desktop_window_request,
			.workspace_commit = desktop_workspace_commit, .data = scene,
		}) ||
		!tp_wire_output_control_init(scene->display, &(struct tp_wire_output_control_options){
			.configure = control_configure, .set_power = control_set_power,
			.set_gamma = control_set_gamma, .data = scene,
		}))
		goto fail_scene;
	scene->seat = tp_wire_seat_enable(scene->display, &(struct tp_wire_seat_options){
		.name = "seat0", .cursor = update_cursor, .data = scene,
	});
	if (!scene->seat)
		goto fail_scene;
	tp_wire_seat_set_ime_routing(scene->seat, false);
	if (!tp_wire_seat_keymap(scene->seat, &server->tam_keymap,
			server->settings.repeat_rate, server->settings.repeat_delay) ||
		!tp_wire_data_enable(scene->display, &(struct tp_wire_data_options){
			.allow_drag = allow_drag, .icon = drag_icon_changed,
			.drag_changed = drag_changed, .data = scene,
		}) ||
		!tp_wire_lock_idle_enable(scene->display, &(struct tp_wire_lock_idle_options){
			.lock_allowed = lock_allowed, .lock_ready = lock_ready, .lock_changed = lock_changed,
			.lock_frame_needed = lock_frame_needed, .lock_surface_changed = lock_surface_changed,
			.idle_inhibited_changed = idle_inhibited_changed, .data = scene,
		}) ||
		!tp_wire_capture_enable(scene->display, &(struct tp_wire_capture_options){
			.data = scene, .device = scene->device, .formats = scene->formats,
			.format_count = scene->format_count, .request = tp_native_capture_request,
		}) ||
		!tp_wire_ime_enable(scene->display, &(struct tp_wire_ime_options){
			.popup = ime_popup_changed, .data = scene,
		}) || !sync_outputs(scene))
		goto fail_scene;
	tp_wire_shell_locked(scene->display, server->locked);
	select_layer_output(scene);
	tp_input_update_caps(server);
	if (server->kb_group) {
		struct tp_hw_keyboard *keyboard = &server->kb_group->keyboard;
		tp_native_modifiers(server, &keyboard->modifiers);
		uint32_t time = (uint32_t)tam_monotonic_ms();
		for (size_t i = 0; i < keyboard->num_keycodes; i++)
			if (!tp_keyboard_key_consumed(server, keyboard->keycodes[i]))
				tp_wire_seat_key(scene->seat, time, keyboard->keycodes[i], true);
	}
	tp_idle_update_inhibit(server);
	return true;

fail_scene:
	tp_server_finish_native_scene(server);
	return false;
}

const char *tp_server_listen_native(struct tp_server *server) {
	if (!start_native_scene(server))
		return NULL;
	return tp_wire_display_listen(server->native_scene->display, NULL);
}

bool tp_server_adopt_native_peer(struct tp_server *server, int fd, unsigned roles) {
	if (!server->stopping && (server->native_public ||
		(server->socket && server->backends.len == 1 &&
		 server->backends.entries[0].kind == TP_BACKEND_HEADLESS && server->selmon)) &&
		start_native_scene(server))
		return tp_wire_display_adopt(server->native_scene->display, fd, roles);
	close(fd);
	return false;
}

enum tp_wire_ime_insert_result tp_native_ime_insert(struct tp_server *server,
	const struct tp_client *expected_focus, const char *text, size_t len) {
	if (!server)
		return TP_WIRE_IME_NO_FOCUS;
	if (server->locked)
		return TP_WIRE_IME_LOCKED;
	if (!expected_focus)
		return TP_WIRE_IME_NO_FOCUS;
	if (!server->native_scene || !server->native_scene->display)
		return TP_WIRE_IME_NO_EDITOR;
	const char *app_id = tp_client_app_id(expected_focus);
	bool allow_terminal_multiline = app_id && strcmp(app_id, "tam-last") == 0;
	return tp_wire_ime_insert_ex(server->native_scene->display,
		tp_client_wire_surface(expected_focus), text, len,
		allow_terminal_multiline);
}

bool tp_native_set_clipboard_text(struct tp_server *server,
	const char *text, size_t len) {
	if (!server || server->locked || !server->native_scene ||
		!server->native_scene->display)
		return false;
	return tp_wire_data_set_clipboard_text(server->native_scene->display,
		text, len);
}
