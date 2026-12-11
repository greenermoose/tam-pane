/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/surface.h"
#include <limits.h>
#include <stdlib.h>
#include <tam.h>
#include <unistd.h>
#include <wlr/types/wlr_output.h>

struct tp_native_scene {
	struct tp_wire_display *display;
	struct tp_scene_node *parking, *layers[TP_LAYER_COUNT];
	struct tp_wire_shell_box full, usable;
};

struct surface_tree {
	struct tp_scene_node *outer, *content, *buffer;
};

static int coord(int64_t value) {
	if (value < INT_MIN)
		return INT_MIN;
	if (value > INT_MAX)
		return INT_MAX;
	return (int)value;
}

static void surface_destroyed(struct tp_wire_surface *surface, void *data) {
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (!tree)
		return;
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
	update_buffer(tree, surface);
	sync_children(scene, surface, tree);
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
}

static void window_initial(struct tp_wire_window *window, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	if (state->role == TP_WIRE_TOPLEVEL) {
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.bounds_width = scene->usable.width,
			.bounds_height = scene->usable.height,
			.floating = true,
		});
	} else if (state->parent) {
		struct surface_tree *parent =
			tp_wire_surface_data(tp_wire_window_surface(state->parent));
		int x, y;
		if (parent && tp_scene_node_coords(parent->outer, &x, &y)) {
			struct tp_wire_shell_box bounds = scene->full;
			bounds.x = coord((int64_t)bounds.x - x);
			bounds.y = coord((int64_t)bounds.y - y);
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

static void layer_changed(struct tp_wire_layer *layer, void *data) {
	static const enum tp_layer scene_layer[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TOP, TP_LAYER_OVERLAY,
	};
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	place_role(scene, tp_wire_layer_surface(layer), scene->layers[scene_layer[state->layer]],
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
	scene->usable = *box;
	struct tp_scene_node *root = scene->layers[TP_LAYER_TILE];
	tp_scene_node_set_position(root, box->x, box->y, NULL, NULL);
}

void tp_server_finish_native_scene(struct tp_server *server) {
	struct tp_native_scene *scene = server->native_scene;
	if (!scene)
		return;
	server->native_scene = NULL;
	tp_wire_display_destroy(scene->display);
	for (int i = 0; i < TP_LAYER_COUNT; i++)
		tp_scene_node_destroy(scene->layers[i]);
	tp_scene_node_destroy(scene->parking);
	free(scene);
}

bool tp_server_adopt_native_scene(struct tp_server *server, int fd) {
	struct tp_monitor *monitor = server->selmon;
	if (!server->socket || server->stopping || server->native_scene ||
		server->backends.len != 1 || server->backends.entries[0].kind != TP_BACKEND_HEADLESS ||
		wl_list_length(&server->monitors) != 1 || !monitor)
		goto fail_fd;
	struct tp_native_scene *scene = calloc(1, sizeof(*scene));
	if (!scene)
		goto fail_fd;
	server->native_scene = scene;
	const struct tp_rect area = monitor->area;
	const struct wlr_output *output = monitor->output;
	scene->full = scene->usable =
		(struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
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
			.destroyed = window_destroyed, .data = scene,
		}) ||
		!tp_wire_layer_enable(scene->display, &(struct tp_wire_layer_options){
			.changed = layer_changed, .destroyed = layer_destroyed,
			.usable = layer_usable, .data = scene,
		}))
		goto fail_scene;
	struct tp_wire_output *wire_output = tp_wire_output_create(scene->display,
		&(struct tp_wire_output_state){
			.name = output->name, .description = output->description ? output->description : output->name,
			.make = "Tamlinux", .model = "Headless", .width = output->width, .height = output->height,
			.refresh_mhz = output->refresh, .scale = 1, .transform = output->transform,
			.x = area.x, .y = area.y, .logical_width = area.w, .logical_height = area.h,
		});
	if (!wire_output)
		goto fail_scene;
	tp_wire_layer_selected_output(scene->display, wire_output);
	tp_scene_node_set_position(scene->layers[TP_LAYER_TILE], area.x, area.y, NULL, NULL);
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
