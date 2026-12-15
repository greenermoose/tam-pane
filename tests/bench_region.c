/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/region.h"
#include <assert.h>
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

static void run(enum workload work, const char *name) {
	struct tp_region a, b, out = {0};
	tp_region_init_rect(&a, 0, 0, 20, 20);
	int x = work == DAMAGE ? 4 : 5, y = work == DAMAGE ? 0 : 5;
	tp_region_init_rect(&b, x, y, 20, 20);
	if (work == FRAGMENTED) {
		for (int i = 0; i < 32; i++) {
			int col = (i % 8) * 30, row = (i / 8) * 30;
			assert(tp_region_union_rect(&a, &a, col, row, 20, 20));
			assert(tp_region_union_rect(&b, &b, col + 5, row + 5, 20, 20));
		}
	}
	double t[ROUNDS];
	for (int i = 0; i < ROUNDS; i++)
		t[i] = native(work, &a, &b, &out);
	qsort(t, ROUNDS, sizeof(*t), compare_seconds);
	printf("%s: tp_region %.1f [%.1f–%.1f] ns/op (%d × %d)\n",
		name, t[ROUNDS/2], t[0], t[ROUNDS-1],
		ROUNDS, SAMPLES);
	tp_region_fini(&a);
	tp_region_fini(&b);
	tp_region_fini(&out);
}

int main(void) {
	run(DAMAGE, "Single-box damage union");
	run(OCCLUSION, "Scene occlusion subtraction");
	run(FRAGMENTED, "Fragmented clip intersection");
}
