/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/region.h"
#include <assert.h>
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { ROUNDS = 11, SAMPLES = 150000 };
enum workload { DAMAGE, OCCLUSION, FRAGMENTED };

static double now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e9 + ts.tv_nsec;
}

static int compare_seconds(const void *a, const void *b) {
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static double native(enum workload work, const struct tp_region *a,
	const struct tp_region *b, struct tp_region *out) {
	double start = now();
	for (int i = 0; i < SAMPLES; i++) {
		bool ok = work == DAMAGE ? tp_region_union(out, a, b) :
			work == FRAGMENTED ? tp_region_intersect(out, a, b) :
			tp_region_subtract(out, a, b);
		if (!ok)
			abort();
	}
	return (now() - start) / SAMPLES;
}

static double reference(enum workload work, pixman_region32_t *a,
	pixman_region32_t *b, pixman_region32_t *out) {
	double start = now();
	for (int i = 0; i < SAMPLES; i++) {
		bool ok = work == DAMAGE ? pixman_region32_union(out, a, b) :
			work == FRAGMENTED ? pixman_region32_intersect(out, a, b) :
			pixman_region32_subtract(out, a, b);
		if (!ok)
			abort();
	}
	return (now() - start) / SAMPLES;
}

static void run(enum workload work, const char *name) {
	struct tp_region a, b, out = {0};
	pixman_region32_t pa, pb, pout;
	tp_region_init_rect(&a, 0, 0, 20, 20);
	pixman_region32_init_rect(&pa, 0, 0, 20, 20);
	int x = work == DAMAGE ? 4 : 5, y = work == DAMAGE ? 0 : 5;
	tp_region_init_rect(&b, x, y, 20, 20);
	pixman_region32_init_rect(&pb, x, y, 20, 20);
	pixman_region32_init(&pout);
	if (work == FRAGMENTED) {
		for (int i = 0; i < 32; i++) {
			int col = (i % 8) * 30, row = (i / 8) * 30;
			assert(tp_region_union_rect(&a, &a, col, row, 20, 20));
			assert(tp_region_union_rect(&b, &b, col + 5, row + 5, 20, 20));
			assert(pixman_region32_union_rect(&pa, &pa, col, row, 20, 20));
			assert(pixman_region32_union_rect(&pb, &pb, col + 5, row + 5, 20, 20));
		}
	}
	native(work, &a, &b, &out);
	reference(work, &pa, &pb, &pout);
	size_t n;
	int pn;
	const struct tp_box32 *boxes = tp_region_rectangles(&out, &n);
	const pixman_box32_t *pboxes = pixman_region32_rectangles(&pout, &pn);
	assert(n == (size_t)pn);
	for (size_t i = 0; i < n; i++)
		assert(boxes[i].x1 == pboxes[i].x1 && boxes[i].x2 == pboxes[i].x2 &&
			boxes[i].y1 == pboxes[i].y1 && boxes[i].y2 == pboxes[i].y2);

	double t[ROUNDS], p[ROUNDS];
	for (int i = 0; i < ROUNDS; i++) {
		if (i % 2)
			p[i] = reference(work, &pa, &pb, &pout);
		t[i] = native(work, &a, &b, &out);
		if (!(i % 2))
			p[i] = reference(work, &pa, &pb, &pout);
	}
	qsort(t, ROUNDS, sizeof(*t), compare_seconds);
	qsort(p, ROUNDS, sizeof(*p), compare_seconds);
	printf("%s: tp_region %.1f [%.1f–%.1f], Pixman %.1f [%.1f–%.1f] ns/op (%d × %d)\n",
		name, t[ROUNDS/2], t[0], t[ROUNDS-1], p[ROUNDS/2], p[0], p[ROUNDS-1],
		ROUNDS, SAMPLES);
	tp_region_fini(&a);
	tp_region_fini(&b);
	tp_region_fini(&out);
	pixman_region32_fini(&pa);
	pixman_region32_fini(&pb);
	pixman_region32_fini(&pout);
}

int main(void) {
	run(DAMAGE, "Single-box damage union");
	run(OCCLUSION, "Scene occlusion subtraction");
	run(FRAGMENTED, "Fragmented clip intersection");
}
