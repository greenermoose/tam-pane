/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.30 scene nodes. List order matches wlroots: append is top. */
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

struct tp_scene_node {
	enum tp_snode_kind kind;
	struct tp_scene_node *parent;
	struct tp_server *server;
	struct wl_list link;
	struct wl_list slot_link;
	struct wl_list children;
	struct wl_list interior;
	struct wl_list destroy_listeners;
	struct tp_scene_node *main;
	bool enabled;
	bool slotted;
	bool above_part;
	int slot_layer;
	enum tp_scene_anchor anchor;
	int x, y;
	int w, h;
	int dst_w, dst_h;
	float color[4];
	float opacity;
	enum wl_output_transform transform;
	struct wlr_buffer *buffer;
	bool buffer_locked;
	struct wlr_scene_node *wlr;
	void *data;
};

static tp_scene_damage_fn damager;

void tp_scene_node_set_damager(tp_scene_damage_fn fn) {
	damager = fn;
}

bool tp_scene_nodes_env_valid(bool *out_use_tam) {
	const char *choice = getenv("TAM_PANE_NODES");
	bool tam = choice && strcmp(choice, "tam") == 0;
	if (out_use_tam)
		*out_use_tam = tam;
	if (!choice || !*choice || strcmp(choice, "wlr") == 0 || tam)
		return true;
	tam_log_error("unknown TAM_PANE_NODES='%s' (expected 'wlr' or 'tam')",
		choice);
	return false;
}

bool tp_scene_nodes_use_tam(void) {
	bool tam = false;
	if (!tp_scene_nodes_env_valid(&tam))
		return false;
	return tam;
}

void tp_scene_slots_init(struct tp_server *server) {
	if (!server)
		return;
	for (int i = 0; i < TP_LAYER_COUNT; i++) {
		wl_list_init(&server->scene_before[i]);
		wl_list_init(&server->scene_after[i]);
	}
}

static struct tp_scene_node *node_new(enum tp_snode_kind kind) {
	struct tp_scene_node *n = calloc(1, sizeof(*n));
	if (!n)
		return NULL;
	n->kind = kind;
	n->enabled = true;
	n->opacity = 1.0f;
	n->transform = WL_OUTPUT_TRANSFORM_NORMAL;
	n->slot_layer = -1;
	wl_list_init(&n->link);
	wl_list_init(&n->slot_link);
	wl_list_init(&n->children);
	wl_list_init(&n->interior);
	wl_list_init(&n->destroy_listeners);
	return n;
}

static int layer_index(struct tp_server *server, struct wlr_scene_tree *layer) {
	if (!server || !layer)
		return -1;
	for (int i = 0; i < TP_LAYER_COUNT; i++) {
		if (server->layer[i] == layer)
			return i;
	}
	return -1;
}

static struct wl_list *slot_list(struct tp_scene_node *node) {
	if (!node->slotted || !node->server || node->slot_layer < 0)
		return NULL;
	if (node->anchor == TP_SCENE_ANCHOR_BEFORE)
		return &node->server->scene_before[node->slot_layer];
	if (node->anchor == TP_SCENE_ANCHOR_AFTER)
		return &node->server->scene_after[node->slot_layer];
	return NULL;
}

static bool chain_enabled(const struct tp_scene_node *node) {
	for (const struct tp_scene_node *n = node; n; n = n->parent) {
		if (!n->enabled)
			return false;
	}
	return node != NULL;
}

static void layout_origin(const struct tp_scene_node *node, int *x, int *y) {
	int ox = 0, oy = 0;
	for (const struct tp_scene_node *n = node ? node->parent : NULL; n;
		n = n->parent) {
		ox += n->x;
		oy += n->y;
	}
	if (x)
		*x = ox;
	if (y)
		*y = oy;
}

static void damage_box(struct tp_scene_node *node, const struct tp_scene_box *box) {
	if (!damager || !node || node->wlr || !node->server || !box || !box->valid)
		return;
	if (!chain_enabled(node))
		return;
	int ox = 0, oy = 0;
	layout_origin(node, &ox, &oy);
	damager(node->server, box->x + ox, box->y + oy, box->w, box->h);
}

static void union_box(struct tp_scene_box *acc, bool *any, int x, int y, int w,
	int h) {
	if (w <= 0 || h <= 0)
		return;
	if (!*any) {
		acc->x = x;
		acc->y = y;
		acc->w = w;
		acc->h = h;
		acc->valid = true;
		*any = true;
		return;
	}
	int x2 = acc->x + acc->w;
	int y2 = acc->y + acc->h;
	int nx2 = x + w;
	int ny2 = y + h;
	int nx = acc->x < x ? acc->x : x;
	int ny = acc->y < y ? acc->y : y;
	acc->x = nx;
	acc->y = ny;
	acc->w = (x2 > nx2 ? x2 : nx2) - nx;
	acc->h = (y2 > ny2 ? y2 : ny2) - ny;
}

static void bounds_at(const struct tp_scene_node *node, int lx, int ly,
	struct tp_scene_box *acc, bool *any) {
	if (!node || !node->enabled)
		return;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		const struct tp_scene_node *child;
		wl_list_for_each(child, &node->children, link)
			bounds_at(child, lx, ly, acc, any);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		const struct tp_scene_node *child;
		wl_list_for_each(child, &node->interior, link)
			bounds_at(child, lx, ly, acc, any);
		return;
	}
	int w = node->w;
	int h = node->h;
	if (node->kind == TP_SNODE_BUFFER && node->dst_w > 0 &&
		node->dst_h > 0) {
		w = node->dst_w;
		h = node->dst_h;
	}
	union_box(acc, any, lx, ly, w, h);
}

bool tp_scene_node_bounds(const struct tp_scene_node *node,
	struct tp_scene_box *box) {
	if (!box)
		return false;
	*box = (struct tp_scene_box){0};
	bool any = false;
	bounds_at(node, 0, 0, box, &any);
	return box->valid;
}

static void own_buffer(struct tp_scene_node *node, struct wlr_buffer *buffer) {
	if (node->buffer_locked && node->buffer)
		wlr_buffer_unlock(node->buffer);
	node->buffer = buffer;
	node->buffer_locked = false;
	if (!node->wlr && buffer) {
		wlr_buffer_lock(buffer);
		node->buffer_locked = true;
	}
	if (buffer) {
		node->w = buffer->width;
		node->h = buffer->height;
	}
}

static void forget_wlr(struct tp_scene_node *node) {
	if (!node)
		return;
	node->wlr = NULL;
	struct tp_scene_node *child;
	wl_list_for_each(child, &node->children, link)
		forget_wlr(child);
	wl_list_for_each(child, &node->interior, link)
		forget_wlr(child);
}

void tp_scene_node_destroy(struct tp_scene_node *node) {
	if (!node)
		return;

	struct tp_scene_listener *listener, *ltmp;
	wl_list_for_each_safe(listener, ltmp, &node->destroy_listeners, link)
		listener->notify(listener, node);

	if (node->enabled && !node->wlr) {
		struct tp_scene_box old;
		if (tp_scene_node_bounds(node, &old))
			damage_box(node, &old);
	}
	node->enabled = false;
	if (node->wlr)
		wlr_scene_node_set_enabled(node->wlr, false);

	struct wlr_scene_node *wlr = node->wlr;
	if (wlr)
		forget_wlr(node);

	struct tp_scene_node *child, *tmp;
	wl_list_for_each_safe(child, tmp, &node->children, link)
		tp_scene_node_destroy(child);
	wl_list_for_each_safe(child, tmp, &node->interior, link)
		tp_scene_node_destroy(child);

	if (wlr)
		wlr_scene_node_destroy(wlr);
	if (node->parent)
		wl_list_remove(&node->link);
	if (node->slotted)
		wl_list_remove(&node->slot_link);
	if (node->buffer_locked && node->buffer)
		wlr_buffer_unlock(node->buffer);
	free(node);
}

static bool anchor_node(struct tp_scene_node *node, struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor) {
	node->server = server;
	node->anchor = anchor;
	if (!tp_scene_nodes_use_tam()) {
		return true;
	}
	int idx = layer_index(server, layer);
	if (idx < 0)
		return false;
	node->slotted = true;
	node->slot_layer = idx;
	struct wl_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[idx]
		: &server->scene_after[idx];
	wl_list_remove(&node->slot_link);
	wl_list_insert(list->prev, &node->slot_link);
	return true;
}

struct tp_scene_node *tp_scene_tree_create(struct tp_scene_node *parent) {
	struct tp_scene_node *n = node_new(TP_SNODE_TREE);
	if (!n)
		return NULL;
	if (!parent)
		return n;
	if (parent->kind != TP_SNODE_TREE) {
		free(n);
		return NULL;
	}
	n->parent = parent;
	n->server = parent->server;
	wl_list_remove(&n->link);
	wl_list_insert(parent->children.prev, &n->link);
	if (parent->wlr) {
		struct wlr_scene_tree *tree = wlr_scene_tree_create(
			wlr_scene_tree_from_node(parent->wlr));
		if (!tree) {
			wl_list_remove(&n->link);
			free(n);
			return NULL;
		}
		n->wlr = &tree->node;
	}
	return n;
}

struct tp_scene_node *tp_scene_tree_anchor(struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor) {
	struct tp_scene_node *n = node_new(TP_SNODE_TREE);
	if (!n)
		return NULL;
	if (!tp_scene_nodes_use_tam()) {
		if (!layer) {
			free(n);
			return NULL;
		}
		struct wlr_scene_tree *tree = wlr_scene_tree_create(layer);
		if (!tree) {
			free(n);
			return NULL;
		}
		n->wlr = &tree->node;
		n->server = server;
		if (anchor == TP_SCENE_ANCHOR_BEFORE)
			wlr_scene_node_lower_to_bottom(n->wlr);
		return n;
	}
	if (!anchor_node(n, server, layer, anchor)) {
		free(n);
		return NULL;
	}
	return n;
}

struct tp_scene_node *tp_scene_rect_create(struct tp_scene_node *parent,
	int width, int height, const float color[4]) {
	if (!parent || parent->kind != TP_SNODE_TREE || width < 0 || height < 0)
		return NULL;
	struct tp_scene_node *n = node_new(TP_SNODE_RECT);
	if (!n)
		return NULL;
	n->parent = parent;
	n->server = parent->server;
	n->w = width;
	n->h = height;
	if (color)
		memcpy(n->color, color, sizeof(n->color));
	wl_list_remove(&n->link);
	wl_list_insert(parent->children.prev, &n->link);
	if (parent->wlr) {
		struct wlr_scene_rect *rect = wlr_scene_rect_create(
			wlr_scene_tree_from_node(parent->wlr), width, height,
			n->color);
		if (!rect) {
			wl_list_remove(&n->link);
			free(n);
			return NULL;
		}
		n->wlr = &rect->node;
	} else {
		struct tp_scene_box box;
		if (tp_scene_node_bounds(n, &box))
			damage_box(n, &box);
	}
	return n;
}

static struct tp_scene_node *buffer_new(struct wlr_buffer *buffer) {
	struct tp_scene_node *n = node_new(TP_SNODE_BUFFER);
	if (!n)
		return NULL;
	own_buffer(n, buffer);
	return n;
}

struct tp_scene_node *tp_scene_buffer_create(struct tp_scene_node *parent,
	struct wlr_buffer *buffer) {
	if (!parent || parent->kind != TP_SNODE_TREE)
		return NULL;
	struct tp_scene_node *n = buffer_new(buffer);
	if (!n)
		return NULL;
	n->parent = parent;
	n->server = parent->server;
	wl_list_remove(&n->link);
	wl_list_insert(parent->children.prev, &n->link);
	if (parent->wlr) {
		struct wlr_scene_buffer *sb = wlr_scene_buffer_create(
			wlr_scene_tree_from_node(parent->wlr), buffer);
		if (!sb) {
			if (n->buffer_locked && n->buffer)
				wlr_buffer_unlock(n->buffer);
			wl_list_remove(&n->link);
			free(n);
			return NULL;
		}
		/* The wlroots buffer holds the reference. */
		if (n->buffer_locked && n->buffer) {
			wlr_buffer_unlock(n->buffer);
			n->buffer_locked = false;
		}
		n->wlr = &sb->node;
	} else {
		struct tp_scene_box box;
		if (tp_scene_node_bounds(n, &box))
			damage_box(n, &box);
	}
	return n;
}

struct tp_scene_node *tp_scene_buffer_anchor(struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor,
	struct wlr_buffer *buffer) {
	struct tp_scene_node *n = buffer_new(buffer);
	if (!n)
		return NULL;
	if (!tp_scene_nodes_use_tam()) {
		if (!layer) {
			tp_scene_node_destroy(n);
			return NULL;
		}
		struct wlr_scene_buffer *sb = wlr_scene_buffer_create(layer, buffer);
		if (!sb) {
			tp_scene_node_destroy(n);
			return NULL;
		}
		if (n->buffer_locked && n->buffer) {
			wlr_buffer_unlock(n->buffer);
			n->buffer_locked = false;
		}
		n->wlr = &sb->node;
		n->server = server;
		return n;
	}
	if (!anchor_node(n, server, layer, anchor)) {
		tp_scene_node_destroy(n);
		return NULL;
	}
	return n;
}

struct tp_scene_node *tp_scene_surface_create(struct tp_scene_node *parent) {
	if (!parent || parent->kind != TP_SNODE_TREE)
		return NULL;
	struct tp_scene_node *n = node_new(TP_SNODE_SURFACE);
	if (!n)
		return NULL;
	n->parent = parent;
	n->server = parent->server;
	wl_list_remove(&n->link);
	wl_list_insert(parent->children.prev, &n->link);
	return n;
}

static void detach_link(struct tp_scene_node *node) {
	wl_list_remove(&node->link);
	wl_list_init(&node->link);
}

struct tp_scene_node *tp_scene_surface_add_below(struct tp_scene_node *surface,
	struct tp_scene_node *node) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !node)
		return NULL;
	detach_link(node);
	node->parent = surface;
	node->server = surface->server;
	node->above_part = false;
	if (surface->main)
		wl_list_insert(surface->main->link.prev, &node->link);
	else {
		struct tp_scene_node *child;
		wl_list_for_each(child, &surface->interior, link) {
			if (child->above_part) {
				wl_list_insert(child->link.prev, &node->link);
				return node;
			}
		}
		wl_list_insert(surface->interior.prev, &node->link);
	}
	return node;
}

struct tp_scene_node *tp_scene_surface_set_main(struct tp_scene_node *surface,
	struct tp_scene_node *node, int geom_x, int geom_y) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !node)
		return NULL;
	detach_link(node);
	node->parent = surface;
	node->server = surface->server;
	node->above_part = false;
	node->x = geom_x;
	node->y = geom_y;
	surface->main = node;
	struct tp_scene_node *child;
	wl_list_for_each(child, &surface->interior, link) {
		if (child->above_part) {
			wl_list_insert(child->link.prev, &node->link);
			return node;
		}
	}
	wl_list_insert(surface->interior.prev, &node->link);
	return node;
}

struct tp_scene_node *tp_scene_surface_add_above(struct tp_scene_node *surface,
	struct tp_scene_node *node) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !node)
		return NULL;
	detach_link(node);
	node->parent = surface;
	node->server = surface->server;
	node->above_part = true;
	wl_list_insert(surface->interior.prev, &node->link);
	return node;
}

void tp_scene_node_set_enabled(struct tp_scene_node *node, bool enabled) {
	if (!node || node->enabled == enabled)
		return;
	if (enabled) {
		node->enabled = true;
		if (node->wlr)
			wlr_scene_node_set_enabled(node->wlr, true);
		else {
			struct tp_scene_box box;
			if (tp_scene_node_bounds(node, &box))
				damage_box(node, &box);
		}
		return;
	}
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	node->enabled = false;
	if (node->wlr)
		wlr_scene_node_set_enabled(node->wlr, false);
	else if (had)
		damage_box(node, &old);
}

void tp_scene_node_set_position(struct tp_scene_node *node, int x, int y,
	struct tp_scene_box *old_box, struct tp_scene_box *new_box) {
	if (old_box)
		*old_box = (struct tp_scene_box){0};
	if (new_box)
		*new_box = (struct tp_scene_box){0};
	if (!node)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	if (old_box)
		*old_box = old;
	if (node->x == x && node->y == y) {
		if (new_box)
			*new_box = old;
		return;
	}
	node->x = x;
	node->y = y;
	if (node->wlr)
		wlr_scene_node_set_position(node->wlr, x, y);
	struct tp_scene_box now;
	bool has = tp_scene_node_bounds(node, &now);
	if (new_box)
		*new_box = now;
	if (!node->wlr) {
		if (had)
			damage_box(node, &old);
		if (has)
			damage_box(node, &now);
	}
}

static struct wl_list *sibling_link(struct tp_scene_node *node) {
	if (node->slotted)
		return &node->slot_link;
	return &node->link;
}

static bool siblings(struct tp_scene_node *a, struct tp_scene_node *b) {
	if (!a || !b || a == b)
		return false;
	if (a->slotted || b->slotted)
		return a->slotted && b->slotted && a->server == b->server &&
			a->slot_layer == b->slot_layer && a->anchor == b->anchor;
	return a->parent && a->parent == b->parent;
}

void tp_scene_node_place_above(struct tp_scene_node *node,
	struct tp_scene_node *sibling) {
	if (!node || !sibling || node == sibling)
		return;
	if (node->wlr && sibling->wlr)
		wlr_scene_node_place_above(node->wlr, sibling->wlr);
	if (!siblings(node, sibling))
		return;
	struct wl_list *link = sibling_link(node);
	if (link->prev == sibling_link(sibling))
		return;
	wl_list_remove(link);
	wl_list_insert(sibling_link(sibling), link);
}

void tp_scene_node_place_below(struct tp_scene_node *node,
	struct tp_scene_node *sibling) {
	if (!node || !sibling || node == sibling)
		return;
	if (node->wlr && sibling->wlr)
		wlr_scene_node_place_below(node->wlr, sibling->wlr);
	if (!siblings(node, sibling))
		return;
	struct wl_list *link = sibling_link(node);
	if (link->next == sibling_link(sibling))
		return;
	wl_list_remove(link);
	wl_list_insert(sibling_link(sibling)->prev, link);
}

static struct wl_list *order_list(struct tp_scene_node *node) {
	if (!node)
		return NULL;
	if (node->slotted)
		return slot_list(node);
	if (!node->parent)
		return NULL;
	if (node->parent->kind == TP_SNODE_SURFACE)
		return &node->parent->interior;
	return &node->parent->children;
}

void tp_scene_node_raise_to_top(struct tp_scene_node *node) {
	if (!node)
		return;
	if (node->wlr)
		wlr_scene_node_raise_to_top(node->wlr);
	struct wl_list *list = order_list(node);
	if (!list || wl_list_empty(list))
		return;
	struct tp_scene_node *top;
	if (node->slotted)
		top = wl_container_of(list->prev, top, slot_link);
	else
		top = wl_container_of(list->prev, top, link);
	if (node == top)
		return;
	tp_scene_node_place_above(node, top);
}

void tp_scene_node_lower_to_bottom(struct tp_scene_node *node) {
	if (!node)
		return;
	if (node->wlr)
		wlr_scene_node_lower_to_bottom(node->wlr);
	struct wl_list *list = order_list(node);
	if (!list || wl_list_empty(list))
		return;
	struct tp_scene_node *bottom;
	if (node->slotted)
		bottom = wl_container_of(list->next, bottom, slot_link);
	else
		bottom = wl_container_of(list->next, bottom, link);
	if (node == bottom)
		return;
	tp_scene_node_place_below(node, bottom);
}

bool tp_scene_node_reparent(struct tp_scene_node *node,
	struct tp_scene_node *new_parent) {
	if (!node || !new_parent || new_parent->kind != TP_SNODE_TREE)
		return false;
	for (struct tp_scene_node *anc = new_parent; anc; anc = anc->parent) {
		if (anc == node)
			return false;
	}
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	if (node->parent)
		wl_list_remove(&node->link);
	if (node->slotted) {
		wl_list_remove(&node->slot_link);
		wl_list_init(&node->slot_link);
		node->slotted = false;
	}
	node->parent = new_parent;
	node->server = new_parent->server;
	wl_list_insert(new_parent->children.prev, &node->link);
	if (node->wlr && new_parent->wlr)
		wlr_scene_node_reparent(node->wlr,
			wlr_scene_tree_from_node(new_parent->wlr));
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (!node->wlr && tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
	return true;
}

void tp_scene_buffer_set_buffer(struct tp_scene_node *node,
	struct wlr_buffer *buffer) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	if (node->wlr)
		wlr_scene_buffer_set_buffer(wlr_scene_buffer_from_node(node->wlr),
			buffer);
	own_buffer(node, buffer);
	if (node->wlr && node->buffer_locked && node->buffer) {
		wlr_buffer_unlock(node->buffer);
		node->buffer_locked = false;
	}
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (!node->wlr && tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_buffer_set_dest_size(struct tp_scene_node *node, int width,
	int height) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (node->dst_w == width && node->dst_h == height)
		return;
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	node->dst_w = width;
	node->dst_h = height;
	if (node->wlr)
		wlr_scene_buffer_set_dest_size(
			wlr_scene_buffer_from_node(node->wlr), width, height);
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (!node->wlr && tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_buffer_set_transform(struct tp_scene_node *node,
	enum wl_output_transform transform) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->transform = transform;
	if (node->wlr)
		wlr_scene_buffer_set_transform(
			wlr_scene_buffer_from_node(node->wlr), transform);
}

void tp_scene_node_add_destroy_listener(struct tp_scene_node *node,
	struct tp_scene_listener *listener) {
	if (!node || !listener)
		return;
	wl_list_insert(&node->destroy_listeners, &listener->link);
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

size_t tp_scene_node_child_count(const struct tp_scene_node *node) {
	size_t count = 0;
	if (!node)
		return 0;
	const struct tp_scene_node *child;
	wl_list_for_each(child, &node->children, link)
		count++;
	return count;
}

struct tp_scene_node *tp_scene_node_child_at(const struct tp_scene_node *node,
	size_t index) {
	if (!node)
		return NULL;
	size_t i = 0;
	struct tp_scene_node *child;
	wl_list_for_each(child, &node->children, link) {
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
	wl_list_for_each(child, &node->interior, link)
		count++;
	return count;
}

struct tp_scene_node *tp_scene_surface_interior_at(
	const struct tp_scene_node *node, size_t index) {
	if (!node || node->kind != TP_SNODE_SURFACE)
		return NULL;
	size_t i = 0;
	struct tp_scene_node *child;
	wl_list_for_each(child, &node->interior, link) {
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

struct wlr_buffer *tp_scene_node_buffer(const struct tp_scene_node *node) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return NULL;
	return node->buffer;
}

float tp_scene_node_opacity(const struct tp_scene_node *node) {
	return node ? node->opacity : 1.0f;
}

enum wl_output_transform tp_scene_node_transform(const struct tp_scene_node *node) {
	return node ? node->transform : WL_OUTPUT_TRANSFORM_NORMAL;
}

static bool at_node(struct tp_scene_node *node, double x, double y, int lx,
	int ly, struct tp_scene_hit *hit) {
	if (!node || !node->enabled)
		return false;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		struct tp_scene_node *child;
		wl_list_for_each_reverse(child, &node->children, link) {
			if (at_node(child, x, y, lx, ly, hit))
				return true;
		}
		return false;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		wl_list_for_each_reverse(child, &node->interior, link) {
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
	if (hit) {
		hit->node = node;
		hit->sx = x - lx;
		hit->sy = y - ly;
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
		wl_list_for_each(child, &node->children, link)
			visit_node(child, lx, ly, fn, user);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		wl_list_for_each(child, &node->interior, link)
			visit_node(child, lx, ly, fn, user);
		return;
	}
	fn(node, lx, ly, user);
}

void tp_scene_visit_anchored(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_leaf_fn fn, void *user) {
	if (!server || !fn || layer < 0 || layer >= TP_LAYER_COUNT)
		return;
	if (!tp_scene_nodes_use_tam())
		return;
	struct wl_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	wl_list_for_each(root, list, slot_link)
		visit_node(root, 0, 0, fn, user);
}

bool tp_scene_anchored_at(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, double x, double y, struct tp_scene_hit *hit) {
	if (!server || layer < 0 || layer >= TP_LAYER_COUNT)
		return false;
	if (!tp_scene_nodes_use_tam())
		return false;
	struct wl_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	wl_list_for_each_reverse(root, list, slot_link) {
		if (tp_scene_node_at(root, x, y, hit))
			return true;
	}
	return false;
}
