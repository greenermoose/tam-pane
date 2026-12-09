/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.41 scene nodes. List order matches wlroots: append is top. */
#include "tam-pane/scene_node.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include <math.h>
#include <pixman.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_shell.h>

struct tp_surface_bind;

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
	struct wlr_fbox src_box;
	tp_scene_point_accepts_fn point_accepts;
	struct wlr_buffer *buffer;
	bool buffer_locked;
	struct wlr_surface *surface;
	struct tp_surface_bind *bind;
	struct wlr_scene_node *wlr;
	void *data;
};

struct tp_surface_watch {
	struct tp_surface_bind *bind;
	struct wlr_surface *surface;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_subsurface;
	struct wl_list link;
};

struct tp_surface_bind {
	struct tp_scene_node *leaf;
	struct wlr_surface *surface;
	struct wlr_xdg_surface *xdg;
	int geom_x, geom_y;
	struct wl_list watches;
	struct wl_listener destroy;
	struct wl_listener map;
	struct wl_listener unmap;
};

static tp_scene_damage_fn damager;

/* Send enter/leave and preferred scale as soon as a node is shown or moved,
 * matching wlroots scene_node_update — not only during the first present. */
static void node_sync_outputs(struct tp_scene_node *node);

void tp_scene_node_set_damager(tp_scene_damage_fn fn) {
	damager = fn;
}

bool tp_scene_nodes_env_valid(bool *out_use_tam) {
	const char *choice = getenv("TAM_PANE_NODES");
	bool tam = !choice || !*choice || strcmp(choice, "tam") == 0;
	if (out_use_tam)
		*out_use_tam = tam;
	if (tam || strcmp(choice, "wlr") == 0)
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
	if (!damager || !node || node->wlr || !box || !box->valid)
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

static void surface_bind_detach(struct tp_surface_bind *bind);

void tp_scene_node_destroy(struct tp_scene_node *node) {
	if (!node)
		return;

	struct tp_scene_listener *listener, *ltmp;
	wl_list_for_each_safe(listener, ltmp, &node->destroy_listeners, link)
		listener->notify(listener, node);

	if (node->bind)
		surface_bind_detach(node->bind);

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
			node_sync_outputs(node);
		}
		return;
	}
	/* Damage while still enabled: damage_box refuses a disabled chain. */
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	if (had)
		damage_box(node, &old);
	node->enabled = false;
	if (node->wlr)
		wlr_scene_node_set_enabled(node->wlr, false);
	else
		node_sync_outputs(node);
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
		node_sync_outputs(node);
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
	struct tp_scene_box box;
	bool had = !node->wlr && tp_scene_node_bounds(node, &box);
	wl_list_remove(link);
	wl_list_insert(sibling_link(sibling), link);
	if (had)
		damage_box(node, &box);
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
	struct tp_scene_box box;
	bool had = !node->wlr && tp_scene_node_bounds(node, &box);
	wl_list_remove(link);
	wl_list_insert(sibling_link(sibling)->prev, link);
	if (had)
		damage_box(node, &box);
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
	if (!node->wlr)
		node_sync_outputs(node);
	return true;
}

bool tp_scene_node_reanchor(struct tp_scene_node *node, struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor) {
	if (!node || !server || node->parent)
		return false;
	if (node->wlr) {
		if (!layer)
			return false;
		wlr_scene_node_reparent(node->wlr, layer);
		return true;
	}
	if (node->slotted) {
		wl_list_remove(&node->slot_link);
		wl_list_init(&node->slot_link);
		node->slotted = false;
	}
	return anchor_node(node, server, layer, anchor);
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

void tp_scene_buffer_set_opacity(struct tp_scene_node *node, float opacity) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (opacity < 0.0f)
		opacity = 0.0f;
	if (opacity > 1.0f)
		opacity = 1.0f;
	if (node->opacity == opacity)
		return;
	node->opacity = opacity;
	if (node->wlr)
		wlr_scene_buffer_set_opacity(
			wlr_scene_buffer_from_node(node->wlr), opacity);
	else {
		struct tp_scene_box box;
		if (tp_scene_node_bounds(node, &box))
			damage_box(node, &box);
	}
}

void tp_scene_buffer_set_surface(struct tp_scene_node *node,
	struct wlr_surface *surface) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->surface = surface;
}

void tp_scene_buffer_set_source_box(struct tp_scene_node *node,
	const struct wlr_fbox *box) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (!box || box->width <= 0 || box->height <= 0) {
		node->src_box = (struct wlr_fbox){0};
		return;
	}
	node->src_box = *box;
	if (node->wlr)
		wlr_scene_buffer_set_source_box(
			wlr_scene_buffer_from_node(node->wlr), &node->src_box);
	else {
		struct tp_scene_box bounds;
		if (tp_scene_node_bounds(node, &bounds))
			damage_box(node, &bounds);
	}
}

void tp_scene_buffer_source_box(const struct tp_scene_node *node,
	struct wlr_fbox *out) {
	if (!out)
		return;
	if (!node || node->kind != TP_SNODE_BUFFER)
		*out = (struct wlr_fbox){0};
	else
		*out = node->src_box;
}

void tp_scene_buffer_set_point_accepts(struct tp_scene_node *node,
	tp_scene_point_accepts_fn fn) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->point_accepts = fn;
}

void tp_scene_rect_set_size(struct tp_scene_node *node, int width, int height) {
	if (!node || node->kind != TP_SNODE_RECT || width < 0 || height < 0)
		return;
	if (node->w == width && node->h == height)
		return;
	struct tp_scene_box old;
	bool had = !node->wlr && tp_scene_node_bounds(node, &old);
	node->w = width;
	node->h = height;
	if (node->wlr)
		wlr_scene_rect_set_size(wlr_scene_rect_from_node(node->wlr), width,
			height);
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (!node->wlr && tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_rect_set_color(struct tp_scene_node *node, const float color[4]) {
	if (!node || node->kind != TP_SNODE_RECT || !color)
		return;
	memcpy(node->color, color, sizeof(node->color));
	if (node->wlr)
		wlr_scene_rect_set_color(wlr_scene_rect_from_node(node->wlr), color);
	else {
		struct tp_scene_box box;
		if (tp_scene_node_bounds(node, &box))
			damage_box(node, &box);
	}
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

struct wlr_surface *tp_scene_node_surface(const struct tp_scene_node *node) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return NULL;
	return node->surface;
}

float tp_scene_node_opacity(const struct tp_scene_node *node) {
	return node ? node->opacity : 1.0f;
}

enum wl_output_transform tp_scene_node_transform(const struct tp_scene_node *node) {
	return node ? node->transform : WL_OUTPUT_TRANSFORM_NORMAL;
}

static bool point_accepts_surface(struct wlr_surface *surface, double sx,
	double sy) {
	if (!surface)
		return true;
	return pixman_region32_contains_point(&surface->input_region, (int)sx,
		(int)sy, NULL);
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
	double sx = x - lx;
	double sy = y - ly;
	if (node->kind == TP_SNODE_BUFFER) {
		if (node->point_accepts) {
			if (!node->point_accepts(node, &sx, &sy))
				return false;
		} else if (node->surface &&
			!point_accepts_surface(node->surface, sx, sy)) {
			return false;
		}
	}
	if (hit) {
		hit->node = node;
		hit->surface = node->kind == TP_SNODE_BUFFER ? node->surface : NULL;
		hit->sx = sx;
		hit->sy = sy;
	}
	return true;
}

bool tp_scene_node_at(struct tp_scene_node *node, double x, double y,
	struct tp_scene_hit *hit) {
	return at_node(node, x, y, 0, 0, hit);
}

static void sync_buffer_from_surface(struct tp_scene_node *buf,
	struct wlr_surface *surface) {
	struct wlr_buffer *buffer =
		surface && surface->buffer ? &surface->buffer->base : NULL;
	tp_scene_buffer_set_buffer(buf, buffer);
	if (surface) {
		struct wlr_fbox src_box;
		wlr_surface_get_buffer_source_box(surface, &src_box);
		tp_scene_buffer_set_source_box(buf, &src_box);
		tp_scene_buffer_set_dest_size(buf, surface->current.width,
			surface->current.height);
		tp_scene_buffer_set_transform(buf, surface->current.transform);
		tp_scene_buffer_set_surface(buf, surface);
		tp_scene_node_set_enabled(buf, surface->mapped);
	} else {
		tp_scene_buffer_set_source_box(buf, NULL);
		tp_scene_buffer_set_dest_size(buf, 0, 0);
		tp_scene_buffer_set_surface(buf, NULL);
		tp_scene_node_set_enabled(buf, false);
	}
}

static bool emit_surface_buffers(struct tp_scene_node *leaf,
	struct wlr_surface *surface, int ox, int oy,
	struct tp_scene_node *(*attach)(struct tp_scene_node *,
		struct tp_scene_node *)) {
	if (!leaf || !surface || !attach)
		return false;
	struct wlr_subsurface *sub;
	wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, ox + sub->current.x,
				oy + sub->current.y, attach))
			return false;
	}
	struct tp_scene_node *buf = buffer_new(NULL);
	if (!buf)
		return false;
	sync_buffer_from_surface(buf, surface);
	buf->x = ox;
	buf->y = oy;
	if (!attach(leaf, buf)) {
		tp_scene_node_destroy(buf);
		return false;
	}
	wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, ox + sub->current.x,
				oy + sub->current.y, attach))
			return false;
	}
	return true;
}

static void surface_bind_sync(struct tp_surface_bind *bind) {
	if (!bind || !bind->leaf || !bind->surface)
		return;
	struct tp_scene_node *leaf = bind->leaf;
	struct tp_scene_box old = {0};
	bool had = tp_scene_node_bounds(leaf, &old);

	struct tp_scene_node *child, *tmp;
	wl_list_for_each_safe(child, tmp, &leaf->interior, link)
		tp_scene_node_destroy(child);
	leaf->main = NULL;

	int gx = bind->geom_x;
	int gy = bind->geom_y;
	if (bind->xdg) {
		gx = -bind->xdg->geometry.x;
		gy = -bind->xdg->geometry.y;
		if (bind->xdg->role == WLR_XDG_SURFACE_ROLE_POPUP && bind->xdg->popup &&
			leaf->parent) {
			tp_scene_node_set_position(leaf->parent,
				bind->xdg->popup->current.geometry.x,
				bind->xdg->popup->current.geometry.y, NULL, NULL);
		}
	}

	/* Match wlroots scene_xdg_surface: the whole subsurface tree (below,
	 * main, above) sits at -geometry so the leaf origin is window geometry. */
	struct wlr_surface *surface = bind->surface;
	struct wlr_subsurface *sub;
	wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, gx + sub->current.x,
				gy + sub->current.y, tp_scene_surface_add_below))
			break;
	}

	struct tp_scene_node *main = buffer_new(NULL);
	if (main) {
		sync_buffer_from_surface(main, surface);
		tp_scene_surface_set_main(leaf, main, gx, gy);
	}

	wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, gx + sub->current.x,
				gy + sub->current.y, tp_scene_surface_add_above))
			break;
	}

	if (had)
		damage_box(leaf, &old);
	struct tp_scene_box now = {0};
	if (tp_scene_node_bounds(leaf, &now))
		damage_box(leaf, &now);
	node_sync_outputs(leaf);
}

static void surface_watch_destroy(struct tp_surface_watch *watch) {
	if (!watch)
		return;
	wl_list_remove(&watch->commit.link);
	wl_list_remove(&watch->destroy.link);
	wl_list_remove(&watch->new_subsurface.link);
	wl_list_remove(&watch->link);
	free(watch);
}

static bool surface_bind_watch(struct tp_surface_bind *bind,
	struct wlr_surface *surface);

static void on_surface_watch_commit(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = wl_container_of(l, watch, commit);
	surface_bind_sync(watch->bind);
}

static void on_surface_watch_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = wl_container_of(l, watch, destroy);
	surface_watch_destroy(watch);
}

static void on_surface_watch_new_subsurface(struct wl_listener *l, void *data) {
	struct tp_surface_watch *watch = wl_container_of(l, watch, new_subsurface);
	struct wlr_subsurface *sub = data;
	if (!sub || !surface_bind_watch(watch->bind, sub->surface))
		return;
	surface_bind_sync(watch->bind);
}

static bool surface_bind_watch(struct tp_surface_bind *bind,
	struct wlr_surface *surface) {
	if (!bind || !surface)
		return false;
	struct tp_surface_watch *existing;
	wl_list_for_each(existing, &bind->watches, link) {
		if (existing->surface == surface)
			return true;
	}
	struct tp_surface_watch *watch = calloc(1, sizeof(*watch));
	if (!watch)
		return false;
	watch->bind = bind;
	watch->surface = surface;
	wl_list_init(&watch->link);
	watch->commit.notify = on_surface_watch_commit;
	wl_signal_add(&surface->events.commit, &watch->commit);
	watch->destroy.notify = on_surface_watch_destroy;
	wl_signal_add(&surface->events.destroy, &watch->destroy);
	watch->new_subsurface.notify = on_surface_watch_new_subsurface;
	wl_signal_add(&surface->events.new_subsurface, &watch->new_subsurface);
	wl_list_insert(bind->watches.prev, &watch->link);

	struct wlr_subsurface *sub;
	wl_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!surface_bind_watch(bind, sub->surface))
			return false;
	}
	wl_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
		if (!surface_bind_watch(bind, sub->surface))
			return false;
	}
	return true;
}

static void surface_bind_detach(struct tp_surface_bind *bind) {
	if (!bind)
		return;
	if (bind->leaf)
		bind->leaf->bind = NULL;
	struct tp_surface_watch *watch, *tmp;
	wl_list_for_each_safe(watch, tmp, &bind->watches, link)
		surface_watch_destroy(watch);
	wl_list_remove(&bind->destroy.link);
	wl_list_remove(&bind->map.link);
	wl_list_remove(&bind->unmap.link);
	free(bind);
}

static void on_surface_bind_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surface_bind *bind = wl_container_of(l, bind, destroy);
	struct tp_scene_node *leaf = bind->leaf;
	surface_bind_detach(bind);
	if (leaf) {
		struct tp_scene_node *child, *tmp;
		wl_list_for_each_safe(child, tmp, &leaf->interior, link)
			tp_scene_node_destroy(child);
		leaf->main = NULL;
	}
}

static void on_surface_bind_map(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surface_bind *bind = wl_container_of(l, bind, map);
	surface_bind_sync(bind);
}

static void on_surface_bind_unmap(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surface_bind *bind = wl_container_of(l, bind, unmap);
	surface_bind_sync(bind);
}

static bool surface_bind_attach(struct tp_scene_node *surface,
	struct wlr_surface *wlr_surface, struct wlr_xdg_surface *xdg) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !wlr_surface)
		return false;
	if (surface->bind)
		surface_bind_detach(surface->bind);
	struct tp_surface_bind *bind = calloc(1, sizeof(*bind));
	if (!bind)
		return false;
	bind->leaf = surface;
	bind->surface = wlr_surface;
	bind->xdg = xdg;
	wl_list_init(&bind->watches);
	bind->destroy.notify = on_surface_bind_destroy;
	wl_signal_add(&wlr_surface->events.destroy, &bind->destroy);
	bind->map.notify = on_surface_bind_map;
	wl_signal_add(&wlr_surface->events.map, &bind->map);
	bind->unmap.notify = on_surface_bind_unmap;
	wl_signal_add(&wlr_surface->events.unmap, &bind->unmap);
	surface->bind = bind;
	if (!surface_bind_watch(bind, wlr_surface)) {
		surface_bind_detach(bind);
		return false;
	}
	surface_bind_sync(bind);
	return true;
}

bool tp_scene_surface_bind(struct tp_scene_node *surface,
	struct wlr_surface *wlr_surface) {
	return surface_bind_attach(surface, wlr_surface, NULL);
}

bool tp_scene_surface_bind_xdg(struct tp_scene_node *surface,
	struct wlr_xdg_surface *xdg) {
	if (!xdg)
		return false;
	return surface_bind_attach(surface, xdg->surface, xdg);
}

void tp_scene_surface_set_geometry(struct tp_scene_node *surface, int geom_x,
	int geom_y) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !surface->bind)
		return;
	if (surface->bind->xdg)
		return;
	if (surface->bind->geom_x == geom_x && surface->bind->geom_y == geom_y)
		return;
	surface->bind->geom_x = geom_x;
	surface->bind->geom_y = geom_y;
	surface_bind_sync(surface->bind);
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

void tp_scene_visit_node(struct tp_scene_node *node, int parent_x, int parent_y,
	tp_scene_leaf_fn fn, void *user) {
	visit_node(node, parent_x, parent_y, fn, user);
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

void tp_scene_visit_anchored_roots(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_root_fn fn, void *user) {
	if (!server || !fn || layer < 0 || layer >= TP_LAYER_COUNT)
		return;
	if (!tp_scene_nodes_use_tam())
		return;
	struct wl_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	struct tp_scene_node *root;
	wl_list_for_each(root, list, slot_link) {
		if (!root->enabled)
			continue;
		fn(root, root->x, root->y, user);
	}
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

/* ---- Output membership and frame-done for tam-bound surfaces ------------ */

#define TP_SURF_OUT_MAX 16

struct tp_surf_track;

struct tp_surf_out {
	struct tp_surf_track *track;
	struct wlr_output *output;
	struct wl_listener destroy;
};

struct tp_surf_track {
	struct wl_list link;
	struct wlr_surface *surface;
	struct wl_listener destroy;
	struct tp_surf_out outs[TP_SURF_OUT_MAX];
	bool suspended;
};

static struct wl_list surf_tracks = { .prev = &surf_tracks, .next = &surf_tracks };
static bool surf_tracks_inited;

static void surf_tracks_ensure(void) {
	if (surf_tracks_inited)
		return;
	wl_list_init(&surf_tracks);
	surf_tracks_inited = true;
}

static void surf_out_clear(struct tp_surf_out *slot) {
	if (!slot || !slot->output)
		return;
	if (slot->destroy.notify) {
		wl_list_remove(&slot->destroy.link);
		slot->destroy.notify = NULL;
	}
	slot->output = NULL;
	slot->track = NULL;
}

static size_t surf_track_count(const struct tp_surf_track *track) {
	size_t n = 0;
	if (!track)
		return 0;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (track->outs[i].output)
			n++;
	}
	return n;
}

static void surf_track_remove_out(struct tp_surf_track *track,
	struct wlr_output *output) {
	if (!track || !output)
		return;
	/* Clear in place; never move a live wl_listener. */
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (track->outs[i].output != output)
			continue;
		surf_out_clear(&track->outs[i]);
		return;
	}
}

static void on_surf_out_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surf_out *slot = wl_container_of(l, slot, destroy);
	struct tp_surf_track *track = slot->track;
	wl_list_remove(&slot->destroy.link);
	slot->destroy.notify = NULL;
	slot->output = NULL;
	slot->track = NULL;
	if (track && surf_track_count(track) == 0)
		track->suspended = true;
}

static bool surf_track_has_out(const struct tp_surf_track *track,
	struct wlr_output *output) {
	if (!track || !output)
		return false;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (track->outs[i].output == output)
			return true;
	}
	return false;
}

static bool surf_track_add_out(struct tp_surf_track *track,
	struct wlr_output *output) {
	if (!track || !output)
		return false;
	if (surf_track_has_out(track, output))
		return true;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (track->outs[i].output)
			continue;
		struct tp_surf_out *slot = &track->outs[i];
		slot->track = track;
		slot->output = output;
		slot->destroy.notify = on_surf_out_destroy;
		wl_signal_add(&output->events.destroy, &slot->destroy);
		return true;
	}
	return false;
}

static void surf_track_snapshot(const struct tp_surf_track *track,
	struct wlr_output **out, size_t *n_out) {
	size_t n = 0;
	if (!track || !out || !n_out) {
		if (n_out)
			*n_out = 0;
		return;
	}
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (!track->outs[i].output)
			continue;
		out[n++] = track->outs[i].output;
	}
	*n_out = n;
}

static void surf_track_apply_scale(struct tp_surf_track *track) {
	if (!track || !track->surface || track->suspended)
		return;
	if (surf_track_count(track) == 0)
		return;
	double scale = 1.0;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		struct wlr_output *o = track->outs[i].output;
		if (o && o->scale > scale)
			scale = o->scale;
	}
	wlr_fractional_scale_v1_notify_scale(track->surface, scale);
	wlr_surface_set_preferred_buffer_scale(track->surface, (int32_t)ceil(scale));
}

static void surf_track_apply_membership(struct tp_surf_track *track,
	bool was_suspended, size_t prev_n, struct wlr_output *const *prev) {
	if (!track || !track->surface)
		return;

	if (surf_track_count(track) == 0) {
		/* Transition to zero visible outputs: keep entered list and scale. */
		track->suspended = true;
		return;
	}

	if (was_suspended || track->suspended) {
		/* Reappearing: leave entered outputs that are no longer active. */
		struct wlr_surface_output *entered, *tmp;
		wl_list_for_each_safe(entered, tmp, &track->surface->current_outputs,
			link) {
			bool active = surf_track_has_out(track, entered->output);
			if (!active)
				wlr_surface_send_leave(track->surface, entered->output);
		}
		track->suspended = false;
	} else {
		/* Still visible: leave outputs that dropped out of the active set. */
		for (size_t i = 0; i < prev_n; i++) {
			if (!prev[i])
				continue;
			if (!surf_track_has_out(track, prev[i]))
				wlr_surface_send_leave(track->surface, prev[i]);
		}
	}

	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		if (track->outs[i].output)
			wlr_surface_send_enter(track->surface, track->outs[i].output);
	}
	surf_track_apply_scale(track);
}

static void surf_track_destroy(struct tp_surf_track *track) {
	if (!track)
		return;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++)
		surf_out_clear(&track->outs[i]);
	if (track->destroy.notify) {
		wl_list_remove(&track->destroy.link);
		track->destroy.notify = NULL;
	}
	wl_list_remove(&track->link);
	free(track);
}

static void on_surf_track_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_surf_track *track = wl_container_of(l, track, destroy);
	surf_track_destroy(track);
}

static struct tp_surf_track *surf_track_get(struct wlr_surface *surface,
	bool create) {
	if (!surface)
		return NULL;
	surf_tracks_ensure();
	struct tp_surf_track *track;
	wl_list_for_each(track, &surf_tracks, link) {
		if (track->surface == surface)
			return track;
	}
	if (!create)
		return NULL;
	track = calloc(1, sizeof(*track));
	if (!track)
		return NULL;
	track->surface = surface;
	track->destroy.notify = on_surf_track_destroy;
	wl_signal_add(&surface->events.destroy, &track->destroy);
	wl_list_insert(&surf_tracks, &track->link);
	return track;
}

static bool surface_in_visible(struct wlr_surface *surface,
	struct wlr_surface *const *visible, size_t n_visible) {
	if (!surface || !visible)
		return false;
	for (size_t i = 0; i < n_visible; i++) {
		if (visible[i] == surface)
			return true;
	}
	return false;
}

static bool rect_overlap(int x, int y, int w, int h, const struct tp_rect *r) {
	if (!r || w <= 0 || h <= 0 || r->w <= 0 || r->h <= 0)
		return false;
	return x < r->x + r->w && x + w > r->x && y < r->y + r->h && y + h > r->y;
}

static void surf_track_set_outputs(struct tp_surf_track *track,
	struct wlr_output *const *outs, size_t n) {
	if (!track)
		return;
	bool was_suspended = track->suspended || surf_track_count(track) == 0;
	struct wlr_output *prev[TP_SURF_OUT_MAX];
	size_t prev_n = 0;
	surf_track_snapshot(track, prev, &prev_n);

	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		struct wlr_output *cur = track->outs[i].output;
		if (!cur)
			continue;
		bool keep = false;
		for (size_t j = 0; j < n; j++) {
			if (outs[j] == cur) {
				keep = true;
				break;
			}
		}
		if (!keep)
			surf_track_remove_out(track, cur);
	}
	for (size_t j = 0; j < n; j++) {
		if (outs[j])
			surf_track_add_out(track, outs[j]);
	}
	surf_track_apply_membership(track, was_suspended, prev_n, prev);
}

static void sync_buffer_outputs(struct tp_scene_node *leaf, int lx, int ly,
	struct tp_server *server) {
	struct wlr_surface *surf = tp_scene_node_surface(leaf);
	if (!surf || !server)
		return;
	struct tp_surf_track *track = surf_track_get(surf, true);
	if (!track)
		return;

	struct wlr_output *active[TP_SURF_OUT_MAX];
	size_t n = 0;
	if (chain_enabled(leaf)) {
		int w = 0, h = 0;
		tp_scene_node_wh(leaf, &w, &h);
		struct tp_monitor *m;
		wl_list_for_each(m, &server->monitors, link) {
			if (!m->output || m->disabled)
				continue;
			if (!wlr_output_layout_get(server->output_layout, m->output))
				continue;
			if (!rect_overlap(lx, ly, w, h, &m->area))
				continue;
			if (n < TP_SURF_OUT_MAX)
				active[n++] = m->output;
		}
	}
	surf_track_set_outputs(track, active, n);
}

static void sync_outputs_walk(struct tp_scene_node *node, int lx, int ly,
	struct tp_server *server) {
	if (!node || !server)
		return;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		struct tp_scene_node *child;
		wl_list_for_each(child, &node->children, link)
			sync_outputs_walk(child, lx, ly, server);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		wl_list_for_each(child, &node->interior, link)
			sync_outputs_walk(child, lx, ly, server);
		return;
	}
	sync_buffer_outputs(node, lx, ly, server);
}

static void node_sync_outputs(struct tp_scene_node *node) {
	if (!node || node->wlr || !tp_scene_nodes_use_tam())
		return;
	struct tp_server *server = node->server;
	if (!server) {
		for (struct tp_scene_node *n = node; n; n = n->parent) {
			if (n->server) {
				server = n->server;
				break;
			}
		}
	}
	if (!server || !server->output_layout)
		return;
	surf_tracks_ensure();
	/* Bounds are relative to this node; monitor areas are layout-absolute.
	 * Start from the parent origin the same way damage_box does. */
	int ox = 0, oy = 0;
	layout_origin(node, &ox, &oy);
	sync_outputs_walk(node, ox, oy, server);
}

void tp_scene_surface_outputs_sync(struct wlr_output *output,
	struct wlr_surface *const *visible, size_t n_visible) {
	if (!output || !tp_scene_nodes_use_tam())
		return;
	surf_tracks_ensure();

	/* Drop this output from tracks that are no longer visible here. */
	struct tp_surf_track *track, *tmp;
	wl_list_for_each_safe(track, tmp, &surf_tracks, link) {
		if (!surf_track_has_out(track, output))
			continue;
		if (surface_in_visible(track->surface, visible, n_visible))
			continue;
		bool was_suspended = track->suspended;
		struct wlr_output *prev[TP_SURF_OUT_MAX];
		size_t prev_n = 0;
		surf_track_snapshot(track, prev, &prev_n);
		surf_track_remove_out(track, output);
		surf_track_apply_membership(track, was_suspended, prev_n, prev);
	}

	/* Ensure visible surfaces enter this output. */
	for (size_t i = 0; i < n_visible; i++) {
		struct wlr_surface *surface = visible[i];
		if (!surface)
			continue;
		track = surf_track_get(surface, true);
		if (!track)
			continue;
		if (surf_track_has_out(track, output)) {
			/* Still visible here; refresh preferred scale in case scales
			 * changed on other outputs. */
			if (!track->suspended)
				surf_track_apply_scale(track);
			continue;
		}
		bool was_suspended = track->suspended || surf_track_count(track) == 0;
		struct wlr_output *prev[TP_SURF_OUT_MAX];
		size_t prev_n = 0;
		surf_track_snapshot(track, prev, &prev_n);
		if (!surf_track_add_out(track, output))
			continue;
		surf_track_apply_membership(track, was_suspended, prev_n, prev);
	}
}

static struct wlr_output *surf_track_pacing(const struct tp_surf_track *track) {
	if (!track || track->suspended || surf_track_count(track) == 0)
		return NULL;
	struct wlr_output *best = NULL;
	for (size_t i = 0; i < TP_SURF_OUT_MAX; i++) {
		struct wlr_output *o = track->outs[i].output;
		if (!o)
			continue;
		if (!best || o->refresh > best->refresh)
			best = o;
	}
	return best;
}

void tp_scene_nodes_send_frame_done(struct wlr_output *output,
	const struct timespec *when) {
	if (!output || !when || !tp_scene_nodes_use_tam())
		return;
	surf_tracks_ensure();
	struct tp_surf_track *track;
	wl_list_for_each(track, &surf_tracks, link) {
		if (surf_track_pacing(track) != output)
			continue;
		wlr_surface_send_frame_done(track->surface, when);
	}
}
