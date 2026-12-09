/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"

static void test_scale_length_fractional(void) {
	/* Fractional scale edge alignment: length at offset 1 with scale 1.25. */
	CHECK(tp_scene_scale_length(10, 0, 1.25f) == 13);
	CHECK(tp_scene_scale_length(10, 1, 1.25f) ==
		(int)(round(11 * 1.25) - round(1 * 1.25)));
}

static void test_normal_layout_to_buffer(void) {
	struct tp_rect box = {.x = 10, .y = 20, .w = 40, .h = 30};
	tp_scene_layout_to_buffer_box(&box, 0, 0, 1.0f, WL_OUTPUT_TRANSFORM_NORMAL,
		100, 80);
	CHECK(box.x == 10 && box.y == 20);
	CHECK(box.w == 40 && box.h == 30);
}

static void test_viewport_normal_and_90(void) {
	struct tp_rect vp;
	tp_scene_logical_viewport(&vp, 100, 200, 1920, 1080, 1.0f,
		WL_OUTPUT_TRANSFORM_NORMAL);
	CHECK(vp.x == 100 && vp.y == 200);
	CHECK(vp.w == 1920 && vp.h == 1080);

	/* 90°: buffer 1920x1080 → trans 1080x1920 → logical same. */
	tp_scene_logical_viewport(&vp, 0, 0, 1920, 1080, 1.0f,
		WL_OUTPUT_TRANSFORM_90);
	CHECK(vp.w == 1080 && vp.h == 1920);
}

static void test_90_layout_to_buffer(void) {
	/* Output-local (0,0,10,20) under 90° into a 1920x1080 buffer:
	 * trans size 1080x1920; invert(90)=270 maps into buffer space. */
	int tw = 0, th = 0;
	tp_scene_trans_size(1920, 1080, WL_OUTPUT_TRANSFORM_90, &tw, &th);
	CHECK(tw == 1080 && th == 1920);

	struct tp_rect box = {.x = 0, .y = 0, .w = 10, .h = 20};
	tp_scene_output_local_to_buffer(&box, 1.0f, WL_OUTPUT_TRANSFORM_90, tw,
		th);
	/* After 270° inside 1080x1920: (0,0,10,20) → expect non-identity. */
	CHECK(box.w == 20 && box.h == 10);

	struct tp_rect identity = {.x = 5, .y = 7, .w = 3, .h = 4};
	struct tp_rect scaled = identity;
	tp_scene_layout_to_buffer_box(&scaled, 0, 0, 1.0f,
		WL_OUTPUT_TRANSFORM_NORMAL, 100, 100);
	CHECK(scaled.x == 5 && scaled.y == 7 && scaled.w == 3 &&
		scaled.h == 4);
}

static void test_180_layout_to_buffer(void) {
	int tw = 0, th = 0;
	tp_scene_trans_size(200, 100, WL_OUTPUT_TRANSFORM_180, &tw, &th);
	CHECK(tw == 200 && th == 100);

	struct tp_rect box = {.x = 10, .y = 20, .w = 30, .h = 40};
	tp_scene_output_local_to_buffer(&box, 1.0f, WL_OUTPUT_TRANSFORM_180, tw,
		th);
	/* 180° invert is 180°: (10,20,30,40) in 200x100 → (160,40,30,40). */
	CHECK(box.x == 160 && box.y == 40);
	CHECK(box.w == 30 && box.h == 40);
}

int main(void) {
	test_scale_length_fractional();
	test_normal_layout_to_buffer();
	test_viewport_normal_and_90();
	test_90_layout_to_buffer();
	test_180_layout_to_buffer();
	CHECK_DONE("test_scene_transform");
}
