/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.44 scene nodes. List order matches wlroots: append is top. */
#include "tam-pane/scene_node.h"
#include "tam-pane/renderer.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include "tam-pane/wire/surface.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#ifndef TP_NATIVE_PRODUCTION
#include "region_wlr.h"
#else
#include "tam-pane/platform/native.h"
#endif
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_output.h>
#endif
#include "tam-pane/output_layout.h"
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/addon.h>
#endif

struct tp_surface_bind;

struct tp_scene_node {
	enum tp_snode_kind kind;
	struct tp_scene_node *parent;
	struct tp_server *server;
	struct tp_list link;
	struct tp_list slot_link;
	struct tp_list children;
	struct tp_list interior;
	struct tp_list destroy_listeners;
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
	enum tp_hw_output_transform transform;
	struct tp_frect src_box;
	tp_scene_point_accepts_fn point_accepts;
	bool ignore_input;
	struct tp_hw_buffer *buffer;
	bool buffer_locked;
	struct tp_hw_texture *cached_tex;
	bool cached_tex_dirty;
	struct tp_box32 upload_box; /* empty means upload the complete texture */
	struct tp_hw_renderer *cached_tex_renderer;
	struct tp_hw_surface *surface;
	struct tp_wire_surface *wire_surface;
	uint64_t wire_attachment;
	struct tp_surface_bind *bind;
	void *data;
};

struct tp_surface_watch {
	struct tp_surface_bind *bind;
	struct tp_hw_surface *surface;
	struct tp_listener commit;
	struct tp_listener destroy;
	struct tp_listener new_subsurface;
	struct tp_listener map;
	struct tp_listener unmap;
	struct tp_list link;
};

struct tp_surface_bind {
	struct tp_scene_node *leaf;
	struct tp_hw_surface *surface;
	struct tp_hw_xdg_surface *xdg;
	int geom_x, geom_y;
	struct tp_list watches;
	struct tp_listener destroy;
};

static tp_scene_damage_fn damager;

/* Send enter/leave and preferred scale as soon as a node is shown or moved,
 * matching wlroots scene_node_update — not only during the first present. */
#ifndef TP_NATIVE_PRODUCTION
static void node_sync_outputs(struct tp_scene_node *node);
#endif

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

static void damage_box(struct tp_scene_node *node, const struct tp_scene_box *box) {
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

static void swap_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer) {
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

static void own_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer) {
	drop_cached_texture(node);
	swap_buffer(node, buffer);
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

#ifndef TP_NATIVE_PRODUCTION
static void surface_bind_detach(struct tp_surface_bind *bind);
#endif

void tp_scene_node_destroy(struct tp_scene_node *node) {
	if (!node)
		return;

	struct tp_scene_listener *listener, *ltmp;
	tp_list_for_each_safe(listener, ltmp, &node->destroy_listeners, link)
		listener->notify(listener, node);

#ifndef TP_NATIVE_PRODUCTION
	if (node->bind)
		surface_bind_detach(node->bind);
#endif

	if (node->enabled) {
		struct tp_scene_box old;
		if (tp_scene_node_bounds(node, &old))
			damage_box(node, &old);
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
		damage_box(n, &box);
	return n;
}

static struct tp_scene_node *buffer_new(struct tp_hw_buffer *buffer) {
	struct tp_scene_node *n = node_new(TP_SNODE_BUFFER);
	if (!n)
		return NULL;
	own_buffer(n, buffer);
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
		damage_box(n, &box);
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
		damage_box(n, &box);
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
			damage_box(node, &box);
#ifndef TP_NATIVE_PRODUCTION
		node_sync_outputs(node);
#endif
		return;
	}
	/* Damage while still enabled: damage_box refuses a disabled chain. */
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	if (had)
		damage_box(node, &old);
	node->enabled = false;
#ifndef TP_NATIVE_PRODUCTION
	node_sync_outputs(node);
#endif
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
		damage_box(node, &old);
	if (has)
		damage_box(node, &now);
#ifndef TP_NATIVE_PRODUCTION
	node_sync_outputs(node);
#endif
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
		damage_box(node, &box);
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
		damage_box(node, &box);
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
		damage_box(node, &old);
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
		damage_box(node, &now);
#ifndef TP_NATIVE_PRODUCTION
	node_sync_outputs(node);
#endif
	return true;
}

bool tp_scene_node_reanchor(struct tp_scene_node *node, struct tp_server *server,
	int layer, enum tp_scene_anchor anchor) {
	if (!node || !server || node->parent)
		return false;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	if (had)
		damage_box(node, &old);
	if (node->slotted) {
		tp_list_remove(&node->slot_link);
		tp_list_init(&node->slot_link);
		node->slotted = false;
	}
	if (!anchor_node(node, server, layer, anchor))
		return false;
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
	return true;
}

void tp_scene_buffer_set_buffer(struct tp_scene_node *node,
	struct tp_hw_buffer *buffer) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	own_buffer(node, buffer);
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_buffer_set_dest_size(struct tp_scene_node *node, int width,
	int height) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (node->dst_w == width && node->dst_h == height)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	node->dst_w = width;
	node->dst_h = height;
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_buffer_set_transform(struct tp_scene_node *node,
	enum tp_hw_output_transform transform) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (node->transform == transform)
		return;
	node->transform = transform;
	struct tp_scene_box bounds;
	if (tp_scene_node_bounds(node, &bounds))
		damage_box(node, &bounds);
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
	struct tp_scene_box box;
	if (tp_scene_node_bounds(node, &box))
		damage_box(node, &box);
}

void tp_scene_buffer_set_surface(struct tp_scene_node *node,
	struct tp_hw_surface *surface) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->surface = surface;
	node->wire_surface = NULL;
}

/* Keep the scene's current buffer ABI at this boundary. SHM storage belongs
 * to the compositor after release; DMA-BUF descriptors remain borrowed from
 * a locked native buffer for as long as the scene or backend uses them. */
struct wire_scene_buffer {
	struct tp_hw_buffer base;
	struct tp_wire_buffer *dmabuf;
	size_t stride;
	uint32_t format;
	unsigned char pixels[];
};

static void wire_scene_buffer_destroy(struct tp_hw_buffer *base) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	tp_wire_buffer_unlock(buffer->dmabuf);
	tp_hw_buffer_finish(base);
	free(buffer);
}

static bool wire_scene_buffer_dmabuf(struct tp_hw_buffer *base,
	struct tp_hw_dmabuf_attributes *out) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	const struct tp_wire_dmabuf *dma = tp_wire_buffer_dmabuf(buffer->dmabuf);
	if (!dma)
		return false;
	*out = (struct tp_hw_dmabuf_attributes){
		.width = dma->width, .height = dma->height, .format = dma->format,
		.modifier = dma->modifier, .n_planes = dma->planes,
	};
	for (unsigned i = 0; i < dma->planes; i++) {
		out->fd[i] = dma->fd[i];
		out->offset[i] = dma->offset[i];
		out->stride[i] = dma->stride[i];
	}
	return true;
}

static bool wire_scene_buffer_begin(struct tp_hw_buffer *base, uint32_t flags,
	void **pixels, uint32_t *format, size_t *stride) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	if (buffer->dmabuf || (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE))
		return false;
	*pixels = buffer->pixels;
	*format = buffer->format;
	*stride = buffer->stride;
	return true;
}

static void wire_scene_buffer_end(struct tp_hw_buffer *base) {
	(void)base;
}

static bool wire_scene_buffer_shm(struct tp_hw_buffer *base,
				  struct tp_hw_shm_attributes *out) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	if (buffer->dmabuf)
		return false;
	*out = (struct tp_hw_shm_attributes){
		.fd = -1, .width = base->width, .height = base->height,
		.format = buffer->format, .offset = 0, .stride = buffer->stride,
	};
	return true;
}

static const struct tp_hw_buffer_impl wire_scene_buffer_impl = {
	.destroy = wire_scene_buffer_destroy,
	.get_dmabuf = wire_scene_buffer_dmabuf,
	.get_shm = wire_scene_buffer_shm,
	.begin_data_ptr_access = wire_scene_buffer_begin,
	.end_data_ptr_access = wire_scene_buffer_end,
};

static bool exclusive_snapshot(struct tp_hw_buffer *b, int width, int height) {
	if (!b || b->impl != &wire_scene_buffer_impl || b->width != width || b->height != height)
		return false;
	struct wire_scene_buffer *snapshot = tp_container_of(b, snapshot, base);
	if (snapshot->dmabuf)
		return false;
#ifdef TP_NATIVE_PRODUCTION
	return b->locks == 1 && !b->mapped;
#else
	return b->n_locks == 1 && !b->accessing_data_ptr;
#endif
}

/* A single attachment in identity coordinates can refresh part of
 * the previous snapshot. A second commit before drawing still copies
 * its rows, but needs a full GPU upload to cover both commits. */
static struct tp_box32 changed_pixels(struct tp_scene_node *node,
	const struct tp_wire_surface_state *state, int width, int height) {
	if (state->has_source || state->scale != 1 || state->transform ||
		state->width != width || state->height != height ||
		node->transform || node->dst_w != width || node->dst_h != height ||
		node->src_box.x || node->src_box.y ||
		node->src_box.w != width || node->src_box.h != height)
		return (struct tp_box32){0};
	const struct tp_region *a = state->damage, *b = state->buffer_damage;
	bool da = a && tp_region_not_empty(a), db = b && tp_region_not_empty(b);
	if (da == db)
		return (struct tp_box32){0};
	struct tp_box32 r = *tp_region_extents(da ? a : b);
	if (r.x1 < 0 || r.y1 < 0 || r.x2 > width || r.y2 > height ||
		(r.x1 == 0 && r.y1 == 0 && r.x2 == width && r.y2 == height))
		return (struct tp_box32){0};
	return r;
}

static struct tp_hw_buffer *wire_scene_attach(struct tp_wire_surface *surface,
	struct tp_wire_buffer *source, struct tp_scene_node *node) {
	struct tp_hw_buffer *previous = node->buffer_locked ? node->buffer : NULL;
	int32_t width, height;
	tp_wire_buffer_size(source, &width, &height);
	bool dma = tp_wire_buffer_dmabuf(source) != NULL;
	size_t pitch = (size_t)width * 4;
	if (!pitch || (size_t)height > (SIZE_MAX - sizeof(struct wire_scene_buffer)) / pitch)
		return NULL;
	size_t bytes = dma ? 0 : pitch * height;
	bool reuse = !dma && exclusive_snapshot(previous, width, height);
	struct wire_scene_buffer *buffer = reuse ? tp_container_of(previous, buffer, base) :
		malloc(sizeof(*buffer) + bytes);
	if (!buffer)
		return NULL;
	if (dma) {
		buffer->dmabuf = tp_wire_buffer_lock(source);
	} else {
		struct tp_box32 r = {0};
		uint32_t format = 0;
		if (reuse && node->wire_surface == surface) {
			r = changed_pixels(node, tp_wire_surface_current(surface), width, height);
			format = buffer->format == DRM_FORMAT_ARGB8888 ?
				WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
		}
		if (!tp_wire_surface_snapshot_shm(surface, buffer->pixels, bytes, &format, &r)) {
			if (!reuse)
				free(buffer);
			return NULL;
		}
		node->upload_box = node->cached_tex_dirty ? (struct tp_box32){0} : r;
		buffer->dmabuf = NULL;
		buffer->stride = pitch;
		buffer->format = format == WL_SHM_FORMAT_ARGB8888 ?
			DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
	}
	if (!reuse)
		tp_hw_buffer_init(&buffer->base, &wire_scene_buffer_impl, width, height);
	return &buffer->base;
}

void tp_scene_buffer_set_wire_peer(struct tp_scene_node *node, struct tp_wire_surface *surface) {
	if (node && node->kind == TP_SNODE_BUFFER)
		node->wire_surface = surface;
}

bool tp_scene_buffer_apply_wire(struct tp_scene_node *node,
	struct tp_wire_surface *surface) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return false;
	const struct tp_wire_surface_state *state = surface ?
		tp_wire_surface_current(surface) : NULL;
	bool has_buffer = state && state->buffer;
	bool changed = node->wire_surface != surface ||
		(state && node->wire_attachment != state->attachment);
	struct tp_hw_buffer *new_buffer = NULL;
	if (has_buffer && (changed || !node->buffer)) {
		new_buffer = wire_scene_attach(surface, state->buffer, node);
		if (!new_buffer)
			return false;
	}

	struct tp_scene_box old = {0};
	bool had = tp_scene_node_bounds(node, &old);
	enum tp_hw_output_transform transform = state ? state->transform : WL_OUTPUT_TRANSFORM_NORMAL;
	struct tp_frect source = {0};
	struct tp_hw_buffer *buffer = new_buffer ? new_buffer : node->buffer;
	if (has_buffer) {
		source.w = buffer->width;
		source.h = buffer->height;
	}
	if (has_buffer && state->has_source) {
		struct tp_frect crop = {
			state->source[0] * state->scale, state->source[1] * state->scale,
			state->source[2] * state->scale, state->source[3] * state->scale,
		};
		int width = buffer->width, height = buffer->height;
		tp_transform_coords(transform, &width, &height);
		tp_frect_transform(&source, &crop, tp_transform_invert(transform),
			width, height);
	}
	bool buffer_dirty = state && state->buffer_damage && tp_region_not_empty(state->buffer_damage);
	bool identity = has_buffer && !state->has_source && state->scale == 1 &&
		transform == WL_OUTPUT_TRANSFORM_NORMAL && state->width == buffer->width &&
		state->height == buffer->height;
	bool full_damage = node->wire_surface != surface || !state ||
		(node->buffer != NULL) != has_buffer || node->dst_w != state->width ||
		node->dst_h != state->height || node->transform != transform ||
		memcmp(&node->src_box, &source, sizeof(source)) != 0 ||
		(buffer_dirty && !identity);
	if (new_buffer && new_buffer == node->buffer) {
		node->cached_tex_dirty = true;
		new_buffer = NULL; /* Existing owner and lock are unchanged. */
	} else if (new_buffer && node->cached_tex && node->buffer &&
		!tp_wire_buffer_dmabuf(state->buffer) &&
		node->buffer->width == new_buffer->width && node->buffer->height == new_buffer->height) {
		swap_buffer(node, new_buffer);
		node->cached_tex_dirty = true;
	} else if (new_buffer || !has_buffer) {
		own_buffer(node, new_buffer);
	}
	if (new_buffer)
		tp_hw_buffer_drop(new_buffer);
	node->surface = NULL;
	node->wire_surface = surface;
	node->wire_attachment = state ? state->attachment : 0;
	node->dst_w = state ? state->width : 0;
	node->dst_h = state ? state->height : 0;
	node->transform = transform;
	node->src_box = source;
	struct tp_scene_box now;
	bool has = tp_scene_node_bounds(node, &now);
	if (full_damage) {
		if (had)
			damage_box(node, &old);
		if (has)
			damage_box(node, &now);
	} else if (has) {
		const struct tp_region *regions[] = {state->damage,
			identity ? state->buffer_damage : NULL};
		for (size_t pass = 0; pass < sizeof(regions) / sizeof(regions[0]); pass++) {
			if (!regions[pass])
				continue;
			size_t count;
			const struct tp_box32 *rects = tp_region_rectangles(regions[pass], &count);
			for (size_t i = 0; i < count; i++) {
				const struct tp_box32 *r = &rects[i];
				int x1 = r->x1 < 0 ? 0 : r->x1;
				int y1 = r->y1 < 0 ? 0 : r->y1;
				int x2 = r->x2 > now.w ? now.w : r->x2;
				int y2 = r->y2 > now.h ? now.h : r->y2;
				if (x1 < x2 && y1 < y2) {
					struct tp_scene_box box = {
						now.x + x1, now.y + y1, x2 - x1, y2 - y1, true,
					};
					damage_box(node, &box);
				}
			}
		}
	}
	return true;
}

void tp_scene_buffer_set_source_box(struct tp_scene_node *node,
	const struct tp_frect *box) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (!box || box->w <= 0 || box->h <= 0) {
		bool had_box = node->src_box.w > 0 || node->src_box.h > 0;
		node->src_box = (struct tp_frect){0};
		if (had_box) {
			struct tp_scene_box bounds;
			if (tp_scene_node_bounds(node, &bounds))
				damage_box(node, &bounds);
		}
		return;
	}
	if (memcmp(&node->src_box, box, sizeof(*box)) == 0)
		return;
	node->src_box = *box;
	struct tp_scene_box bounds;
	if (tp_scene_node_bounds(node, &bounds))
		damage_box(node, &bounds);
}

void tp_scene_buffer_source_box(const struct tp_scene_node *node,
	struct tp_frect *out) {
	if (!out)
		return;
	if (!node || node->kind != TP_SNODE_BUFFER)
		*out = (struct tp_frect){0};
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
	bool had = tp_scene_node_bounds(node, &old);
	node->w = width;
	node->h = height;
	if (had)
		damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		damage_box(node, &now);
}

void tp_scene_rect_set_color(struct tp_scene_node *node, const float color[4]) {
	if (!node || node->kind != TP_SNODE_RECT || !color ||
		memcmp(node->color, color, sizeof(node->color)) == 0)
		return;
	memcpy(node->color, color, sizeof(node->color));
	struct tp_scene_box box;
	if (tp_scene_node_bounds(node, &box))
		damage_box(node, &box);
}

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

#ifndef TP_NATIVE_PRODUCTION
static bool point_accepts_surface(struct tp_hw_surface *surface, double sx,
	double sy) {
	if (!surface)
		return true;
	return tp_wlr_region_point(&surface->input_region, (int)sx,
		(int)sy);
}
#endif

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
#ifndef TP_NATIVE_PRODUCTION
		} else if (node->surface &&
			!point_accepts_surface(node->surface, sx, sy)) {
			return false;
#endif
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

#ifndef TP_NATIVE_PRODUCTION
static void sync_buffer_from_surface(struct tp_scene_node *buf,
	struct tp_hw_surface *surface) {
	struct tp_hw_buffer *buffer =
		surface && surface->buffer ? &surface->buffer->base : NULL;
	tp_scene_buffer_set_buffer(buf, buffer);
	if (surface) {
		struct tp_hw_fbox wb;
		wlr_surface_get_buffer_source_box(surface, &wb);
		struct tp_frect src_box = {.x = wb.x, .y = wb.y,
			.w = wb.width, .h = wb.height};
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
	struct tp_hw_surface *surface, int ox, int oy,
	struct tp_scene_node *(*attach)(struct tp_scene_node *,
		struct tp_scene_node *)) {
	if (!leaf || !surface || !attach)
		return false;
	struct wlr_subsurface *sub;
	tp_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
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
	tp_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, ox + sub->current.x,
				oy + sub->current.y, attach))
			return false;
	}
	return true;
}

static void bind_geometry_origin(const struct tp_surface_bind *bind, int *gx,
	int *gy) {
	*gx = bind->geom_x;
	*gy = bind->geom_y;
	if (bind->xdg) {
		*gx = -bind->xdg->geometry.x;
		*gy = -bind->xdg->geometry.y;
	}
}

/* An xdg popup's tree sits at its configured geometry. */
static void bind_place_popup(const struct tp_surface_bind *bind) {
	if (bind->xdg && bind->xdg->role == WLR_XDG_SURFACE_ROLE_POPUP &&
		bind->xdg->popup && bind->leaf->parent) {
		tp_scene_node_set_position(bind->leaf->parent,
			bind->xdg->popup->current.geometry.x,
			bind->xdg->popup->current.geometry.y, NULL, NULL);
	}
}

static void surface_bind_sync(struct tp_surface_bind *bind) {
	if (!bind || !bind->leaf || !bind->surface)
		return;
	struct tp_scene_node *leaf = bind->leaf;
	struct tp_scene_box old = {0};
	bool had = tp_scene_node_bounds(leaf, &old);

	struct tp_scene_node *child, *tmp;
	tp_list_for_each_safe(child, tmp, &leaf->interior, link)
		tp_scene_node_destroy(child);
	leaf->main = NULL;

	int gx, gy;
	bind_geometry_origin(bind, &gx, &gy);
	bind_place_popup(bind);

	/* Match wlroots scene_xdg_surface: the whole subsurface tree (below,
	 * main, above) sits at -geometry so the leaf origin is window geometry. */
	struct tp_hw_surface *surface = bind->surface;
	struct wlr_subsurface *sub;
	tp_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!emit_surface_buffers(leaf, sub->surface, gx + sub->current.x,
				gy + sub->current.y, tp_scene_surface_add_below))
			break;
	}

	struct tp_scene_node *main = buffer_new(NULL);
	if (main) {
		sync_buffer_from_surface(main, surface);
		tp_scene_surface_set_main(leaf, main, gx, gy);
	}

	tp_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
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

/* ---- E1: incremental commits ----
 * A commit that leaves the subsurface tree as it was (same surfaces, same
 * order, same offsets) updates only the committed surface's buffer node in
 * place and damages only the client's damage, as wlroots' scene surface
 * does. Anything else takes the full rebuild in surface_bind_sync. */

struct interior_match {
	struct tp_list *head;
	struct tp_list *pos;
	bool ok;
};

static void match_surface_tree(struct interior_match *m,
	struct tp_hw_surface *surface, int ox, int oy) {
	struct wlr_subsurface *sub;
	tp_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!m->ok)
			return;
		match_surface_tree(m, sub->surface, ox + sub->current.x,
			oy + sub->current.y);
	}
	if (!m->ok)
		return;
	m->pos = m->pos->next;
	struct tp_scene_node *node = tp_container_of(m->pos, node, link);
	if (m->pos == m->head || node->surface != surface || node->x != ox ||
		node->y != oy) {
		m->ok = false;
		return;
	}
	tp_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
		if (!m->ok)
			return;
		match_surface_tree(m, sub->surface, ox + sub->current.x,
			oy + sub->current.y);
	}
}

#ifndef TP_NATIVE_PRODUCTION
static void damage_surface_region(struct tp_scene_node *node,
	struct tp_hw_surface *surface) {
	if (!damager || !chain_enabled(node))
		return;
	struct tp_region damage = {0};
	if (!tp_wlr_region_surface_damage(&damage, surface))
		tp_region_init_rect(&damage, 0, 0, surface->current.width, surface->current.height);
	int ox = 0, oy = 0;
	layout_origin(node, &ox, &oy);
	ox += node->x;
	oy += node->y;
	size_t n;
	const struct tp_box32 *r = tp_region_rectangles(&damage, &n);
	for (size_t i = 0; i < n; i++)
		damager(node->server, ox + r[i].x1, oy + r[i].y1, r[i].x2 - r[i].x1,
			r[i].y2 - r[i].y1);
	tp_region_fini(&damage);
}
#endif

static bool surface_bind_update(struct tp_surface_bind *bind,
	struct tp_hw_surface *committed) {
	struct tp_scene_node *leaf = bind->leaf;
	if (!leaf || !committed || tp_list_empty(&leaf->interior))
		return false;
	int gx, gy;
	bind_geometry_origin(bind, &gx, &gy);
	struct interior_match m = {
		.head = &leaf->interior, .pos = &leaf->interior, .ok = true,
	};
	match_surface_tree(&m, bind->surface, gx, gy);
	if (!m.ok || m.pos->next != m.head)
		return false;

	bind_place_popup(bind);

	struct tp_scene_node *node;
	tp_list_for_each(node, &leaf->interior, link) {
		if (node->surface != committed)
			continue;
		struct tp_hw_buffer *buffer =
			committed->buffer ? &committed->buffer->base : NULL;
		int w = committed->current.width, h = committed->current.height;
		bool same_geometry = node->enabled == committed->mapped &&
			node->dst_w == w && node->dst_h == h && w > 0 && h > 0 &&
			node->transform == committed->current.transform &&
			(node->buffer != NULL) == (buffer != NULL);
		if (!same_geometry) {
			sync_buffer_from_surface(node, committed);
			node_sync_outputs(node);
			continue;
		}
		own_buffer(node, buffer);
		struct tp_hw_fbox wb;
		wlr_surface_get_buffer_source_box(committed, &wb);
		struct tp_frect src_box = {.x = wb.x, .y = wb.y,
			.w = wb.width, .h = wb.height};
#ifndef TP_NATIVE_PRODUCTION
		if (memcmp(&node->src_box, &src_box, sizeof(src_box)) == 0) {
			damage_surface_region(node, committed);
			continue;
		}
#endif
		node->src_box = src_box;
		struct tp_scene_box bounds;
		if (tp_scene_node_bounds(node, &bounds))
			damage_box(node, &bounds);
	}
	return true;
}

static void surface_watch_destroy(struct tp_surface_watch *watch) {
	if (!watch)
		return;
	tp_list_remove(&watch->commit.link);
	tp_list_remove(&watch->destroy.link);
	tp_list_remove(&watch->new_subsurface.link);
	tp_list_remove(&watch->map.link);
	tp_list_remove(&watch->unmap.link);
	tp_list_remove(&watch->link);
	free(watch);
}

static bool surface_bind_watch(struct tp_surface_bind *bind,
	struct tp_hw_surface *surface);

static void on_surface_watch_commit(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = tp_container_of(l, watch, commit);
	if (!surface_bind_update(watch->bind, watch->surface))
		surface_bind_sync(watch->bind);
}

static void on_surface_watch_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = tp_container_of(l, watch, destroy);
	struct tp_surface_bind *bind = watch->bind;
	struct tp_hw_surface *dead_surf = watch->surface;
	surface_watch_destroy(watch);
	/* Subsurface destroyed before parent commits: purge any interior buffer
	 * referencing dead_surf so hit-test/render cannot UAF it. */
	if (bind && bind->leaf && dead_surf && dead_surf != bind->surface) {
		struct tp_scene_node *child, *tmp;
		tp_list_for_each_safe(child, tmp, &bind->leaf->interior, link) {
			if (child->surface == dead_surf)
				tp_scene_node_destroy(child);
		}
	}
}

/* Map and unmap of any surface in the tree (a subsurface maps on its
 * parent's commit, after that commit's own event) rebuild the leaf. */
static void on_surface_watch_map(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = tp_container_of(l, watch, map);
	surface_bind_sync(watch->bind);
}

static void on_surface_watch_unmap(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surface_watch *watch = tp_container_of(l, watch, unmap);
	surface_bind_sync(watch->bind);
}

static void on_surface_watch_new_subsurface(struct tp_listener *l, void *data) {
	struct tp_surface_watch *watch = tp_container_of(l, watch, new_subsurface);
	struct wlr_subsurface *sub = data;
	if (!sub || !surface_bind_watch(watch->bind, sub->surface))
		return;
	surface_bind_sync(watch->bind);
}

static bool surface_bind_watch(struct tp_surface_bind *bind,
	struct tp_hw_surface *surface) {
	if (!bind || !surface)
		return false;
	struct tp_surface_watch *existing;
	tp_list_for_each(existing, &bind->watches, link) {
		if (existing->surface == surface)
			return true;
	}
	struct tp_surface_watch *watch = calloc(1, sizeof(*watch));
	if (!watch)
		return false;
	watch->bind = bind;
	watch->surface = surface;
	tp_list_init(&watch->link);
	watch->commit.notify = on_surface_watch_commit;
	tp_signal_add(&surface->events.commit, &watch->commit);
	watch->destroy.notify = on_surface_watch_destroy;
	tp_signal_add(&surface->events.destroy, &watch->destroy);
	watch->new_subsurface.notify = on_surface_watch_new_subsurface;
	tp_signal_add(&surface->events.new_subsurface, &watch->new_subsurface);
	watch->map.notify = on_surface_watch_map;
	tp_signal_add(&surface->events.map, &watch->map);
	watch->unmap.notify = on_surface_watch_unmap;
	tp_signal_add(&surface->events.unmap, &watch->unmap);
	tp_list_insert(bind->watches.prev, &watch->link);

	struct wlr_subsurface *sub;
	tp_list_for_each(sub, &surface->current.subsurfaces_below, current.link) {
		if (!surface_bind_watch(bind, sub->surface))
			return false;
	}
	tp_list_for_each(sub, &surface->current.subsurfaces_above, current.link) {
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
	tp_list_for_each_safe(watch, tmp, &bind->watches, link)
		surface_watch_destroy(watch);
	tp_list_remove(&bind->destroy.link);
	free(bind);
}

static void on_surface_bind_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surface_bind *bind = tp_container_of(l, bind, destroy);
	struct tp_scene_node *leaf = bind->leaf;
	surface_bind_detach(bind);
	if (leaf) {
		struct tp_scene_node *child, *tmp;
		tp_list_for_each_safe(child, tmp, &leaf->interior, link)
			tp_scene_node_destroy(child);
		leaf->main = NULL;
	}
}

static bool surface_bind_attach(struct tp_scene_node *surface,
	struct tp_hw_surface *tp_hw_surface, struct tp_hw_xdg_surface *xdg) {
	if (!surface || surface->kind != TP_SNODE_SURFACE || !tp_hw_surface)
		return false;
	if (surface->bind)
		surface_bind_detach(surface->bind);
	struct tp_surface_bind *bind = calloc(1, sizeof(*bind));
	if (!bind)
		return false;
	bind->leaf = surface;
	bind->surface = tp_hw_surface;
	bind->xdg = xdg;
	tp_list_init(&bind->watches);
	bind->destroy.notify = on_surface_bind_destroy;
	tp_signal_add(&tp_hw_surface->events.destroy, &bind->destroy);
	surface->bind = bind;
	if (!surface_bind_watch(bind, tp_hw_surface)) {
		surface_bind_detach(bind);
		return false;
	}
	surface_bind_sync(bind);
	return true;
}

bool tp_scene_surface_bind(struct tp_scene_node *surface,
	struct tp_hw_surface *tp_hw_surface) {
	return surface_bind_attach(surface, tp_hw_surface, NULL);
}

bool tp_scene_surface_bind_xdg(struct tp_scene_node *surface,
	struct tp_hw_xdg_surface *xdg) {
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
#endif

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

#ifndef TP_NATIVE_PRODUCTION
/* ---- Output membership and frame-done for tam-bound surfaces ------------ */

/* One track per tam-bound surface, found through the surface's addon set.
 * outs is the set of outputs the surface is visible on. With no visible
 * output the track is suspended: it keeps the entered outputs and scale
 * (as wlroots does for hidden scene surfaces) until it shows again. */
struct tp_surf_out {
	struct tp_list link; /* tp_surf_track.outs */
	struct tp_surf_track *track;
	struct tp_hw_output *output;
	struct tp_listener destroy;
};

struct tp_surf_track {
	struct tp_list link; /* surf_tracks */
	struct tp_hw_surface *surface;
	struct tp_hw_addon addon;
	struct tp_list outs;
	struct tp_hw_output *pacing_output; /* cached highest-refresh visible output */
	uint64_t mark; /* sync_epoch when last painted on the syncing output */
	bool suspended;
};

static struct tp_list surf_tracks = { .prev = &surf_tracks, .next = &surf_tracks };
static uint64_t sync_epoch;

static struct tp_surf_out *surf_track_find_out(const struct tp_surf_track *track,
	const struct tp_hw_output *output) {
	struct tp_surf_out *o;
	tp_list_for_each(o, &track->outs, link) {
		if (o->output == output)
			return o;
	}
	return NULL;
}

static void surf_out_destroy(struct tp_surf_out *o) {
	tp_list_remove(&o->destroy.link);
	tp_list_remove(&o->link);
	free(o);
}

static void surf_track_update_pacing(struct tp_surf_track *track) {
	if (track->suspended || tp_list_empty(&track->outs)) {
		track->pacing_output = NULL;
		return;
	}
	struct tp_hw_output *best = NULL;
	struct tp_surf_out *o;
	tp_list_for_each(o, &track->outs, link) {
		if (!best || o->output->refresh > best->refresh)
			best = o->output;
	}
	track->pacing_output = best;
}

static void surf_track_apply_scale(struct tp_surf_track *track) {
	surf_track_update_pacing(track);
	if (track->suspended || tp_list_empty(&track->outs))
		return;
	double scale = 1.0;
	struct tp_surf_out *o;
	tp_list_for_each(o, &track->outs, link) {
		if (o->output->scale > scale)
			scale = o->output->scale;
	}
	wlr_fractional_scale_v1_notify_scale(track->surface, scale);
	wlr_surface_set_preferred_buffer_scale(track->surface, (int32_t)ceil(scale));
}

/* After outs changed: leave entered outputs that are no longer visible,
 * enter the visible ones, and refresh the preferred scale. */
static void surf_track_apply_membership(struct tp_surf_track *track) {
	if (tp_list_empty(&track->outs)) {
		track->suspended = true;
		track->pacing_output = NULL;
		return;
	}
	track->suspended = false;
	struct wlr_surface_output *entered, *tmp;
	tp_list_for_each_safe(entered, tmp, &track->surface->current_outputs,
		link) {
		if (!surf_track_find_out(track, entered->output))
			wlr_surface_send_leave(track->surface, entered->output);
	}
	struct tp_surf_out *o;
	tp_list_for_each(o, &track->outs, link)
		wlr_surface_send_enter(track->surface, o->output);
	surf_track_apply_scale(track);
}

static void on_surf_out_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_surf_out *o = tp_container_of(l, o, destroy);
	struct tp_surf_track *track = o->track;
	surf_out_destroy(o);
	if (tp_list_empty(&track->outs)) {
		track->suspended = true;
		track->pacing_output = NULL;
	} else {
		surf_track_apply_scale(track);
	}
}

static bool surf_track_add_out(struct tp_surf_track *track,
	struct tp_hw_output *output) {
	if (surf_track_find_out(track, output))
		return false;
	struct tp_surf_out *o = calloc(1, sizeof(*o));
	if (!o)
		return false;
	o->track = track;
	o->output = output;
	o->destroy.notify = on_surf_out_destroy;
	tp_signal_add(&output->events.destroy, &o->destroy);
	tp_list_insert(track->outs.prev, &o->link);
	return true;
}

static void surf_track_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_surf_track *track = tp_container_of(addon, track, addon);
	struct tp_surf_out *o, *tmp;
	tp_list_for_each_safe(o, tmp, &track->outs, link)
		surf_out_destroy(o);
	tp_hw_addon_finish(&track->addon);
	tp_list_remove(&track->link);
	free(track);
}

static const struct tp_hw_addon_interface surf_track_addon_impl = {
	.name = "tp_surf_track",
	.destroy = surf_track_addon_destroy,
};

static struct tp_surf_track *surf_track_get(struct tp_hw_surface *surface,
	bool create) {
	if (!surface)
		return NULL;
	struct tp_hw_addon *addon = tp_hw_addon_find(&surface->addons, &surf_tracks,
		&surf_track_addon_impl);
	if (addon) {
		struct tp_surf_track *track = tp_container_of(addon, track, addon);
		return track;
	}
	if (!create)
		return NULL;
	struct tp_surf_track *track = calloc(1, sizeof(*track));
	if (!track)
		return NULL;
	track->surface = surface;
	track->suspended = true;
	tp_list_init(&track->outs);
	tp_hw_addon_init(&track->addon, &surface->addons, &surf_tracks,
		&surf_track_addon_impl);
	tp_list_insert(&surf_tracks, &track->link);
	return track;
}

static bool monitor_shows_box(const struct tp_server *server,
	const struct tp_hw_output *output, int x, int y, int w, int h) {
	const struct tp_monitor *m = output ? output->data : NULL;
	if (!m || m->output != output || m->server != server || m->disabled)
		return false;
	if (!tp_output_layout_get(server->output_layout, m->output))
		return false;
	const struct tp_rect *r = &m->area;
	return w > 0 && h > 0 && r->w > 0 && r->h > 0 && x < r->x + r->w &&
		x + w > r->x && y < r->y + r->h && y + h > r->y;
}

static void sync_buffer_outputs(struct tp_scene_node *leaf, int lx, int ly,
	struct tp_server *server) {
	struct tp_hw_surface *surf = tp_scene_node_surface(leaf);
	if (!surf || !server)
		return;
	struct tp_surf_track *track = surf_track_get(surf, true);
	if (!track)
		return;

	int w = 0, h = 0;
	bool shown = chain_enabled(leaf);
	if (shown)
		tp_scene_node_wh(leaf, &w, &h);
	struct tp_surf_out *o, *tmp;
	tp_list_for_each_safe(o, tmp, &track->outs, link) {
		if (!shown || !monitor_shows_box(server, o->output, lx, ly, w, h))
			surf_out_destroy(o);
	}
	if (shown) {
		struct tp_monitor *m;
		tp_list_for_each(m, &server->monitors, link) {
			if (monitor_shows_box(server, m->output, lx, ly, w, h))
				surf_track_add_out(track, m->output);
		}
	}
	surf_track_apply_membership(track);
}

static void sync_outputs_walk(struct tp_scene_node *node, int lx, int ly,
	struct tp_server *server) {
	if (!node || !server)
		return;
	lx += node->x;
	ly += node->y;
	if (node->kind == TP_SNODE_TREE) {
		struct tp_scene_node *child;
		tp_list_for_each(child, &node->children, link)
			sync_outputs_walk(child, lx, ly, server);
		return;
	}
	if (node->kind == TP_SNODE_SURFACE) {
		struct tp_scene_node *child;
		tp_list_for_each(child, &node->interior, link)
			sync_outputs_walk(child, lx, ly, server);
		return;
	}
	sync_buffer_outputs(node, lx, ly, server);
}

static void node_sync_outputs(struct tp_scene_node *node) {
	if (!node)
		return;
	struct tp_server *server = node->server;
	for (struct tp_scene_node *n = node; !server && n; n = n->parent)
		server = n->server;
	if (!server || !server->output_layout)
		return;
	/* Bounds are relative to this node; monitor areas are layout-absolute.
	 * Start from the parent origin the same way damage_box does. */
	int ox = 0, oy = 0;
	layout_origin(node, &ox, &oy);
	sync_outputs_walk(node, ox, oy, server);
}

void tp_scene_surface_outputs_abandon(struct tp_hw_output *output) {
	if (!output)
		return;
	struct tp_surf_track *track, *tmp;
	tp_list_for_each_safe(track, tmp, &surf_tracks, link) {
		/* Leave even when wlroots kept membership without our entry. */
		struct wlr_surface_output *entered;
		tp_list_for_each(entered, &track->surface->current_outputs, link) {
			if (entered->output == output) {
				wlr_surface_send_leave(track->surface, output);
				break;
			}
		}
		struct tp_surf_out *o = surf_track_find_out(track, output);
		if (!o)
			continue;
		surf_out_destroy(o);
		if (tp_list_empty(&track->outs))
			track->suspended = true;
		else
			surf_track_apply_scale(track);
	}
}

void tp_scene_surface_outputs_begin(struct tp_hw_output *output) {
	(void)output;
	sync_epoch++;
}

void tp_scene_surface_outputs_mark(struct tp_hw_output *output,
	struct tp_hw_surface *surface) {
	if (!output || !surface)
		return;
	struct tp_surf_track *track = surf_track_get(surface, true);
	if (!track || track->mark == sync_epoch)
		return;
	track->mark = sync_epoch;
	if (surf_track_add_out(track, output) || track->suspended)
		surf_track_apply_membership(track);
	else
		surf_track_apply_scale(track); /* scales may change elsewhere */
}

void tp_scene_surface_outputs_end(struct tp_hw_output *output) {
	if (!output)
		return;
	struct tp_surf_track *track;
	tp_list_for_each(track, &surf_tracks, link) {
		if (track->mark == sync_epoch)
			continue;
		struct tp_surf_out *o = surf_track_find_out(track, output);
		if (!o)
			continue;
		surf_out_destroy(o);
		surf_track_apply_membership(track);
	}
}

/* Frame callbacks are paced by the highest-refresh visible output (cached). */
static struct tp_hw_output *surf_track_pacing(const struct tp_surf_track *track) {
	return track->suspended ? NULL : track->pacing_output;
}

void tp_scene_nodes_send_frame_done(struct tp_hw_output *output,
	const struct timespec *when) {
	if (!output || !when)
		return;
	struct tp_surf_track *track;
	tp_list_for_each(track, &surf_tracks, link) {
		if (surf_track_pacing(track) == output)
			wlr_surface_send_frame_done(track->surface, when);
	}
}
#endif
