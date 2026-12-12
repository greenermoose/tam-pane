/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_GEOM_H
#define TAM_PANE_GEOM_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-protocol.h>
#else
#include "tam-pane/platform/events.h"
#endif

/*
 * Rectangle and output-transform helpers (P6 0.7.50).
 *
 * Semantics mirror wlroots 0.20 util/box.c and util/transform.c
 * (see UPSTREAM.md): right and bottom edges are exclusive, a NULL
 * box counts as empty, and transforms act inside a (0,0,w,h) area.
 * Reimplemented here in tam-pane's own shape (.w/.h fields).
 */

/* An area in layout coordinates. Width and height are never negative. */
struct tp_rect {
	int32_t x, y, w, h;
};

/* A floating-point area; same edge rules as struct tp_rect. */
struct tp_frect {
	double x, y, w, h;
};

enum tp_dir {
	TP_DIR_LEFT,
	TP_DIR_RIGHT,
	TP_DIR_UP,
	TP_DIR_DOWN,
};

static inline bool tp_rect_contains(struct tp_rect r, double x, double y) {
	return x >= r.x && y >= r.y && x < (double)r.x + r.w &&
		   y < (double)r.y + r.h;
}

static inline struct tp_rect tp_rect_inset(struct tp_rect r, int32_t by) {
	if (r.w <= 1) {
		r.w = 1;
	} else if (by > 0 && by >= (r.w - 1) / 2) {
		r.x += (r.w - 1) / 2;
		r.w = 1;
	} else {
		r.x += by;
		r.w -= 2 * by;
	}
	if (r.h <= 1) {
		r.h = 1;
	} else if (by > 0 && by >= (r.h - 1) / 2) {
		r.y += (r.h - 1) / 2;
		r.h = 1;
	} else {
		r.y += by;
		r.h -= 2 * by;
	}
	return r;
}

/* NULL counts as empty, as does a zero or negative size. */
static inline bool tp_rect_empty(const struct tp_rect *r) {
	return r == NULL || r->w <= 0 || r->h <= 0;
}

static inline bool tp_frect_empty(const struct tp_frect *r) {
	return r == NULL || r->w <= 0 || r->h <= 0;
}

/*
 * Intersect two boxes into *dest. Empty dest (zeroed) and false when
 * either input is empty or the boxes do not overlap.
 */
static inline bool tp_rect_intersection(struct tp_rect *dest,
	const struct tp_rect *a, const struct tp_rect *b) {
	if (tp_rect_empty(a) || tp_rect_empty(b)) {
		*dest = (struct tp_rect){0};
		return false;
	}
	int32_t x1 = a->x > b->x ? a->x : b->x;
	int32_t y1 = a->y > b->y ? a->y : b->y;
	/* Endpoints can lie beyond INT32_MAX and disjoint inputs can be
	 * more than INT32_MAX apart. A positive overlap fits either size. */
	int64_t ax = (int64_t)a->x + a->w, bx = (int64_t)b->x + b->w;
	int64_t ay = (int64_t)a->y + a->h, by = (int64_t)b->y + b->h;
	int64_t x2 = ax < bx ? ax : bx, y2 = ay < by ? ay : by;
	if (x2 <= x1 || y2 <= y1) {
		*dest = (struct tp_rect){0};
		return false;
	}
	*dest = (struct tp_rect){x1, y1, (int32_t)(x2 - x1), (int32_t)(y2 - y1)};
	return true;
}

/*
 * Closest point inside the box. Edges are exclusive, so the result
 * stays 1/256 inside the right and bottom edges. Empty box: NAN.
 */
static inline void tp_rect_closest_point(const struct tp_rect *r, double x,
	double y, double *dest_x, double *dest_y) {
	if (tp_rect_empty(r)) {
		*dest_x = NAN;
		*dest_y = NAN;
		return;
	}
	if (x < r->x) {
		*dest_x = r->x;
	} else if (x > (double)r->x + r->w - 1 / 256.0) {
		*dest_x = (double)r->x + r->w - 1 / 256.0;
	} else {
		*dest_x = x;
	}
	if (y < r->y) {
		*dest_y = r->y;
	} else if (y > (double)r->y + r->h - 1 / 256.0) {
		*dest_y = (double)r->y + r->h - 1 / 256.0;
	} else {
		*dest_y = y;
	}
}

/* Transform that undoes tr. */
static inline enum tp_hw_output_transform
tp_transform_invert(enum tp_hw_output_transform tr) {
	if ((tr & WL_OUTPUT_TRANSFORM_90) &&
			!(tr & WL_OUTPUT_TRANSFORM_FLIPPED)) {
		tr ^= WL_OUTPUT_TRANSFORM_180;
	}
	return tr;
}

/* Transform equivalent to applying tr_a then tr_b. */
static inline enum tp_hw_output_transform tp_transform_compose(
	enum tp_hw_output_transform tr_a, enum tp_hw_output_transform tr_b) {
	uint32_t flipped = (tr_a ^ tr_b) & WL_OUTPUT_TRANSFORM_FLIPPED;
	uint32_t rotation_mask =
		WL_OUTPUT_TRANSFORM_90 | WL_OUTPUT_TRANSFORM_180;
	uint32_t rotated;
	if (tr_b & WL_OUTPUT_TRANSFORM_FLIPPED) {
		/* Rotation then flip = flip then reverse rotation. */
		rotated = (tr_b - tr_a) & rotation_mask;
	} else {
		rotated = (tr_a + tr_b) & rotation_mask;
	}
	return flipped | rotated;
}

/* Swap coordinates under quarter turns (90/270 and flipped forms). */
static inline void tp_transform_coords(enum tp_hw_output_transform tr, int *x,
	int *y) {
	if (tr & WL_OUTPUT_TRANSFORM_90) {
		int tmp = *x;
		*x = *y;
		*y = tmp;
	}
}

/* Size of a w by h buffer after transform tr. */
static inline void tp_transformed_size(int width, int height,
	enum tp_hw_output_transform tr, int *out_w, int *out_h) {
	if (tr % 2 == 0) {
		*out_w = width;
		*out_h = height;
	} else {
		*out_w = height;
		*out_h = width;
	}
}

/* Transform a box inside a (0,0,width,height) area. NULL box is empty. */
static inline void tp_rect_transform(struct tp_rect *dest,
	const struct tp_rect *box, enum tp_hw_output_transform transform,
	int width, int height) {
	struct tp_rect src = {0};
	if (box != NULL) {
		src = *box;
	}
	if (transform % 2 == 0) {
		dest->w = src.w;
		dest->h = src.h;
	} else {
		dest->w = src.h;
		dest->h = src.w;
	}
	dest->x = 0;
	dest->y = 0;
	switch (transform) {
	case WL_OUTPUT_TRANSFORM_NORMAL:
		dest->x = src.x;
		dest->y = src.y;
		break;
	case WL_OUTPUT_TRANSFORM_90:
		dest->x = height - src.y - src.h;
		dest->y = src.x;
		break;
	case WL_OUTPUT_TRANSFORM_180:
		dest->x = width - src.x - src.w;
		dest->y = height - src.y - src.h;
		break;
	case WL_OUTPUT_TRANSFORM_270:
		dest->x = src.y;
		dest->y = width - src.x - src.w;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED:
		dest->x = width - src.x - src.w;
		dest->y = src.y;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_90:
		dest->x = src.y;
		dest->y = src.x;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_180:
		dest->x = src.x;
		dest->y = height - src.y - src.h;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_270:
		dest->x = height - src.y - src.h;
		dest->y = width - src.x - src.w;
		break;
	}
}

/* Floating-point form of tp_rect_transform. */
static inline void tp_frect_transform(struct tp_frect *dest,
	const struct tp_frect *box, enum tp_hw_output_transform transform,
	double width, double height) {
	struct tp_frect src = {0};
	if (box != NULL) {
		src = *box;
	}
	if (transform % 2 == 0) {
		dest->w = src.w;
		dest->h = src.h;
	} else {
		dest->w = src.h;
		dest->h = src.w;
	}
	dest->x = 0;
	dest->y = 0;
	switch (transform) {
	case WL_OUTPUT_TRANSFORM_NORMAL:
		dest->x = src.x;
		dest->y = src.y;
		break;
	case WL_OUTPUT_TRANSFORM_90:
		dest->x = height - src.y - src.h;
		dest->y = src.x;
		break;
	case WL_OUTPUT_TRANSFORM_180:
		dest->x = width - src.x - src.w;
		dest->y = height - src.y - src.h;
		break;
	case WL_OUTPUT_TRANSFORM_270:
		dest->x = src.y;
		dest->y = width - src.x - src.w;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED:
		dest->x = width - src.x - src.w;
		dest->y = src.y;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_90:
		dest->x = src.y;
		dest->y = src.x;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_180:
		dest->x = src.x;
		dest->y = height - src.y - src.h;
		break;
	case WL_OUTPUT_TRANSFORM_FLIPPED_270:
		dest->x = height - src.y - src.h;
		dest->y = width - src.x - src.w;
		break;
	}
}

#endif
