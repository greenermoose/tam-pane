/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCENE_NODE_H
#define TAM_PANE_SCENE_NODE_H

/* P6 0.7.44. A surface node is a leaf to its parent and a tree only to its
 * own implementation (arch/scene.md). This is the compositor's sole node
 * path: freeze, lock, chrome, and live clients;
 * wl_surface enter/leave, preferred scale, and frame-done (synced on
 * enable/move/bind, not only on first present); disable and stack reorder
 * damage the old union while the chain is still enabled; secondary-output
 * presentation copies share buffers with source_box + input map; GLES2
 * visuals visit anchored roots for client effects and live buffers carry
 * viewport source_box from wlr_surface_get_buffer_source_box.
 */

#include <stdbool.h>
#include <stddef.h>
#include <time.h>
#include "tam-pane/platform/native.h"
#include "tam-pane/geom.h"

struct tp_scene_node;
struct tp_server;
struct tp_wire_surface;
struct tp_hw_buffer;
struct tp_hw_output;
struct tp_hw_renderer;
struct tp_hw_surface;
struct tp_hw_texture;
struct tp_hw_xdg_surface;

/* Optional hit remap for presentation copies: rewrite surface-local
 * coordinates before the input-region test. Return false to miss. */
typedef bool (*tp_scene_point_accepts_fn)(struct tp_scene_node *node,
	double *sx, double *sy);

enum tp_snode_kind {
	TP_SNODE_TREE = 1,
	TP_SNODE_RECT,
	TP_SNODE_BUFFER,
	TP_SNODE_SURFACE,
};

/* Which list a layer-rooted node occupies. */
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
	struct tp_hw_surface *surface;
	struct tp_wire_surface *wire_surface;
	double sx, sy;
};

struct tp_scene_listener {
	struct tp_list link;
	void (*notify)(struct tp_scene_listener *listener, struct tp_scene_node *node);
};

typedef void (*tp_scene_leaf_fn)(struct tp_scene_node *leaf, int lx, int ly,
	void *user);
typedef void (*tp_scene_root_fn)(struct tp_scene_node *root, int lx, int ly,
	void *user);
typedef void (*tp_scene_damage_fn)(struct tp_server *server, int x, int y,
	int w, int h);

/* unset/""/"tam" -> tam; retired "wlr" and unknown values are rejected. */
bool tp_scene_nodes_env_valid(bool *out_use_tam);

void tp_scene_slots_init(struct tp_server *server);
void tp_scene_node_set_damager(tp_scene_damage_fn fn);

struct tp_scene_node *tp_scene_tree_create(struct tp_scene_node *parent);
struct tp_scene_node *tp_scene_tree_anchor(struct tp_server *server,
	int layer, enum tp_scene_anchor anchor);
struct tp_scene_node *tp_scene_rect_create(struct tp_scene_node *parent,
	int width, int height, const float color[4]);
struct tp_scene_node *tp_scene_buffer_create(struct tp_scene_node *parent,
	struct tp_hw_buffer *buffer);
struct tp_scene_node *tp_scene_buffer_anchor(struct tp_server *server,
	int layer, enum tp_scene_anchor anchor,
	struct tp_hw_buffer *buffer);

/* The surface is one child of parent. Its interior is not part of that count. */
struct tp_scene_node *tp_scene_surface_create(struct tp_scene_node *parent);
struct tp_scene_node *tp_scene_surface_add_below(struct tp_scene_node *surface,
	struct tp_scene_node *node);
struct tp_scene_node *tp_scene_surface_set_main(struct tp_scene_node *surface,
	struct tp_scene_node *node, int geom_x, int geom_y);
struct tp_scene_node *tp_scene_surface_add_above(struct tp_scene_node *surface,
	struct tp_scene_node *node);

/* Bind a live wlr_surface into an existing SURFACE leaf. On commit the leaf
 * rebuilds below/main/above interiors and damages the old and new unions. */
bool tp_scene_surface_bind(struct tp_scene_node *surface,
	struct tp_hw_surface *tp_hw_surface);
/* Like bind, and keeps the main buffer at (-geometry.x, -geometry.y). Popups
 * also move their parent tree to popup->current.geometry. */
bool tp_scene_surface_bind_xdg(struct tp_scene_node *surface,
	struct tp_hw_xdg_surface *xdg);
void tp_scene_surface_set_geometry(struct tp_scene_node *surface, int geom_x,
	int geom_y);

void tp_scene_node_destroy(struct tp_scene_node *node);
/* Exclude a node and its descendants from hit-testing only. */
void tp_scene_node_set_input_enabled(struct tp_scene_node *node, bool enabled);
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
/* Move a slotted root between layer anchors. */
bool tp_scene_node_reanchor(struct tp_scene_node *node, struct tp_server *server,
	int layer, enum tp_scene_anchor anchor);

void tp_scene_buffer_set_buffer(struct tp_scene_node *node,
	struct tp_hw_buffer *buffer);
void tp_scene_buffer_set_dest_size(struct tp_scene_node *node, int width,
	int height);
void tp_scene_buffer_set_transform(struct tp_scene_node *node,
	enum tp_hw_output_transform transform);
void tp_scene_buffer_set_opacity(struct tp_scene_node *node, float opacity);
void tp_scene_buffer_set_surface(struct tp_scene_node *node,
	struct tp_hw_surface *surface);
/* Apply a native surface to a buffer node on the display thread. The host
 * owns placement and ordering and must clear the node on surface destruction.
 * One primary node consumes SHM for each surface. Copies use its scene buffer. */
void tp_scene_buffer_set_wire_peer(struct tp_scene_node *, struct tp_wire_surface *);
bool tp_scene_buffer_apply_wire(struct tp_scene_node *node,
	struct tp_wire_surface *surface);
/* Crop the buffer when painting. width/height <= 0 clears the crop. */
void tp_scene_buffer_set_source_box(struct tp_scene_node *node,
	const struct tp_frect *box);
void tp_scene_buffer_source_box(const struct tp_scene_node *node,
	struct tp_frect *out);
/* Presentation copies: project destination hits into source coordinates. */
void tp_scene_buffer_set_point_accepts(struct tp_scene_node *node,
	tp_scene_point_accepts_fn fn);
void tp_scene_rect_set_size(struct tp_scene_node *node, int width, int height);
void tp_scene_rect_set_color(struct tp_scene_node *node, const float color[4]);

void tp_scene_node_add_destroy_listener(struct tp_scene_node *node,
	struct tp_scene_listener *listener);
void tp_scene_node_set_data(struct tp_scene_node *node, void *data);

enum tp_snode_kind tp_scene_node_kind(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_node_parent(const struct tp_scene_node *node);
void *tp_scene_node_data(const struct tp_scene_node *node);
bool tp_scene_node_enabled(const struct tp_scene_node *node);
int tp_scene_node_slot_layer(const struct tp_scene_node *node);
/* Position relative to the parent (or slot origin for a slotted root). */
void tp_scene_node_position(const struct tp_scene_node *node, int *x, int *y);
bool tp_scene_node_coords(const struct tp_scene_node *node, int *lx, int *ly);
bool tp_scene_node_bounds(const struct tp_scene_node *node,
	struct tp_scene_box *box);
/* Walk a tree's children or a surface's interior in paint order. Pass NULL
 * first, then the previous result. Keep the sibling list stable throughout. */
struct tp_scene_node *tp_scene_next_child(struct tp_scene_node *parent,
	struct tp_scene_node *previous);
size_t tp_scene_node_child_count(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_node_child_at(const struct tp_scene_node *node,
	size_t index);
size_t tp_scene_surface_interior_count(const struct tp_scene_node *node);
struct tp_scene_node *tp_scene_surface_interior_at(
	const struct tp_scene_node *node, size_t index);

void tp_scene_rect_color(const struct tp_scene_node *node, float out[4]);
void tp_scene_node_wh(const struct tp_scene_node *node, int *width, int *height);
struct tp_hw_buffer *tp_scene_node_buffer(const struct tp_scene_node *node);
/* Cached texture for a non-client TP_SNODE_BUFFER (0.7.58): avoids per-frame
 * SHM upload and heap-allocated deferred destroy churn. GPU-reset safe. */
struct tp_hw_texture *tp_scene_node_cached_texture(struct tp_scene_node *node,
	struct tp_hw_renderer *renderer);
struct tp_hw_surface *tp_scene_node_surface(const struct tp_scene_node *node);
struct tp_wire_surface *tp_scene_node_wire_surface(const struct tp_scene_node *node);
float tp_scene_node_opacity(const struct tp_scene_node *node);
enum tp_hw_output_transform tp_scene_node_transform(const struct tp_scene_node *node);

/* Bottom-to-top leaves under node. parent_x/y are the parent's layout
 * origin; node->x/y are added. Surface interiors expand; trees recurse. */
void tp_scene_visit_node(struct tp_scene_node *node, int parent_x, int parent_y,
	tp_scene_leaf_fn fn, void *user);
/* Bottom-to-top leaves of every node anchored to this layer. */
void tp_scene_visit_anchored(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_leaf_fn fn, void *user);
/* Bottom-to-top anchored roots (not flattened). Root lx/ly include the
 * slotted root's own position. */
void tp_scene_visit_anchored_roots(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, tp_scene_root_fn fn, void *user);
/* Top-down hit of those same nodes. */
bool tp_scene_anchored_at(struct tp_server *server, int layer,
	enum tp_scene_anchor anchor, double x, double y, struct tp_scene_hit *hit);

/* Top-down hit. A surface leaf expands its interior and does not expose it
 * as children of the parent. A bound buffer names its wlr_surface and honors
 * that surface's input region. */
bool tp_scene_node_at(struct tp_scene_node *node, double x, double y,
	struct tp_scene_hit *hit);

/* Sync output membership for the surfaces painted on one output this
 * frame: begin, mark each painted surface (duplicates are free), end.
 * Matches wlroots scene-surface enter/leave and preferred-scale policy.
 * Enable/move/bind also sync immediately so preferred scale arrives before
 * the client's first buffer (Chromium). O(surfaces), no allocation. */
void tp_scene_surface_outputs_begin(struct tp_hw_output *output);
void tp_scene_surface_outputs_mark(struct tp_hw_output *output,
	struct tp_hw_surface *surface);
void tp_scene_surface_outputs_end(struct tp_hw_output *output);
/* Before an output is destroyed: leave every tracked surface and drop
 * destroy listeners so nothing can enter it during teardown (B12). */
void tp_scene_surface_outputs_abandon(struct tp_hw_output *output);

/* Send wl_surface.frame done for tam-tracked surfaces whose pacing output
 * is this output (highest-refresh active member). */
void tp_scene_nodes_send_frame_done(struct tp_hw_output *output,
	const struct timespec *when);

#endif
