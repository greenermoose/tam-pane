/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCENE_NODE_H
#define TAM_PANE_SCENE_NODE_H

/* P6 0.7.30. A surface node is a leaf to its parent and a tree only to its
 * own implementation (arch/scene.md). TAM_PANE_NODES selects who builds the
 * compositor-only subtrees: unset, "", and "wlr" keep wlroots; "tam" uses
 * this list for the freeze layer, the lock background, and overlay chrome.
 */

#include <stdbool.h>
#include <stddef.h>
#include <wayland-server-protocol.h>
#include <wayland-util.h>

struct tp_scene_node;
struct tp_server;
struct wlr_buffer;
struct wlr_scene_tree;

enum tp_snode_kind {
	TP_SNODE_TREE = 1,
	TP_SNODE_RECT,
	TP_SNODE_BUFFER,
	TP_SNODE_SURFACE,
};

/* Where a layer-rooted node sits relative to that layer's wlroots children. */
enum tp_scene_anchor {
	TP_SCENE_ANCHOR_BEFORE = 1,
	TP_SCENE_ANCHOR_AFTER,
};

struct tp_scene_box {
	int x, y, w, h;
	bool valid;
};

struct tp_scene_hit {
	struct tp_scene_node *node;
	double sx, sy;
};

struct tp_scene_listener {
	struct wl_list link;
	void (*notify)(struct tp_scene_listener *listener, struct tp_scene_node *node);
};

typedef void (*tp_scene_leaf_fn)(struct tp_scene_node *leaf, int lx, int ly,
	void *user);
typedef void (*tp_scene_damage_fn)(struct tp_server *server, int x, int y,
	int w, int h);

/* unset/""/"wlr" -> wlr; "tam" -> tam; anything else is rejected. */
bool tp_scene_nodes_env_valid(bool *out_use_tam);
bool tp_scene_nodes_use_tam(void);

void tp_scene_slots_init(struct tp_server *server);
void tp_scene_node_set_damager(tp_scene_damage_fn fn);

struct tp_scene_node *tp_scene_tree_create(struct tp_scene_node *parent);
struct tp_scene_node *tp_scene_tree_anchor(struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor);
struct tp_scene_node *tp_scene_rect_create(struct tp_scene_node *parent,
	int width, int height, const float color[4]);
struct tp_scene_node *tp_scene_buffer_create(struct tp_scene_node *parent,
	struct wlr_buffer *buffer);
struct tp_scene_node *tp_scene_buffer_anchor(struct tp_server *server,
	struct wlr_scene_tree *layer, enum tp_scene_anchor anchor,
	struct wlr_buffer *buffer);

/* The surface is one child of parent. Its interior is not part of that count. */
struct tp_scene_node *tp_scene_surface_create(struct tp_scene_node *parent);
struct tp_scene_node *tp_scene_surface_add_below(struct tp_scene_node *surface,
	struct tp_scene_node *node);
struct tp_scene_node *tp_scene_surface_set_main(struct tp_scene_node *surface,
	struct tp_scene_node *node, int geom_x, int geom_y);
struct tp_scene_node *tp_scene_surface_add_above(struct tp_scene_node *surface,
	struct tp_scene_node *node);

void tp_scene_node_destroy(struct tp_scene_node *node);
void tp_scene_node_set_enabled(struct tp_scene_node *node, bool enabled);
void tp_scene_node_set_position(struct tp_scene_node *node, int x, int y,
	struct tp_scene_box *old_box, struct tp_scene_box *new_box);
void tp_scene_node_place_above(struct tp_scene_node *node,
	struct tp_scene_node *sibling);
void tp_scene_node_place_below(struct tp_scene_node *node,
	struct tp_scene_node *sibling);
void tp_scene_node_raise_to_top(struct tp_scene_node *node);
void tp_scene_node_lower_to_bottom(struct tp_scene_node *node);
/* False when new_parent is node or a descendant. */
bool tp_scene_node_reparent(struct tp_scene_node *node,
	struct tp_scene_node *new_parent);

void tp_scene_buffer_set_buffer(struct tp_scene_node *node,
	struct wlr_buffer *buffer);
void tp_scene_buffer_set_dest_size(struct tp_scene_node *node, int width,
	int height);
void tp_scene_buffer_set_transform(struct tp_scene_node *node,
	enum wl_output_transform transform);

void tp_scene_node_add_destroy_listener(struct tp_scene_node *node,
	struct tp_scene_listener *listener);
void tp_scene_node_set_data(struct tp_scene_node *node, void *data);

enum tp_snode_kind tp_scene_node_kind(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_node_parent(const struct tp_scene_node *node);
void *tp_scene_node_data(const struct tp_scene_node *node);
bool tp_scene_node_coords(const struct tp_scene_node *node, int *lx, int *ly);
bool tp_scene_node_bounds(const struct tp_scene_node *node,
	struct tp_scene_box *box);
size_t tp_scene_node_child_count(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_node_child_at(const struct tp_scene_node *node,
	size_t index);
size_t tp_scene_surface_interior_count(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_surface_interior_at(
	const struct tp_scene_node *node, size_t index);

void tp_scene_rect_color(const struct tp_scene_node *node, float out[4]);
void tp_scene_node_wh(const struct tp_scene_node *node, int *width, int *height);
struct wlr_buffer *tp_scene_node_buffer(const struct tp_scene_node *node);
float tp_scene_node_opacity(const struct tp_scene_node *node);
enum wl_output_transform tp_scene_node_transform(const struct tp_scene_node *node);

/* Bottom-to-top leaves of every node anchored to this layer. */
void tp_scene_visit_anchored(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_leaf_fn fn, void *user);
/* Top-down hit of those same nodes. */
bool tp_scene_anchored_at(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, double x, double y, struct tp_scene_hit *hit);

/* Top-down hit. A surface leaf expands its interior and does not expose it
 * as children of the parent. */
bool tp_scene_node_at(struct tp_scene_node *node, double x, double y,
	struct tp_scene_hit *hit);

#endif
