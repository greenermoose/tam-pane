/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "scene_node_private.h"

static tp_scene_damage_fn damager;

/* Send enter/leave and preferred scale as soon as a node is shown or moved,
 * matching wlroots scene_node_update — not only during the first present. */

void tp_scene_node_set_damager(tp_scene_damage_fn fn) {
	damager = fn;
}

bool tp_scene_nodes_env_valid(bool *out_use_tam) {
	const char *choice = getenv("TAM_PANE_NODES");
	bool tam = !choice || !*choice || strcmp(choice, "tam") == 0;
	if (out_use_tam)
		*out_use_tam = tam;
	if (tam)
		return true;
	if (strcmp(choice, "wlr") == 0)
		tam_log_error("TAM_PANE_NODES=wlr was retired in P6 0.7.44");
	else
		tam_log_error("unknown TAM_PANE_NODES='%s' (expected 'tam')", choice);
	return false;
}

void tp_scene_slots_init(struct tp_server *server) {
	if (!server)
		return;
	for (int i = 0; i < TP_LAYER_COUNT; i++) {
		tp_list_init(&server->scene_before[i]);
		tp_list_init(&server->scene_after[i]);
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
	tp_list_init(&n->link);
	tp_list_init(&n->slot_link);
	tp_list_init(&n->children);
	tp_list_init(&n->interior);
	tp_list_init(&n->destroy_listeners);
	return n;
}

static struct tp_list *slot_list(struct tp_scene_node *node) {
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

void tp_node_damage_box(struct tp_scene_node *node, const struct tp_scene_box *box) {
	if (!damager || !node || !box || !box->valid)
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
		tp_list_for_each(child, &node->children, link)
			bounds_at(child, lx, ly, acc, any);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		const struct tp_scene_node *child;
		tp_list_for_each(child, &node->interior, link)
			bounds_at(child, lx, ly, acc, any);
		return;
	}
	int w = node->w;
	int h = node->h;
	if (node->kind == TP_SNODE_BUFFER) {
		if (node->dst_w > 0 && node->dst_h > 0) {
			w = node->dst_w;
			h = node->dst_h;
		} else {
			tp_transform_coords(node->transform, &w, &h);
		}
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

static void drop_cached_texture(struct tp_scene_node *node) {
	if (!node || !node->cached_tex)
		return;
	if (!node->server || node->server->renderer == node->cached_tex_renderer)
		tp_hw_texture_destroy(node->cached_tex);
	node->cached_tex = NULL;
	node->cached_tex_dirty = false;
	node->cached_tex_renderer = NULL;
}

void tp_node_swap_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer) {
	/* Lock before unlock: the same buffer may be set again. */
	if (buffer)
		tp_hw_buffer_lock(buffer);
	if (node->buffer_locked && node->buffer)
		tp_hw_buffer_unlock(node->buffer);
	node->buffer = buffer;
	node->buffer_locked = buffer != NULL;
	if (buffer) {
		node->w = buffer->width;
		node->h = buffer->height;
	} else {
		node->w = 0;
		node->h = 0;
	}
}

void tp_node_own_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer) {
	drop_cached_texture(node);
	tp_node_swap_buffer(node, buffer);
}

struct tp_hw_texture *tp_scene_node_cached_texture(struct tp_scene_node *node,
	struct tp_hw_renderer *renderer) {
	if (!node || node->kind != TP_SNODE_BUFFER || !node->buffer || !renderer)
		return NULL;
	if (node->cached_tex && node->cached_tex_renderer == renderer) {
		if (!node->cached_tex_dirty)
			return node->cached_tex;
		struct tp_region damage = {0};
		tp_region_reset(&damage, &node->upload_box);
		bool ok = tp_egl_texture_upload(node->cached_tex, node->buffer,
			tp_region_empty(&damage) ? NULL : &damage);
		tp_region_fini(&damage);
		if (ok) {
			node->cached_tex_dirty = false;
			return node->cached_tex;
		}
		drop_cached_texture(node);
	}
	if (node->cached_tex) {
		/* Previous renderer was replaced on GPU reset; drop without destroy. */
		node->cached_tex = NULL;
		node->cached_tex_renderer = NULL;
	}
	node->cached_tex_dirty = false;
	node->cached_tex = tp_hw_texture_from_buffer(renderer, node->buffer);
	node->cached_tex_renderer = node->cached_tex ? renderer : NULL;
	return node->cached_tex;
}


void tp_scene_node_destroy(struct tp_scene_node *node) {
	if (!node)
		return;

	struct tp_scene_listener *listener, *ltmp;
	tp_list_for_each_safe(listener, ltmp, &node->destroy_listeners, link)
		listener->notify(listener, node);


	if (node->enabled) {
		struct tp_scene_box old;
		if (tp_scene_node_bounds(node, &old))
			tp_node_damage_box(node, &old);
	}
	node->enabled = false;

	struct tp_scene_node *child, *tmp;
	tp_list_for_each_safe(child, tmp, &node->children, link)
		tp_scene_node_destroy(child);
	tp_list_for_each_safe(child, tmp, &node->interior, link)
		tp_scene_node_destroy(child);

	if (node->parent) {
		if (node->parent->main == node)
			node->parent->main = NULL;
		tp_list_remove(&node->link);
	}
	if (node->slotted)
		tp_list_remove(&node->slot_link);
	drop_cached_texture(node);
	if (node->buffer_locked && node->buffer)
		tp_hw_buffer_unlock(node->buffer);
	free(node);
}

static void propagate_server(struct tp_scene_node *node,
	struct tp_server *server) {
	if (!node || node->server == server)
		return;
	node->server = server;
	struct tp_scene_node *child;
	tp_list_for_each(child, &node->children, link)
		propagate_server(child, server);
	tp_list_for_each(child, &node->interior, link)
		propagate_server(child, server);
}

static bool anchor_node(struct tp_scene_node *node, struct tp_server *server,
	int layer, enum tp_scene_anchor anchor) {
	propagate_server(node, server);
	node->anchor = anchor;
	if (!server || layer < 0 || layer >= TP_LAYER_COUNT)
		return false;
	node->slotted = true;
	node->slot_layer = layer;
	struct tp_list *list = anchor == TP_SCENE_ANCHOR_BEFORE
		? &server->scene_before[layer]
		: &server->scene_after[layer];
	tp_list_remove(&node->slot_link);
	tp_list_insert(list->prev, &node->slot_link);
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
	tp_list_remove(&n->link);
	tp_list_insert(parent->children.prev, &n->link);
	return n;
}

struct tp_scene_node *tp_scene_tree_anchor(struct tp_server *server,
	int layer, enum tp_scene_anchor anchor) {
	struct tp_scene_node *n = node_new(TP_SNODE_TREE);
	if (!n)
		return NULL;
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
	tp_list_remove(&n->link);
	tp_list_insert(parent->children.prev, &n->link);
	struct tp_scene_box box;
	if (tp_scene_node_bounds(n, &box))
		tp_node_damage_box(n, &box);
	return n;
}

static struct tp_scene_node *buffer_new(struct tp_hw_buffer *buffer) {
	struct tp_scene_node *n = node_new(TP_SNODE_BUFFER);
	if (!n)
		return NULL;
	tp_node_own_buffer(n, buffer);
	return n;
}

struct tp_scene_node *tp_scene_buffer_create(struct tp_scene_node *parent,
	struct tp_hw_buffer *buffer) {
	if (!parent || parent->kind != TP_SNODE_TREE)
		return NULL;
	struct tp_scene_node *n = buffer_new(buffer);
	if (!n)
		return NULL;
	n->parent = parent;
	n->server = parent->server;
	tp_list_remove(&n->link);
	tp_list_insert(parent->children.prev, &n->link);
	struct tp_scene_box box;
	if (tp_scene_node_bounds(n, &box))
		tp_node_damage_box(n, &box);
	return n;
}

struct tp_scene_node *tp_scene_buffer_anchor(struct tp_server *server,
	int layer, enum tp_scene_anchor anchor,
	struct tp_hw_buffer *buffer) {
	struct tp_scene_node *n = buffer_new(buffer);
	if (!n)
		return NULL;
	if (!anchor_node(n, server, layer, anchor)) {
		tp_scene_node_destroy(n);
		return NULL;
	}
	struct tp_scene_box box;
	if (tp_scene_node_bounds(n, &box))
		tp_node_damage_box(n, &box);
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
	tp_list_remove(&n->link);
	tp_list_insert(parent->children.prev, &n->link);
	return n;
}

static void detach_link(struct tp_scene_node *node) {
	tp_list_remove(&node->link);
	tp_list_init(&node->link);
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
		tp_list_insert(surface->main->link.prev, &node->link);
	else {
		struct tp_scene_node *child;
		tp_list_for_each(child, &surface->interior, link) {
			if (child->above_part) {
				tp_list_insert(child->link.prev, &node->link);
				return node;
			}
		}
		tp_list_insert(surface->interior.prev, &node->link);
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
	tp_list_for_each(child, &surface->interior, link) {
		if (child->above_part) {
			tp_list_insert(child->link.prev, &node->link);
			return node;
		}
	}
	tp_list_insert(surface->interior.prev, &node->link);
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
	tp_list_insert(surface->interior.prev, &node->link);
	return node;
}

void tp_scene_node_set_enabled(struct tp_scene_node *node, bool enabled) {
	if (!node || node->enabled == enabled)
		return;
	if (enabled) {
		node->enabled = true;
		struct tp_scene_box box;
		if (tp_scene_node_bounds(node, &box))
			tp_node_damage_box(node, &box);
		return;
	}
	/* Damage while still enabled: damage_box refuses a disabled chain. */
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	if (had)
		tp_node_damage_box(node, &old);
	node->enabled = false;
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
	struct tp_scene_box now;
	bool has = tp_scene_node_bounds(node, &now);
	if (new_box)
		*new_box = now;
	if (had)
		tp_node_damage_box(node, &old);
	if (has)
		tp_node_damage_box(node, &now);
}

static struct tp_list *sibling_link(struct tp_scene_node *node) {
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
	if (!siblings(node, sibling))
		return;
	struct tp_list *link = sibling_link(node);
	if (link->prev == sibling_link(sibling))
		return;
	struct tp_scene_box box;
	bool had = tp_scene_node_bounds(node, &box);
	tp_list_remove(link);
	tp_list_insert(sibling_link(sibling), link);
	if (had)
		tp_node_damage_box(node, &box);
}

void tp_scene_node_place_below(struct tp_scene_node *node,
	struct tp_scene_node *sibling) {
	if (!node || !sibling || node == sibling)
		return;
	if (!siblings(node, sibling))
		return;
	struct tp_list *link = sibling_link(node);
	if (link->next == sibling_link(sibling))
		return;
	struct tp_scene_box box;
	bool had = tp_scene_node_bounds(node, &box);
	tp_list_remove(link);
	tp_list_insert(sibling_link(sibling)->prev, link);
	if (had)
		tp_node_damage_box(node, &box);
}

static struct tp_list *order_list(struct tp_scene_node *node) {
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
	struct tp_list *list = order_list(node);
	if (!list || tp_list_empty(list))
		return;
	struct tp_scene_node *top;
	if (node->slotted)
		top = tp_container_of(list->prev, top, slot_link);
	else
		top = tp_container_of(list->prev, top, link);
	if (node == top)
		return;
	tp_scene_node_place_above(node, top);
}

void tp_scene_node_lower_to_bottom(struct tp_scene_node *node) {
	if (!node)
		return;
	struct tp_list *list = order_list(node);
	if (!list || tp_list_empty(list))
		return;
	struct tp_scene_node *bottom;
	if (node->slotted)
		bottom = tp_container_of(list->next, bottom, slot_link);
	else
		bottom = tp_container_of(list->next, bottom, link);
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
	bool had = tp_scene_node_bounds(node, &old);
	if (had)
		tp_node_damage_box(node, &old);
	if (node->parent) {
		if (node->parent->main == node)
			node->parent->main = NULL;
		tp_list_remove(&node->link);
	}
	if (node->slotted) {
		tp_list_remove(&node->slot_link);
		tp_list_init(&node->slot_link);
		node->slotted = false;
	}
	node->parent = new_parent;
	propagate_server(node, new_parent->server);
	tp_list_insert(new_parent->children.prev, &node->link);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		tp_node_damage_box(node, &now);
	return true;
}

bool tp_scene_node_reanchor(struct tp_scene_node *node, struct tp_server *server,
	int layer, enum tp_scene_anchor anchor) {
	if (!node || !server || node->parent)
		return false;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	if (had)
		tp_node_damage_box(node, &old);
	if (node->slotted) {
		tp_list_remove(&node->slot_link);
		tp_list_init(&node->slot_link);
		node->slotted = false;
	}
	if (!anchor_node(node, server, layer, anchor))
		return false;
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		tp_node_damage_box(node, &now);
	return true;
}
