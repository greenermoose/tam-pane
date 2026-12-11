/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "region_wlr.h"
#include <limits.h>
#include <stdlib.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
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

/* Fall back to the enclosing box if exporting fragmented damage fails. */
static void export_damage(pixman_region32_t *dst, const struct tp_region *src) {
	size_t n;
	const struct tp_box32 *boxes = tp_region_rectangles(src, &n);
	pixman_box32_t stack[32];
	if (n > 1 && n <= INT_MAX && n <= SIZE_MAX / sizeof(*stack)) {
		pixman_box32_t *tmp = n <= 32 ? stack : malloc(n * sizeof(*tmp));
		if (tmp) {
			for (size_t i = 0; i < n; i++)
				tmp[i] = (pixman_box32_t){boxes[i].x1, boxes[i].y1, boxes[i].x2, boxes[i].y2};
			bool ok = pixman_region32_init_rects(dst, tmp, (int)n);
			if (tmp != stack)
				free(tmp);
			if (ok)
				return;
			pixman_region32_fini(dst);
		}
	}
	const struct tp_box32 *b = tp_region_extents(src);
	pixman_region32_init_with_extents(dst, &(pixman_box32_t){b->x1, b->y1, b->x2, b->y2});
}

void tp_wlr_region_set_damage(struct wlr_output_state *state, const struct tp_region *damage) {
	if (tp_region_empty(damage))
		return;
	pixman_region32_fini(&state->damage);
	export_damage(&state->damage, damage);
	state->committed |= WLR_OUTPUT_STATE_DAMAGE;
}

void tp_wlr_region_emit_damage(struct wlr_output *output, const struct tp_region *damage) {
	pixman_region32_t legacy;
	export_damage(&legacy, damage);
	struct wlr_output_event_damage ev = {.output = output, .damage = &legacy};
	wl_signal_emit_mutable(&output->events.damage, &ev);
	pixman_region32_fini(&legacy);
}

bool tp_wlr_region_surface_damage(struct tp_region *dst, struct wlr_surface *surface) {
	pixman_region32_t damage;
	pixman_region32_init(&damage);
	wlr_surface_get_effective_damage(surface, &damage);
	bool ok = tp_wlr_region_import(dst, &damage);
	pixman_region32_fini(&damage);
	return ok;
}

bool tp_wlr_texture_upload(struct wlr_texture *texture, struct wlr_buffer *buffer) {
	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, 0, 0, buffer->width, buffer->height);
	bool ok = wlr_texture_update_from_buffer(texture, buffer, &damage);
	pixman_region32_fini(&damage);
	return ok;
}
