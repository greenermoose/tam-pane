/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/region.h"
#include <assert.h>
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>

#define SIDE 24

static bool fail_alloc;
void *__real_realloc(void *ptr, size_t size);
void *__real_malloc(size_t size);
void *__wrap_realloc(void *ptr, size_t size) {
	return fail_alloc ? NULL : __real_realloc(ptr, size);
}
void *__wrap_malloc(size_t size) {
	return fail_alloc ? NULL : __real_malloc(size);
}

static uint32_t rng = 4123;
static unsigned random_below(unsigned limit) {
	rng = rng * UINT32_C(1664525) + UINT32_C(1013904223);
	return (rng >> 12) % limit;
}

static void equal(const struct tp_region *region, pixman_region32_t *pix) {
	size_t count;
	const struct tp_box32 *boxes = tp_region_rectangles(region, &count);
	int n;
	const pixman_box32_t *ref = pixman_region32_rectangles(pix, &n);
	assert(count == (size_t)n);
	for (size_t i = 0; i < count; i++)
		assert(boxes[i].x1 == ref[i].x1 && boxes[i].x2 == ref[i].x2 &&
			boxes[i].y1 == ref[i].y1 && boxes[i].y2 == ref[i].y2);
	if (count) {
		const struct tp_box32 *bounds = tp_region_extents(region);
		const pixman_box32_t *ext = pixman_region32_extents(pix);
		assert(bounds->x1 == ext->x1 && bounds->x2 == ext->x2 &&
			bounds->y1 == ext->y1 && bounds->y2 == ext->y2);
	}
}

static void trial(unsigned iteration) {
	bool bitmap[2][SIDE][SIDE] = {0};
	struct tp_region r[3] = {0};
	pixman_region32_t p[3];
	for (int i = 0; i < 3; i++)
		pixman_region32_init(&p[i]);
	for (unsigned j = 0; j < 2; j++) {
		for (unsigned k = 0; k < 24; k++) {
			unsigned x = random_below(16), y = random_below(16);
			unsigned w = random_below(9), h = random_below(9);
			bool add = random_below(3) != 0;
			if (add) {
				assert(tp_region_union_rect(&r[j], &r[j], (int)x - 12, (int)y - 12, w, h));
				assert(pixman_region32_union_rect(&p[j], &p[j], (int)x - 12, (int)y - 12, w, h));
			} else {
				struct tp_region cut;
				pixman_region32_t ref;
				tp_region_init_rect(&cut, (int)x - 12, (int)y - 12, w, h);
				pixman_region32_init_rect(&ref, (int)x - 12, (int)y - 12, w, h);
				assert(tp_region_subtract(&r[j], &r[j], &cut));
				assert(pixman_region32_subtract(&p[j], &p[j], &ref));
				pixman_region32_fini(&ref);
				tp_region_fini(&cut);
			}
			for (unsigned yy = y; yy < y + h; yy++)
				for (unsigned xx = x; xx < x + w; xx++)
					bitmap[j][yy][xx] = add;
			equal(&r[j], &p[j]);
		}
	}
	unsigned dst = iteration / 3 % 3, op = iteration % 3;
	if (op == 0) {
		assert(tp_region_union(&r[dst], &r[0], &r[1]));
		assert(pixman_region32_union(&p[dst], &p[0], &p[1]));
	} else if (op == 1) {
		assert(tp_region_intersect(&r[dst], &r[0], &r[1]));
		assert(pixman_region32_intersect(&p[dst], &p[0], &p[1]));
	} else {
		assert(tp_region_subtract(&r[dst], &r[0], &r[1]));
		assert(pixman_region32_subtract(&p[dst], &p[0], &p[1]));
	}
	equal(&r[dst], &p[dst]);
	for (int y = 0; y < SIDE; y++) {
		for (int x = 0; x < SIDE; x++) {
			bool a = bitmap[0][y][x], b = bitmap[1][y][x];
			bool want = op == 0 ? a || b : a && (op == 1 ? b : !b);
			assert(tp_region_contains_point(&r[dst], x - 12, y - 12) == want);
		}
	}
	for (int i = 0; i < 20; i++) {
		int x = (int)random_below(SIDE) - 12, y = (int)random_below(SIDE) - 12;
		int w = 1 + (int)random_below(12), h = 1 + (int)random_below(12);
		struct tp_box32 box = {x, y, x + w, y + h};
		assert((int)tp_region_contains_rectangle(&r[dst], &box) ==
			(int)pixman_region32_contains_rectangle(&p[dst], &(pixman_box32_t){x, y, x+w, y+h}));
	}
	for (int i = 0; i < 3; i++) {
		tp_region_fini(&r[i]);
		pixman_region32_fini(&p[i]);
	}
}

/* Tall and wide stripes force repeated bands, gaps, and growth past
 * stack scratch while both inputs and the previous result remain live. */
static void fragmented(unsigned dst) {
	struct tp_region r[3] = {0};
	pixman_region32_t p[3];
	for (int i = 0; i < 3; i++)
		pixman_region32_init(&p[i]);
	for (int i = 0; i < 14; i++) {
		int pos = i * 10 - 70;
		int w = 1 + (int)random_below(9), h = 1 + (int)random_below(9);
		int x = (int)random_below(20) - 80, y = (int)random_below(20) - 80;
		assert(tp_region_union_rect(&r[0], &r[0], pos, y, w, 140));
		assert(tp_region_union_rect(&r[1], &r[1], x, pos, 140, h));
		assert(pixman_region32_union_rect(&p[0], &p[0], pos, y, w, 140));
		assert(pixman_region32_union_rect(&p[1], &p[1], x, pos, 140, h));
	}
	fail_alloc = true;
	assert(!tp_region_intersect(&r[dst], &r[0], &r[1]));
	fail_alloc = false;
	equal(&r[dst], &p[dst]);
	assert(tp_region_intersect(&r[dst], &r[0], &r[1]));
	assert(pixman_region32_intersect(&p[dst], &p[0], &p[1]));
	equal(&r[dst], &p[dst]);
	for (int i = 0; i < 3; i++) {
		tp_region_fini(&r[i]);
		pixman_region32_fini(&p[i]);
	}
}

int main(void) {
	for (unsigned i = 0; i < 2000; i++)
		trial(i);
	for (unsigned i = 0; i < 300; i++)
		fragmented(i % 3);

	struct tp_region edge, cut, out = {0};
	tp_region_init_rect(&edge, INT32_MIN, INT32_MAX - 5, UINT32_MAX, 25);
	tp_region_init_rect(&cut, INT32_MAX - 2, INT32_MAX - 3, 10, 10);
	assert(tp_region_subtract(&out, &edge, &cut));
	assert(tp_region_n_rects(&out) == 2);
	assert(tp_region_contains_point(&out, INT32_MIN, INT32_MAX - 1));
	assert(!tp_region_contains_point(&out, INT32_MAX - 1, INT32_MAX - 1));
	assert(!tp_region_contains_point(&out, 0, INT32_MAX));
	tp_region_move(&edge, &out);
	assert(tp_region_empty(&out) && tp_region_n_rects(&edge) == 2);
	tp_region_fini(&edge);
	tp_region_fini(&cut);
	tp_region_fini(&out);

	struct tp_region a, b;
	tp_region_init_rect(&a, 0, 0, 10, 10);
	tp_region_init_rect(&b, 2, 2, 2, 2);
	fail_alloc = true;
	assert(!tp_region_subtract(&a, &a, &b));
	assert(tp_region_n_rects(&a) == 1 && tp_region_contains_point(&a, 2, 2));
	fail_alloc = false;
	for (int i = 0; i < 40; i++)
		assert(tp_region_union_rect(&b, &b, 14 + 2*i, 2, 1, 1));
	fail_alloc = true;
	assert(!tp_region_union(&a, &a, &b));
	assert(tp_region_n_rects(&a) == 1 && tp_region_contains_point(&a, 2, 2));
	fail_alloc = false;
	tp_region_fini(&a);
	tp_region_fini(&b);
	puts("region: 2000 bitmap and 300 fragmented Pixman trials, extremes and allocation failures passed");
}
