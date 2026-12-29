/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "scene_node_private.h"

void tp_scene_node_add_destroy_listener(struct tp_scene_node *node,
	struct tp_scene_listener *listener) {
	if (!node || !listener)
		return;
	tp_list_insert(&node->destroy_listeners, &listener->link);
}

void tp_scene_node_set_data(struct tp_scene_node *node, void *data) {
	if (node)
		node->data = data;
}

enum tp_snode_kind tp_scene_node_kind(const struct tp_scene_node *node) {
	return node ? node->kind : 0;
}

struct tp_scene_node *tp_scene_node_parent(const struct tp_scene_node *node) {
	return node ? node->parent : NULL;
}

void *tp_scene_node_data(const struct tp_scene_node *node) {
	return node ? node->data : NULL;
}

bool tp_scene_node_enabled(const struct tp_scene_node *node) {
	return node && node->enabled;
}

int tp_scene_node_slot_layer(const struct tp_scene_node *node) {
	if (!node || !node->slotted)
		return -1;
	return node->slot_layer;
}

void tp_scene_node_position(const struct tp_scene_node *node, int *x, int *y) {
	if (x)
		*x = node ? node->x : 0;
	if (y)
		*y = node ? node->y : 0;
}

bool tp_scene_node_coords(const struct tp_scene_node *node, int *lx, int *ly) {
	if (!node)
		return false;
	int x = 0, y = 0;
	bool enabled = true;
	for (const struct tp_scene_node *n = node; n; n = n->parent) {
		x += n->x;
		y += n->y;
		enabled = enabled && n->enabled;
	}
	if (lx)
		*lx = x;
	if (ly)
		*ly = y;
	return enabled;
}

struct tp_scene_node *tp_scene_next_child(struct tp_scene_node *parent,
	struct tp_scene_node *previous) {
	if (!parent)
		return NULL;
	struct tp_list *head = parent->kind == TP_SNODE_SURFACE
		? &parent->interior : &parent->children;
	struct tp_list *link = previous ? previous->link.next : head->next;
	return link == head ? NULL : tp_container_of(link, previous, link);
}

size_t tp_scene_node_child_count(const struct tp_scene_node *node) {
	size_t count = 0;
	if (!node)
		return 0;
	const struct tp_scene_node *child;
	tp_list_for_each(child, &node->children, link)
		count++;
	return count;
}

struct tp_scene_node *tp_scene_node_child_at(const struct tp_scene_node *node,
	size_t index) {
	if (!node)
		return NULL;
	size_t i = 0;
	struct tp_scene_node *child;
	tp_list_for_each(child, &node->children, link) {
		if (i == index)
			return child;
		i++;
	}
	return NULL;
}

size_t tp_scene_surface_interior_count(const struct tp_scene_node *node) {
	size_t count = 0;
	if (!node || node->kind != TP_SNODE_SURFACE)
		return 0;
	const struct tp_scene_node *child;
	tp_list_for_each(child, &node->interior, link)
		count++;
	return count;
}

struct tp_scene_node *tp_scene_surface_interior_at(
	const struct tp_scene_node *node, size_t index) {
	if (!node || node->kind != TP_SNODE_SURFACE)
		return NULL;
	size_t i = 0;
	struct tp_scene_node *child;
	tp_list_for_each(child, &node->interior, link) {
		if (i == index)
			return child;
		i++;
	}
	return NULL;
}

void tp_scene_rect_color(const struct tp_scene_node *node, float out[4]) {
	if (!out)
		return;
	if (!node || node->kind != TP_SNODE_RECT) {
		memset(out, 0, sizeof(float) * 4);
		return;
	}
	memcpy(out, node->color, sizeof(node->color));
}

void tp_scene_node_wh(const struct tp_scene_node *node, int *width, int *height) {
	int w = 0, h = 0;
	if (node) {
		w = node->w;
		h = node->h;
		if (node->kind == TP_SNODE_BUFFER && node->dst_w > 0 &&
			node->dst_h > 0) {
			w = node->dst_w;
			h = node->dst_h;
		}
	}
	if (width)
		*width = w;
	if (height)
		*height = h;
}

struct tp_hw_buffer *tp_scene_node_buffer(const struct tp_scene_node *node) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return NULL;
	return node->buffer;
}

struct tp_hw_surface *tp_scene_node_surface(const struct tp_scene_node *node) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return NULL;
	return node->surface;
}

struct tp_wire_surface *tp_scene_node_wire_surface(const struct tp_scene_node *node) {
	return node && node->kind == TP_SNODE_BUFFER ? node->wire_surface : NULL;
}

float tp_scene_node_opacity(const struct tp_scene_node *node) {
	return node ? node->opacity : 1.0f;
}

enum tp_hw_output_transform tp_scene_node_transform(const struct tp_scene_node *node) {
	return node ? node->transform : WL_OUTPUT_TRANSFORM_NORMAL;
}


void tp_scene_node_set_input_enabled(struct tp_scene_node *node, bool enabled) {
	if (node)
		node->ignore_input = !enabled;
}

static bool at_node(struct tp_scene_node *node, double x, double y, int lx,
	int ly, struct tp_scene_hit *hit) {
	if (!node || !node->enabled || node->ignore_input)
		return false;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		struct tp_scene_node *child;
		tp_list_for_each_reverse(child, &node->children, link) {
			if (at_node(child, x, y, lx, ly, hit))
				return true;
		}
		return false;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		tp_list_for_each_reverse(child, &node->interior, link) {
			if (at_node(child, x, y, lx, ly, hit))
				return true;
		}
		return false;
	}
	int w = 0, h = 0;
	tp_scene_node_wh(node, &w, &h);
	if (w <= 0 || h <= 0)
		return false;
	if (x < lx || y < ly || x >= lx + w || y >= ly + h)
		return false;
	double sx = x - lx;
	double sy = y - ly;
	if (node->kind == TP_SNODE_BUFFER) {
		if (node->point_accepts) {
			if (!node->point_accepts(node, &sx, &sy))
				return false;
		} else if (node->wire_surface) {
			const struct tp_region *input =
				tp_wire_surface_current(node->wire_surface)->input;
			if (input && !tp_region_contains_point(input, (int32_t)sx, (int32_t)sy))
				return false;
		}
	}
	if (hit) {
		hit->node = node;
		hit->surface = node->kind == TP_SNODE_BUFFER ? node->surface : NULL;
		hit->wire_surface = tp_scene_node_wire_surface(node);
		hit->sx = sx;
		hit->sy = sy;
	}
	return true;
}

bool tp_scene_node_at(struct tp_scene_node *node, double x, double y,
	struct tp_scene_hit *hit) {
	return at_node(node, x, y, 0, 0, hit);
}


static void visit_node(struct tp_scene_node *node, int lx, int ly,
	tp_scene_leaf_fn fn, void *user) {
	if (!node || !node->enabled || !fn)
		return;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		struct tp_scene_node *child;
		tp_list_for_each(child, &node->children, link)
			visit_node(child, lx, ly, fn, user);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		tp_list_for_each(child, &node->interior, link)
			visit_node(child, lx, ly, fn, user);
		return;
	}
	fn(node, lx, ly, user);
}

void tp_scene_visit_node(struct tp_scene_node *node, int parent_x, int parent_y,
	tp_scene_leaf_fn fn, void *user) {
	visit_node(node, parent_x, parent_y, fn, user);
}

void tp_scene_visit_anchored(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_leaf_fn fn, void *user) {
	if (!server || !fn || layer < 0 || layer >= TP_LAYER_COUNT)
		return;
	struct tp_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	tp_list_for_each(root, list, slot_link)
		visit_node(root, 0, 0, fn, user);
}

void tp_scene_visit_anchored_roots(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_root_fn fn, void *user) {
	if (!server || !fn || layer < 0 || layer >= TP_LAYER_COUNT)
		return;
	struct tp_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	tp_list_for_each(root, list, slot_link) {
		if (!root->enabled)
			continue;
		fn(root, root->x, root->y, user);
	}
}

bool tp_scene_anchored_at(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, double x, double y, struct tp_scene_hit *hit) {
	if (!server || layer < 0 || layer >= TP_LAYER_COUNT)
		return false;
	struct tp_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	tp_list_for_each_reverse(root, list, slot_link) {
		if (tp_scene_node_at(root, x, y, hit))
			return true;
	}
	return false;
}
