/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_REGION_WLR_H
#define TP_REGION_WLR_H

#include "tam-pane/region.h"
#include <pixman.h>

struct wlr_surface;
struct wlr_texture;
struct wlr_buffer;
struct wlr_output;
struct wlr_output_state;

struct tp_wlr_region_view {
	const pixman_box32_t *boxes;
	size_t count;
};

struct tp_wlr_region_view tp_wlr_region_view(const pixman_region32_t *src);
static inline struct tp_box32 tp_wlr_region_box(struct tp_wlr_region_view view, size_t i) {
	const pixman_box32_t *b = &view.boxes[i];
	return (struct tp_box32){b->x1, b->y1, b->x2, b->y2};
}
bool tp_wlr_region_import(struct tp_region *dst, const pixman_region32_t *src);
bool tp_wlr_region_point(const pixman_region32_t *src, int32_t x, int32_t y);
bool tp_wlr_region_covers(const pixman_region32_t *src, struct tp_box32 box);
void tp_wlr_region_set_damage(struct wlr_output_state *state, const struct tp_region *damage);
void tp_wlr_region_emit_damage(struct wlr_output *output, const struct tp_region *damage);

bool tp_wlr_texture_upload(struct wlr_texture *, struct wlr_buffer *);
bool tp_wlr_region_surface_damage(struct tp_region *dst, struct wlr_surface *surface);

/* Render callbacks can read either a native or a borrowed ABI clip.
 * Preserve the distinction between no clip and an explicit empty clip. */
struct tp_render_clip {
	const struct tp_box32 *boxes;
	struct tp_wlr_region_view legacy;
	size_t count;
	bool enabled;
};

static inline struct tp_render_clip tp_render_clip_native(const struct tp_region *r) {
	struct tp_render_clip clip = {.enabled = r != NULL};
	if (r)
		clip.boxes = tp_region_rectangles(r, &clip.count);
	return clip;
}

static inline struct tp_render_clip tp_render_clip_wlr(const pixman_region32_t *r) {
	struct tp_render_clip clip = {.enabled = r != NULL};
	if (r) {
		clip.legacy = tp_wlr_region_view(r);
		clip.count = clip.legacy.count;
	}
	return clip;
}

static inline struct tp_box32 tp_render_clip_box(struct tp_render_clip clip, size_t i) {
	return clip.boxes ? clip.boxes[i] : tp_wlr_region_box(clip.legacy, i);
}

static inline bool tp_clip_box(struct tp_box32 *box, struct tp_box32 bounds) {
	if (box->x1 < bounds.x1)
		box->x1 = bounds.x1;
	if (box->y1 < bounds.y1)
		box->y1 = bounds.y1;
	if (box->x2 > bounds.x2)
		box->x2 = bounds.x2;
	if (box->y2 > bounds.y2)
		box->y2 = bounds.y2;
	return box->x1 < box->x2 && box->y1 < box->y2;
}

#endif
