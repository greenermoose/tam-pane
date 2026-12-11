/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "region_wlr.h"
#include <stdlib.h>
#include <wlr/types/wlr_compositor.h>

struct tp_wlr_region_view tp_wlr_region_view(const pixman_region32_t *src) {
	int n;
	const pixman_box32_t *boxes = pixman_region32_rectangles(src, &n);
	return (struct tp_wlr_region_view){boxes, (size_t)n};
}

bool tp_wlr_region_import(struct tp_region *dst, const pixman_region32_t *src) {
	struct tp_wlr_region_view view = tp_wlr_region_view(src);
	if (!view.count) {
		tp_region_clear(dst);
		return true;
	}
	if (view.count == 1) {
		struct tp_box32 b = tp_wlr_region_box(view, 0);
		tp_region_reset(dst, &b);
		return true;
	}
	if (view.count > SIZE_MAX / sizeof(struct tp_box32))
		return false;
	struct tp_region next = {.count = view.count, .capacity = view.count};
	next.boxes = malloc(view.count * sizeof(*next.boxes));
	if (!next.boxes)
		return false;
	for (size_t i = 0; i < view.count; i++)
		next.boxes[i] = tp_wlr_region_box(view, i);
	const pixman_box32_t *b = pixman_region32_extents(src);
	next.bounds = (struct tp_box32){b->x1, b->y1, b->x2, b->y2};
	tp_region_move(dst, &next);
	return true;
}

bool tp_wlr_region_point(const pixman_region32_t *src, int32_t x, int32_t y) {
	return pixman_region32_contains_point(src, x, y, NULL);
}

bool tp_wlr_region_covers(const pixman_region32_t *src, struct tp_box32 box) {
	return pixman_region32_contains_rectangle(src,
		&(pixman_box32_t){box.x1, box.y1, box.x2, box.y2}) == PIXMAN_REGION_IN;
}

bool tp_wlr_region_surface_damage(struct tp_region *dst, struct wlr_surface *surface) {
	pixman_region32_t damage;
	pixman_region32_init(&damage);
	wlr_surface_get_effective_damage(surface, &damage);
	bool ok = tp_wlr_region_import(dst, &damage);
	pixman_region32_fini(&damage);
	return ok;
}
