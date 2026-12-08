/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCENE_H
#define TAM_PANE_SCENE_H

#include <pixman.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wayland-server-protocol.h>

struct tp_monitor;
struct tp_server;
struct wlr_buffer;
struct wlr_box;
struct wlr_scene_output_state_options;
struct wlr_swapchain;

/* P6 0.7.30: own scene present (TAM_PANE_SCENE=wlr retired). The tam path
 * owns a damage ring and paints through wlr_renderer. Node construction
 * stays on wlroots unless TAM_PANE_NODES=tam, which builds the freeze
 * layer, the lock background, and overlay chrome on our list. Covers
 * night-light output-state gamma, freeze snapshots, and non-normal
 * output transforms. */

#define TP_DAMAGE_RING_SLOTS 8

struct tp_damage_slot {
	const struct wlr_buffer *buffer;
	pixman_region32_t damage;
	bool used;
};

struct tp_damage_ring {
	pixman_region32_t current;
	int width, height;
	struct tp_damage_slot slots[TP_DAMAGE_RING_SLOTS];
};

void tp_damage_ring_init(struct tp_damage_ring *ring);
void tp_damage_ring_finish(struct tp_damage_ring *ring);
void tp_damage_ring_set_size(struct tp_damage_ring *ring, int width,
	int height);
void tp_damage_ring_add(struct tp_damage_ring *ring,
	const pixman_region32_t *damage);
void tp_damage_ring_add_box(struct tp_damage_ring *ring,
	const struct wlr_box *box);
void tp_damage_ring_add_whole(struct tp_damage_ring *ring);
/* Union current with the slot for buffer into *damage, then rotate. */
void tp_damage_ring_rotate(struct tp_damage_ring *ring,
	const struct wlr_buffer *buffer, pixman_region32_t *damage);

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
	const struct wlr_box *output_box);

/* Logical→buffer helpers matching wlroots 0.20 scene math. */
int tp_scene_scale_length(int length, int offset, float scale);
void tp_scene_scale_box(struct wlr_box *box, float scale);
void tp_scene_trans_size(int buf_width, int buf_height,
	enum wl_output_transform transform, int *trans_width, int *trans_height);
void tp_scene_logical_viewport(struct wlr_box *out, int so_x, int so_y,
	int buf_width, int buf_height, float scale,
	enum wl_output_transform transform);
void tp_scene_output_local_to_buffer(struct wlr_box *box, float scale,
	enum wl_output_transform transform, int trans_width, int trans_height);
void tp_scene_layout_to_buffer_box(struct wlr_box *box, int so_x, int so_y,
	float scale, enum wl_output_transform transform, int trans_width,
	int trans_height);

/* Validate TAM_PANE_SCENE (unset/""/"tam" -> tam; "wlr" rejected). */
bool tp_scene_env_valid(bool *out_use_tam);

/* True when TAM_PANE_SCENE selects the tam present path. */
bool tp_scene_env_use_tam(void);

/* Present one output with the tam path. Returns true when the frame was
 * handled (committed or intentionally skipped). Returns false on unused
 * opts (timer / opts->color_transform / opts->swapchain) or paint/commit
 * failure. Applies night-light via wlr_output_state_set_color_transform,
 * not opts->color_transform. */
bool tp_scene_commit_output(struct tp_monitor *m,
	const struct wlr_scene_output_state_options *opts);

/* Paint the monitor's scene into a custom swapchain buffer (freeze
 * snapshot). Does not rotate the on-screen damage ring. Includes
 * software cursors. Returns a locked buffer or NULL. */
struct wlr_buffer *tp_scene_render_to_swapchain(struct tp_monitor *m,
	struct wlr_swapchain *swapchain);

/* Layout-space damage for tam-owned nodes. Adds the box to the tam and
 * wlroots damage rings of every output it touches, and schedules a frame. */
void tp_scene_damage_layout_box(struct tp_server *server, int x, int y,
	int w, int h);

#endif
