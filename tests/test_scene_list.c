/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"
#include <wlr/util/box.h>

static void test_clip_and_skip(void) {
	struct tp_scene_list list;
	tp_scene_list_init(&list);

	struct tp_scene_synth nodes[] = {
		{.kind = TP_SCENE_NODE_RECT,
			.enabled = true,
			.x = -10,
			.y = 0,
			.w = 30,
			.h = 20,
			.color = {1, 0, 0, 1},
			.opacity = 1.f},
		{.kind = TP_SCENE_NODE_RECT,
			.enabled = false,
			.x = 0,
			.y = 0,
			.w = 50,
			.h = 50,
			.color = {0, 1, 0, 1},
			.opacity = 1.f},
		{.kind = TP_SCENE_NODE_BUFFER,
			.enabled = true,
			.x = 200,
			.y = 200,
			.w = 10,
			.h = 10,
			.color = {0, 0, 1, 1},
			.opacity = 0.5f},
	};
	struct wlr_box out = {.x = 0, .y = 0, .width = 100, .height = 100};
	CHECK(tp_scene_list_build(&list, nodes, 3, &out));
	CHECK(list.len == 1);
	CHECK(list.items[0].kind == TP_SCENE_NODE_RECT);
	CHECK(list.items[0].x == 0 && list.items[0].y == 0);
	CHECK(list.items[0].w == 20 && list.items[0].h == 20);
	CHECK(list.items[0].src_index == 0);

	tp_scene_list_finish(&list);
}

static void test_stacking_order(void) {
	/* List order is bottom-to-top (wlroots rendering order). paint_entries
	 * must paint forward so later entries (overlay applets) stay on top
	 * (B18). */
	struct tp_scene_list list;
	tp_scene_list_init(&list);

	struct tp_scene_synth nodes[] = {
		{.kind = TP_SCENE_NODE_RECT,
			.enabled = true,
			.x = 0,
			.y = 0,
			.w = 10,
			.h = 10,
			.color = {1, 0, 0, 1},
			.opacity = 1.f},
		{.kind = TP_SCENE_NODE_RECT,
			.enabled = true,
			.x = 5,
			.y = 5,
			.w = 10,
			.h = 10,
			.color = {0, 1, 0, 1},
			.opacity = 1.f},
	};
	struct wlr_box out = {.x = 0, .y = 0, .width = 100, .height = 100};
	CHECK(tp_scene_list_build(&list, nodes, 2, &out));
	CHECK(list.len == 2);
	CHECK(list.items[0].src_index == 0);
	CHECK(list.items[1].src_index == 1);
	CHECK(list.items[1].color[1] == 1.f);

	tp_scene_list_finish(&list);
}

static void test_grow_capacity(void) {
	struct tp_scene_list list;
	tp_scene_list_init(&list);

	enum { N = 40 };
	struct tp_scene_synth nodes[N];
	for (int i = 0; i < N; i++) {
		nodes[i] = (struct tp_scene_synth){
			.kind = TP_SCENE_NODE_RECT,
			.enabled = true,
			.x = i,
			.y = 0,
			.w = 1,
			.h = 1,
			.color = {1, 1, 1, 1},
			.opacity = 1.f,
		};
	}
	struct wlr_box out = {.x = 0, .y = 0, .width = 100, .height = 10};
	CHECK(tp_scene_list_build(&list, nodes, N, &out));
	CHECK(list.len == N);
	CHECK(list.cap >= N);
	CHECK(list.items[N - 1].src_index == N - 1);

	/* Rebuild into the same list keeps capacity and resets length. */
	size_t cap = list.cap;
	CHECK(tp_scene_list_build(&list, nodes, 2, &out));
	CHECK(list.len == 2);
	CHECK(list.cap == cap);

	tp_scene_list_finish(&list);
}

int main(void) {
	test_clip_and_skip();
	test_stacking_order();
	test_grow_capacity();
	CHECK_DONE("test_scene_list");
}
