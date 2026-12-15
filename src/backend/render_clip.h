/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_RENDER_CLIP_H
#define TP_RENDER_CLIP_H

#include "tam-pane/region.h"

/* Render clip shared by the EGL passes. Preserve the distinction
 * between no clip and an explicit empty clip. */
struct tp_render_clip {
	const struct tp_box32 *boxes;
	size_t count;
	bool enabled;
};

static inline struct tp_render_clip tp_render_clip_native(const struct tp_region *r) {
	struct tp_render_clip clip = {.enabled = r != NULL};
	if (r)
		clip.boxes = tp_region_rectangles(r, &clip.count);
	return clip;
}


static inline struct tp_box32 tp_render_clip_box(struct tp_render_clip clip, size_t i) {
	return clip.boxes[i];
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
