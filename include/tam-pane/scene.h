/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SCENE_H
#define TAM_PANE_SCENE_H

#include <pixman.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tp_monitor;
struct wlr_buffer;
struct wlr_box;
struct wlr_scene_output_state_options;

/* P6 0.7.20: own scene present behind TAM_PANE_SCENE=wlr|tam (default tam).
 * The tam path owns a damage ring and paints the existing wlr_scene tree
 * through wlr_renderer; node construction stays on wlroots. Explicit
 * TAM_PANE_SCENE=wlr stays accepted until the later retirement. */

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
 * output box. Order is bottom-to-top (paint reverse). Grows capacity. */
bool tp_scene_list_build(struct tp_scene_list *list,
	const struct tp_scene_synth *nodes, size_t nnodes,
	const struct wlr_box *output_box);

/* Validate TAM_PANE_SCENE (unset/""/"tam" -> tam; "wlr" -> wlr). */
bool tp_scene_env_valid(bool *out_use_tam);

/* True when TAM_PANE_SCENE selects the tam present path. */
bool tp_scene_env_use_tam(void);

/* Present one output with the tam path. Returns true when the frame was
 * handled (committed or intentionally skipped). Returns false to ask the
 * caller to fall back to wlr_scene_output_commit. */
bool tp_scene_commit_output(struct tp_monitor *m,
	const struct wlr_scene_output_state_options *opts);

#endif
