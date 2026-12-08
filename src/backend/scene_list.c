/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/box.h>

void tp_scene_list_init(struct tp_scene_list *list) {
	memset(list, 0, sizeof(*list));
}

void tp_scene_list_finish(struct tp_scene_list *list) {
	free(list->items);
	memset(list, 0, sizeof(*list));
}

void tp_scene_list_reset(struct tp_scene_list *list) {
	list->len = 0;
}

static bool ensure_cap(struct tp_scene_list *list, size_t need) {
	if (need <= list->cap)
		return true;
	size_t cap = list->cap ? list->cap : 8;
	while (cap < need) {
		if (cap > SIZE_MAX / 2)
			return false;
		cap *= 2;
	}
	struct tp_scene_draw *items =
		realloc(list->items, cap * sizeof(*items));
	if (!items)
		return false;
	list->items = items;
	list->cap = cap;
	return true;
}

static bool clip_box(int *x, int *y, int *w, int *h,
	const struct wlr_box *out) {
	struct wlr_box node = {.x = *x, .y = *y, .width = *w, .height = *h};
	struct wlr_box hit;
	if (!wlr_box_intersection(&hit, &node, out))
		return false;
	*x = hit.x;
	*y = hit.y;
	*w = hit.width;
	*h = hit.height;
	return *w > 0 && *h > 0;
}

bool tp_scene_list_build(struct tp_scene_list *list,
	const struct tp_scene_synth *nodes, size_t nnodes,
	const struct wlr_box *output_box) {
	if (!list || !output_box)
		return false;
	tp_scene_list_reset(list);
	if (!nodes || nnodes == 0)
		return true;

	for (size_t i = 0; i < nnodes; i++) {
		const struct tp_scene_synth *n = &nodes[i];
		if (!n->enabled || n->w <= 0 || n->h <= 0)
			continue;
		int x = n->x, y = n->y, w = n->w, h = n->h;
		if (!clip_box(&x, &y, &w, &h, output_box))
			continue;
		if (!ensure_cap(list, list->len + 1))
			return false;
		struct tp_scene_draw *d = &list->items[list->len++];
		*d = (struct tp_scene_draw){
			.kind = n->kind,
			.x = x,
			.y = y,
			.w = w,
			.h = h,
			.color = {n->color[0], n->color[1], n->color[2], n->color[3]},
			.opacity = n->opacity,
			.src_index = i,
		};
	}
	return true;
}
