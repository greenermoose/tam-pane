/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCENE_H
#define TAM_PANE_SCENE_H

#include "tam-pane/region.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_monitor;
struct tp_scene_node;
struct tp_server;
struct tp_hw_buffer;

#include "tam-pane/geom.h"
#include "tam-pane/swapchain.h"

/* P6 0.7.44: sole scene present and node path. Each monitor owns one damage
 * ring and paints the compositor's layer-anchored nodes through wlr_renderer.
 * Covers client gamma controls, night light, freeze snapshots, and transforms. */

#define TP_DAMAGE_RING_SLOTS 8

/* A slot forgets its buffer when the buffer is destroyed, so a new buffer
 * at a reused address never inherits stale age damage (B27). */
struct tp_damage_slot {
	struct tp_hw_buffer *buffer;
	struct tp_region damage;
	struct tp_listener buffer_destroy;
	bool used;
};

struct tp_damage_ring {
	struct tp_region current;
	int width, height;
	struct tp_damage_slot slots[TP_DAMAGE_RING_SLOTS];
};

void tp_damage_ring_init(struct tp_damage_ring *ring);
void tp_damage_ring_finish(struct tp_damage_ring *ring);
void tp_damage_ring_set_size(struct tp_damage_ring *ring, int width,
	int height);
void tp_damage_ring_add(struct tp_damage_ring *ring,
	const struct tp_region *damage);
void tp_damage_ring_add_box(struct tp_damage_ring *ring,
	const struct tp_rect *box);
void tp_damage_ring_add_whole(struct tp_damage_ring *ring);
/* Union current with the slot for buffer into *damage, then rotate. */
void tp_damage_ring_rotate(struct tp_damage_ring *ring,
	struct tp_hw_buffer *buffer, struct tp_region *damage);

enum tp_scene_node_kind {
	TP_SCENE_NODE_RECT = 1,
	TP_SCENE_NODE_BUFFER = 2,
};

/* Synthetic node for the pure render-list builder (no wlroots types). */
struct tp_scene_synth {
	enum tp_scene_node_kind kind;
	bool enabled;
	int x, y, w, h; /* layout coordinates */
	float color[4];
	float opacity;
};

struct tp_scene_draw {
	enum tp_scene_node_kind kind;
	int x, y, w, h; /* clipped layout coordinates */
	float color[4];
	float opacity;
	size_t src_index;
};

struct tp_scene_list {
	struct tp_scene_draw *items;
	size_t len;
	size_t cap;
};

void tp_scene_list_init(struct tp_scene_list *list);
void tp_scene_list_finish(struct tp_scene_list *list);
void tp_scene_list_reset(struct tp_scene_list *list);
/* Append clipped draw items for enabled synth nodes intersecting the
 * output box. Order is bottom-to-top (paint forward). Grows capacity. */
bool tp_scene_list_build(struct tp_scene_list *list,
	const struct tp_scene_synth *nodes, size_t nnodes,
	const struct tp_rect *output_box);

/* Logical→buffer helpers matching wlroots 0.20 scene math. */
int tp_scene_scale_length(int length, int offset, float scale);
void tp_scene_scale_box(struct tp_rect *box, float scale);
void tp_scene_trans_size(int buf_width, int buf_height,
	enum tp_hw_output_transform transform, int *trans_width, int *trans_height);
void tp_scene_logical_viewport(struct tp_rect *out, int so_x, int so_y,
	int buf_width, int buf_height, float scale,
	enum tp_hw_output_transform transform);
void tp_scene_output_local_to_buffer(struct tp_rect *box, float scale,
	enum tp_hw_output_transform transform, int trans_width, int trans_height);
void tp_scene_layout_to_buffer_box(struct tp_rect *box, int so_x, int so_y,
	float scale, enum tp_hw_output_transform transform, int trans_width,
	int trans_height);

/* Validate TAM_PANE_SCENE (unset/""/"tam" -> tam; "wlr" rejected). */
bool tp_scene_env_valid(bool *out_use_tam);

/* True when TAM_PANE_SCENE selects the tam present path. */
bool tp_scene_env_use_tam(void);

/* Present one output. True means committed or intentionally skipped. */
bool tp_scene_commit_output(struct tp_monitor *m);

/* Paint the monitor's scene into a custom swapchain buffer (freeze /
 * capture snapshot). Does not rotate the on-screen damage ring. Returns
 * a locked buffer or NULL. software_cursors paints the cursor overlay. */
struct tp_hw_buffer *tp_scene_render_to_swapchain(struct tp_monitor *m,
	struct tp_swapchain *swapchain, bool software_cursors);

/* Paint a scene subtree into a configured swapchain (window capture).
 * Leaf positions are relative to root's layout origin. Returns a locked
 * buffer or NULL. */
struct tp_hw_buffer *tp_scene_render_tree_to_swapchain(struct tp_server *server,
	struct tp_scene_node *root, struct tp_swapchain *swapchain);

/* The monitor's embedded output swapchain, created lazily. */
struct tp_swapchain *tp_scene_output_swapchain(struct tp_monitor *m);

/* The monitor's sole scene damage ring, created lazily. */
struct tp_damage_ring *tp_scene_output_damage_ring(struct tp_monitor *m);
/* Drop present-state listeners for a monitor whose output is dying (B12). */
void tp_scene_output_abandon(struct tp_monitor *m);
/* Damage the whole output and schedule a frame. */
void tp_scene_damage_output(struct tp_monitor *m);
/* Layout-space damage for compositor-owned nodes. */
void tp_scene_damage_cursor_box(struct tp_hw_output *, const struct tp_rect *);
void tp_scene_damage_layout_box(struct tp_server *server, int x, int y,
	int w, int h);

#endif
