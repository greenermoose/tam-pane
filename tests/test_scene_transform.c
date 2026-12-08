/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"
#include <wlr/util/box.h>
#include <wlr/util/transform.h>

static void test_scale_length_fractional(void) {
	/* Fractional scale edge alignment: length at offset 1 with scale 1.25. */
	CHECK(tp_scene_scale_length(10, 0, 1.25f) == 13);
	CHECK(tp_scene_scale_length(10, 1, 1.25f) ==
		(int)(round(11 * 1.25) - round(1 * 1.25)));
}

static void test_normal_layout_to_buffer(void) {
	struct wlr_box box = {.x = 10, .y = 20, .width = 40, .height = 30};
	tp_scene_layout_to_buffer_box(&box, 0, 0, 1.0f, WL_OUTPUT_TRANSFORM_NORMAL,
		100, 80);
	CHECK(box.x == 10 && box.y == 20);
	CHECK(box.width == 40 && box.height == 30);
}

static void test_viewport_normal_and_90(void) {
	struct wlr_box vp;
	tp_scene_logical_viewport(&vp, 100, 200, 1920, 1080, 1.0f,
		WL_OUTPUT_TRANSFORM_NORMAL);
	CHECK(vp.x == 100 && vp.y == 200);
	CHECK(vp.width == 1920 && vp.height == 1080);

	/* 90°: buffer 1920x1080 → trans 1080x1920 → logical same. */
	tp_scene_logical_viewport(&vp, 0, 0, 1920, 1080, 1.0f,
		WL_OUTPUT_TRANSFORM_90);
	CHECK(vp.width == 1080 && vp.height == 1920);
}

static void test_90_layout_to_buffer(void) {
	/* Output-local (0,0,10,20) under 90° into a 1920x1080 buffer:
	 * trans size 1080x1920; invert(90)=270 maps into buffer space. */
	int tw = 0, th = 0;
	tp_scene_trans_size(1920, 1080, WL_OUTPUT_TRANSFORM_90, &tw, &th);
	CHECK(tw == 1080 && th == 1920);

	struct wlr_box box = {.x = 0, .y = 0, .width = 10, .height = 20};
	tp_scene_output_local_to_buffer(&box, 1.0f, WL_OUTPUT_TRANSFORM_90, tw,
		th);
	/* After 270° inside 1080x1920: (0,0,10,20) → expect non-identity. */
	CHECK(box.width == 20 && box.height == 10);

	struct wlr_box identity = {.x = 5, .y = 7, .width = 3, .height = 4};
	struct wlr_box scaled = identity;
	tp_scene_layout_to_buffer_box(&scaled, 0, 0, 1.0f,
		WL_OUTPUT_TRANSFORM_NORMAL, 100, 100);
	CHECK(scaled.x == 5 && scaled.y == 7 && scaled.width == 3 &&
		scaled.height == 4);
}

static void test_180_layout_to_buffer(void) {
	int tw = 0, th = 0;
	tp_scene_trans_size(200, 100, WL_OUTPUT_TRANSFORM_180, &tw, &th);
	CHECK(tw == 200 && th == 100);

	struct wlr_box box = {.x = 10, .y = 20, .width = 30, .height = 40};
	tp_scene_output_local_to_buffer(&box, 1.0f, WL_OUTPUT_TRANSFORM_180, tw,
		th);
	/* 180° invert is 180°: (10,20,30,40) in 200x100 → (160,40,30,40). */
	CHECK(box.x == 160 && box.y == 40);
	CHECK(box.width == 30 && box.height == 40);
}

int main(void) {
	test_scale_length_fractional();
	test_normal_layout_to_buffer();
	test_viewport_normal_and_90();
	test_90_layout_to_buffer();
	test_180_layout_to_buffer();
	CHECK_DONE("test_scene_transform");
}
