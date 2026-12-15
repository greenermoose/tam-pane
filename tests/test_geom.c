/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/geom.h"
#include <math.h>

static bool rect_eq(struct tp_rect r, int32_t x, int32_t y, int32_t w,
	int32_t h) {
	return r.x == x && r.y == y && r.w == w && r.h == h;
}

static void test_empty(void) {
	struct tp_rect zero = {0, 0, 0, 10};
	struct tp_rect neg = {0, 0, 10, -1};
	struct tp_rect full = {0, 0, 10, 10};
	struct tp_frect fzero = {0, 0, 0, 1.5};
	CHECK(tp_rect_empty(NULL));
	CHECK(tp_rect_empty(&zero));
	CHECK(tp_rect_empty(&neg));
	CHECK(!tp_rect_empty(&full));
	CHECK(tp_frect_empty(NULL));
	CHECK(tp_frect_empty(&fzero));
}

static void test_intersection(void) {
	struct tp_rect a = {0, 0, 100, 80};
	struct tp_rect b = {50, 40, 100, 80};
	struct tp_rect far = {500, 500, 10, 10};
	struct tp_rect touching = {100, 0, 10, 10};
	struct tp_rect hit = {9, 9, 9, 9};
	CHECK(tp_rect_intersection(&hit, &a, &b));
	CHECK(rect_eq(hit, 50, 40, 50, 40));
	/* In-place (dest aliases an input) works the same way. */
	CHECK(tp_rect_intersection(&a, &a, &b));
	CHECK(rect_eq(a, 50, 40, 50, 40));
	CHECK(!tp_rect_intersection(&hit, &a, &far));
	CHECK(rect_eq(hit, 0, 0, 0, 0));
	CHECK(!tp_rect_intersection(&hit, &a, &touching));
	CHECK(!tp_rect_intersection(&hit, NULL, &b));
	CHECK(!tp_rect_intersection(&hit, &a, NULL));

	a = (struct tp_rect){INT32_MIN, INT32_MIN, 2, 2};
	b = (struct tp_rect){INT32_MAX - 2, INT32_MAX - 2, 2, 2};
	CHECK(!tp_rect_intersection(&hit, &a, &b));
	CHECK(rect_eq(hit, 0, 0, 0, 0));
	a = (struct tp_rect){INT32_MAX - 1, INT32_MAX - 1, 8, 8};
	b = (struct tp_rect){INT32_MAX, INT32_MAX, 2, 2};
	CHECK(tp_rect_intersection(&a, &a, &b));
	CHECK(rect_eq(a, INT32_MAX, INT32_MAX, 2, 2));
}

static void test_contains_and_closest(void) {
	struct tp_rect r = {10, 20, 100, 50};
	double dx = 0, dy = 0;
	CHECK(tp_rect_contains(r, 10, 20));
	CHECK(tp_rect_contains(r, 109.9, 69.9));
	CHECK(!tp_rect_contains(r, 110, 70));
	CHECK(!tp_rect_contains(r, 9.9, 20));

	tp_rect_closest_point(&r, 50, 40, &dx, &dy);
	CHECK(dx == 50 && dy == 40);
	tp_rect_closest_point(&r, -5, 0, &dx, &dy);
	CHECK(dx == 10 && dy == 20);
	tp_rect_closest_point(&r, 500, 500, &dx, &dy);
	CHECK(dx == 110 - 1 / 256.0 && dy == 70 - 1 / 256.0);

	r = (struct tp_rect){INT32_MAX, INT32_MAX, 2, 2};
	tp_rect_closest_point(&r, INFINITY, INFINITY, &dx, &dy);
	CHECK(dx == (double)INT32_MAX + 2 - 1 / 256.0 && dy == dx);

	struct tp_rect empty = {0, 0, 0, 0};
	tp_rect_closest_point(&empty, 1, 1, &dx, &dy);
	CHECK(isnan(dx) && isnan(dy));
	tp_rect_closest_point(NULL, 1, 1, &dx, &dy);
	CHECK(isnan(dx) && isnan(dy));
}

static void test_transform_values(void) {
	/* Expected results computed from the wlroots 0.20 formulas for
	 * src (10,20,40,30) inside a 200x100 area. */
	static const struct {
		enum tp_hw_output_transform tr;
		int32_t x, y, w, h;
	} cases[] = {
		{WL_OUTPUT_TRANSFORM_NORMAL, 10, 20, 40, 30},
		{WL_OUTPUT_TRANSFORM_90, 50, 10, 30, 40},
		{WL_OUTPUT_TRANSFORM_180, 150, 50, 40, 30},
		{WL_OUTPUT_TRANSFORM_270, 20, 150, 30, 40},
		{WL_OUTPUT_TRANSFORM_FLIPPED, 150, 20, 40, 30},
		{WL_OUTPUT_TRANSFORM_FLIPPED_90, 20, 10, 30, 40},
		{WL_OUTPUT_TRANSFORM_FLIPPED_180, 10, 50, 40, 30},
		{WL_OUTPUT_TRANSFORM_FLIPPED_270, 50, 150, 30, 40},
	};
	struct tp_rect src = {10, 20, 40, 30};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct tp_rect out = {0};
		tp_rect_transform(&out, &src, cases[i].tr, 200, 100);
		CHECK(rect_eq(out, cases[i].x, cases[i].y, cases[i].w,
			cases[i].h));
		/* Inverse transform maps the result back to src. */
		struct tp_rect back = {0};
		int tw = 0, th = 0;
		tp_transformed_size(200, 100, cases[i].tr, &tw, &th);
		tp_rect_transform(&back, &out,
			tp_transform_invert(cases[i].tr), tw, th);
		CHECK(rect_eq(back, 10, 20, 40, 30));
	}
	/* NULL box transforms as the empty box at the origin. */
	struct tp_rect out = {9, 9, 9, 9};
	tp_rect_transform(&out, NULL, WL_OUTPUT_TRANSFORM_180, 200, 100);
	CHECK(rect_eq(out, 200, 100, 0, 0));
}

static void test_frect_transform(void) {
	struct tp_frect src = {0.25, 0.5, 0.5, 0.25};
	struct tp_frect out = {0};
	tp_frect_transform(&out, &src, WL_OUTPUT_TRANSFORM_90, 1, 1);
	CHECK(out.x == 1 - 0.5 - 0.25 && out.y == 0.25 &&
		out.w == 0.25 && out.h == 0.5);
	tp_frect_transform(&out, &src, WL_OUTPUT_TRANSFORM_FLIPPED_270, 1, 1);
	CHECK(out.x == 1 - 0.5 - 0.25 && out.y == 1 - 0.25 - 0.5 &&
		out.w == 0.25 && out.h == 0.5);
}

static void test_transform_algebra(void) {
	CHECK(tp_transform_invert(WL_OUTPUT_TRANSFORM_NORMAL) ==
		WL_OUTPUT_TRANSFORM_NORMAL);
	CHECK(tp_transform_invert(WL_OUTPUT_TRANSFORM_90) ==
		WL_OUTPUT_TRANSFORM_270);
	CHECK(tp_transform_invert(WL_OUTPUT_TRANSFORM_270) ==
		WL_OUTPUT_TRANSFORM_90);
	CHECK(tp_transform_invert(WL_OUTPUT_TRANSFORM_180) ==
		WL_OUTPUT_TRANSFORM_180);
	for (int t = 0; t < 8; t++) {
		enum tp_hw_output_transform tr = (enum tp_hw_output_transform)t;
		CHECK(tp_transform_compose(tp_transform_invert(tr), tr) ==
			WL_OUTPUT_TRANSFORM_NORMAL);
		CHECK(tp_transform_compose(tr, tp_transform_invert(tr)) ==
			WL_OUTPUT_TRANSFORM_NORMAL);
	}
	CHECK(tp_transform_compose(WL_OUTPUT_TRANSFORM_90,
		WL_OUTPUT_TRANSFORM_90) == WL_OUTPUT_TRANSFORM_180);
	CHECK(tp_transform_compose(WL_OUTPUT_TRANSFORM_90,
		WL_OUTPUT_TRANSFORM_270) == WL_OUTPUT_TRANSFORM_NORMAL);

	int x = 3, y = 7;
	tp_transform_coords(WL_OUTPUT_TRANSFORM_90, &x, &y);
	CHECK(x == 7 && y == 3);
	x = 3;
	y = 7;
	tp_transform_coords(WL_OUTPUT_TRANSFORM_180, &x, &y);
	CHECK(x == 3 && y == 7);
	tp_transform_coords(WL_OUTPUT_TRANSFORM_FLIPPED_90, &x, &y);
	CHECK(x == 7 && y == 3);
	tp_transform_coords(WL_OUTPUT_TRANSFORM_FLIPPED_180, &x, &y);
	CHECK(x == 7 && y == 3);

	int tw = 0, th = 0;
	tp_transformed_size(1920, 1080, WL_OUTPUT_TRANSFORM_NORMAL, &tw, &th);
	CHECK(tw == 1920 && th == 1080);
	tp_transformed_size(1920, 1080, WL_OUTPUT_TRANSFORM_FLIPPED_90, &tw,
		&th);
	CHECK(tw == 1080 && th == 1920);
}

int main(void) {
	test_empty();
	test_intersection();
	test_contains_and_closest();
	test_transform_values();
	test_frect_transform();
	test_transform_algebra();
	CHECK_DONE("test_geom");
}
