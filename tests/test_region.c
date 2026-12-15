/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tp_region against saved expected results (D308 step 3): a bitmap
 * model maintained beside every operation, canonical-decomposition
 * checks, and a golden FNV-1a hash over every rectangle list seen,
 * captured when pixman_region32 was the live cross-check. */
#include "tam-pane/region.h"
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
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

/* Saved golden hash (see file comment). */
static uint64_t golden_hash = UINT64_C(1469598103934665603);
static void hash_word(uint32_t w) {
	for (int i = 0; i < 4; i++) {
		golden_hash ^= (w >> (8 * i)) & 0xff;
		golden_hash *= UINT64_C(1099511628211);
	}
}

static uint32_t rng = 4123;
static unsigned random_below(unsigned limit) {
	rng = rng * UINT32_C(1664525) + UINT32_C(1013904223);
	return (rng >> 12) % limit;
}

/* Verify canonical form (sorted, non-overlapping, extents consistent)
 * and, when bitmap is given, that the rectangles cover exactly the
 * set cells of the SIDE x SIDE model offset by -12. Always feeds the
 * golden hash in the same order the pixman cross-check used. */
static void verify_region(const struct tp_region *region,
						  const bool cells[][SIDE], int layer) {
	(void)layer;
	size_t count;
	const struct tp_box32 *boxes = tp_region_rectangles(region, &count);
	hash_word((uint32_t)count + UINT32_C(0x9e3779b9));
	for (size_t i = 0; i < count; i++) {
		hash_word((uint32_t)boxes[i].x1), hash_word((uint32_t)boxes[i].y1),
			hash_word((uint32_t)boxes[i].x2), hash_word((uint32_t)boxes[i].y2);
		assert(boxes[i].x1 < boxes[i].x2 && boxes[i].y1 < boxes[i].y2);
		if (i) {
			const struct tp_box32 *p = &boxes[i - 1], *b = &boxes[i];
			assert(p->y1 < b->y1 || (p->y1 == b->y1 && p->x1 < b->x1));
		}
		for (size_t j = i + 1; j < count; j++) {
			const struct tp_box32 *a = &boxes[i], *b = &boxes[j];
			assert(a->x2 <= b->x1 || b->x2 <= a->x1 ||
				   a->y2 <= b->y1 || b->y2 <= a->y1);
		}
	}
	if (count) {
		const struct tp_box32 *bounds = tp_region_extents(region);
		struct tp_box32 box = boxes[0];
		for (size_t i = 1; i < count; i++) {
			if (boxes[i].x1 < box.x1) box.x1 = boxes[i].x1;
			if (boxes[i].y1 < box.y1) box.y1 = boxes[i].y1;
			if (boxes[i].x2 > box.x2) box.x2 = boxes[i].x2;
			if (boxes[i].y2 > box.y2) box.y2 = boxes[i].y2;
		}
		assert(bounds->x1 == box.x1 && bounds->x2 == box.x2 &&
			   bounds->y1 == box.y1 && bounds->y2 == box.y2);
	}
	if (!cells)
		return;
	static bool covered[SIDE][SIDE];
	for (int y = 0; y < SIDE; y++)
		for (int x = 0; x < SIDE; x++)
			covered[y][x] = false;
	for (size_t i = 0; i < count; i++) {
		for (int y = boxes[i].y1; y < boxes[i].y2; y++)
			for (int x = boxes[i].x1; x < boxes[i].x2; x++) {
				assert(x + 12 >= 0 && x + 12 < SIDE && y + 12 >= 0 && y + 12 < SIDE);
				assert(cells[y + 12][x + 12]);
				assert(!covered[y + 12][x + 12]);
				covered[y + 12][x + 12] = true;
			}
	}
	for (int y = 0; y < SIDE; y++)
		for (int x = 0; x < SIDE; x++)
			assert(covered[y][x] == cells[y][x]);
}

static enum tp_region_overlap expected_overlap(const bool cells[][SIDE],
											   int layer, const struct tp_box32 *box) {
	(void)layer;
	bool any_in = false, any_out = false;
	for (int y = box->y1; y < box->y2; y++)
		for (int x = box->x1; x < box->x2; x++) {
			bool set = x + 12 >= 0 && x + 12 < SIDE && y + 12 >= 0 &&
					   y + 12 < SIDE && cells[y + 12][x + 12];
			if (set)
				any_in = true;
			else
				any_out = true;
		}
	if (!any_in)
		return TP_REGION_OUT;
	return any_out ? TP_REGION_PART : TP_REGION_IN;
}

static void trial(unsigned iteration) {
	bool bitmap[2][SIDE][SIDE] = {0};
	struct tp_region r[3] = {0};
	for (unsigned j = 0; j < 2; j++) {
		for (unsigned k = 0; k < 24; k++) {
			unsigned x = random_below(16), y = random_below(16);
			unsigned w = random_below(9), h = random_below(9);
			bool add = random_below(3) != 0;
			if (add) {
				assert(tp_region_union_rect(&r[j], &r[j], (int)x - 12, (int)y - 12, w, h));
			} else {
				struct tp_region cut;
				tp_region_init_rect(&cut, (int)x - 12, (int)y - 12, w, h);
				assert(tp_region_subtract(&r[j], &r[j], &cut));
				tp_region_fini(&cut);
			}
			for (unsigned yy = y; yy < y + h; yy++)
				for (unsigned xx = x; xx < x + w; xx++)
					bitmap[j][yy][xx] = add;
			verify_region(&r[j], (const bool (*)[SIDE])bitmap[j], (int)j);
		}
	}
	unsigned dst = iteration / 3 % 3, op = iteration % 3;
	if (op == 0) {
		assert(tp_region_union(&r[dst], &r[0], &r[1]));
	} else if (op == 1) {
		assert(tp_region_intersect(&r[dst], &r[0], &r[1]));
	} else {
		assert(tp_region_subtract(&r[dst], &r[0], &r[1]));
	}
	bool dst_bitmap[2][SIDE][SIDE] = {0};
	for (int y = 0; y < SIDE; y++)
		for (int x = 0; x < SIDE; x++) {
			bool a = bitmap[0][y][x], b = bitmap[1][y][x];
			dst_bitmap[0][y][x] = op == 0 ? a || b : a && (op == 1 ? b : !b);
		}
	/* dst may alias r[0] or r[1]; the combined model is layer 0 here. */
	verify_region(&r[dst], (const bool (*)[SIDE])dst_bitmap[0], 0);
	for (int y = 0; y < SIDE; y++) {
		for (int x = 0; x < SIDE; x++) {
			assert(tp_region_contains_point(&r[dst], x - 12, y - 12) ==
				   dst_bitmap[0][y][x]);
		}
	}
	for (int i = 0; i < 20; i++) {
		int x = (int)random_below(SIDE) - 12, y = (int)random_below(SIDE) - 12;
		int w = 1 + (int)random_below(12), h = 1 + (int)random_below(12);
		struct tp_box32 box = {x, y, x + w, y + h};
		assert(tp_region_contains_rectangle(&r[dst], &box) ==
			   expected_overlap((const bool (*)[SIDE])dst_bitmap[0], 0, &box));
	}
	for (int i = 0; i < 3; i++)
		tp_region_fini(&r[i]);
}

/* Tall and wide stripes force repeated bands, gaps, and growth past
 * stack scratch while both inputs and the previous result remain live. */
static void fragmented(unsigned dst) {
	struct tp_region r[3] = {0};
	/* Track stripe spans so the expected intersection cells are
	 * computable without a reference implementation. */
	int vx[14], vw[14], vy[14], hx[14], hy[14], hh[14];
	for (int i = 0; i < 14; i++) {
		int pos = i * 10 - 70;
		int w = 1 + (int)random_below(9), h = 1 + (int)random_below(9);
		int x = (int)random_below(20) - 80, y = (int)random_below(20) - 80;
		vx[i] = pos; vw[i] = w; vy[i] = y; hx[i] = x; hy[i] = pos; hh[i] = h;
		assert(tp_region_union_rect(&r[0], &r[0], pos, y, w, 140));
		assert(tp_region_union_rect(&r[1], &r[1], x, pos, 140, h));
	}
	fail_alloc = true;
	assert(!tp_region_intersect(&r[dst], &r[0], &r[1]));
	fail_alloc = false;
	verify_region(&r[dst], NULL, 0);
	assert(tp_region_intersect(&r[dst], &r[0], &r[1]));
	verify_region(&r[dst], NULL, 0);
	/* Every rectangle must lie inside one vertical and one horizontal
	 * stripe, and every stripe-crossing cell must be covered. */
	size_t count;
	const struct tp_box32 *boxes = tp_region_rectangles(&r[dst], &count);
	for (size_t i = 0; i < count; i++) {
		bool in_v = false, in_h = false;
		for (int s = 0; s < 14; s++) {
			if (boxes[i].x1 >= vx[s] && boxes[i].x2 <= vx[s] + vw[s])
				in_v = true;
			if (boxes[i].y1 >= hy[s] && boxes[i].y2 <= hy[s] + hh[s])
				in_h = true;
		}
		assert(in_v && in_h);
	}
	for (int a = 0; a < 14; a++)
		for (int b = 0; b < 14; b++) {
			bool want = hy[b] >= vy[a] && hy[b] < vy[a] + 140 &&
						vx[a] >= hx[b] && vx[a] < hx[b] + 140;
			assert(tp_region_contains_point(&r[dst], vx[a], hy[b]) == want);
		}
	for (int i = 0; i < 3; i++)
		tp_region_fini(&r[i]);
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

	/* Saved golden hash captured from the pixman-cross-checked run
	 * (2000 trials + 300 fragmented, every verify_region call). */
	if (golden_hash != UINT64_C(0xbc483707b2835be2)) {
		fprintf(stderr, "region golden hash mismatch: got 0x%016llx\n",
				(unsigned long long)golden_hash);
		return 1;
	}
	puts("region: 2000 bitmap and 300 fragmented saved-answer trials, extremes and allocation failures passed");
}
