/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/cursor.c via tp_cursor_ops. */
#include "check.h"
#include "tam-pane/cursor.h"
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/util/box.h>

struct fake {
	struct wlr_box layout_box;
	int closest_calls;
	double last_lx, last_ly;
};

static void fake_closest(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly) {
	struct fake *f = ctx;
	(void)layout;
	(void)reference;
	f->closest_calls++;
	f->last_lx = lx;
	f->last_ly = ly;
	if (lx < f->layout_box.x)
		lx = f->layout_box.x;
	if (ly < f->layout_box.y)
		ly = f->layout_box.y;
	if (lx > f->layout_box.x + f->layout_box.width)
		lx = f->layout_box.x + f->layout_box.width;
	if (ly > f->layout_box.y + f->layout_box.height)
		ly = f->layout_box.y + f->layout_box.height;
	*dest_lx = lx;
	*dest_ly = ly;
}

static bool fake_contains(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, int lx, int ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
	return true;
}

static void fake_output_coords(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, double *lx, double *ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
}

static void fake_get_box(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, struct wlr_box *dest_box) {
	struct fake *f = ctx;
	(void)layout;
	(void)reference;
	*dest_box = f->layout_box;
}

static struct wlr_output_cursor *fake_oc_create(void *ctx,
	struct wlr_output *output) {
	(void)ctx;
	(void)output;
	return (struct wlr_output_cursor *)0x1;
}

static bool fake_oc_set_buffer(void *ctx, struct wlr_output_cursor *cursor,
	struct wlr_buffer *buffer, int32_t hotspot_x, int32_t hotspot_y) {
	(void)ctx;
	(void)cursor;
	(void)buffer;
	(void)hotspot_x;
	(void)hotspot_y;
	return true;
}

static bool fake_oc_move(void *ctx, struct wlr_output_cursor *cursor,
	double x, double y) {
	(void)ctx;
	(void)cursor;
	(void)x;
	(void)y;
	return true;
}

static void fake_oc_destroy(void *ctx, struct wlr_output_cursor *cursor) {
	(void)ctx;
	(void)cursor;
}

static const struct tp_cursor_ops fake_ops = {
	.layout_closest_point = fake_closest,
	.layout_contains_point = fake_contains,
	.layout_output_coords = fake_output_coords,
	.layout_get_box = fake_get_box,
	.output_cursor_create = fake_oc_create,
	.output_cursor_set_buffer = fake_oc_set_buffer,
	.output_cursor_move = fake_oc_move,
	.output_cursor_destroy = fake_oc_destroy,
};

static void test_env_validation(void) {
	bool use_tam = true;

	unsetenv("TAM_PANE_CURSOR");
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "", 1);
	use_tam = false;
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "wlr", 1);
	use_tam = true;
	CHECK(tp_cursor_env_valid(&use_tam) && !use_tam);

	setenv("TAM_PANE_CURSOR", "tam", 1);
	use_tam = false;
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "bogus", 1);
	use_tam = true;
	CHECK(!tp_cursor_env_valid(&use_tam));

	setenv("TAM_PANE_CURSOR", "WLR", 1);
	CHECK(!tp_cursor_env_valid(NULL));

	unsetenv("TAM_PANE_CURSOR");
}

static void test_tam_move_without_layout(void) {
	struct fake f = {
		.layout_box = { .x = 0, .y = 0, .width = 1920, .height = 1080 },
	};
	setenv("TAM_PANE_CURSOR", "tam", 1);
	struct tp_cursor *cur = tp_cursor_create_with_ops(&fake_ops, &f);
	CHECK(cur != NULL);
	CHECK(cur->x == 0 && cur->y == 0);

	/* Without a layout, move applies deltas with no constrain call. */
	tp_cursor_move(cur, NULL, 50, -25);
	CHECK(cur->x == 50 && cur->y == -25);
	CHECK(f.closest_calls == 0);

	tp_cursor_move(cur, NULL, 10, 20);
	CHECK(cur->x == 60 && cur->y == -5);

	/* Warp without layout always succeeds. */
	CHECK(tp_cursor_warp(cur, NULL, 100, 200));
	CHECK(cur->x == 100 && cur->y == 200);

	/* Absolute without layout keeps current coords (empty box). */
	tp_cursor_warp_absolute(cur, NULL, 0.5, 0.25);
	CHECK(cur->x == 100 && cur->y == 200);

	/* Clear image is a no-op without outputs. */
	tp_cursor_set_buffer(cur, NULL, 0, 0, 1.0f);
	tp_cursor_set_surface(cur, NULL, 0, 0);

	tp_cursor_destroy(cur);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_bogus_env_rejected(void) {
	setenv("TAM_PANE_CURSOR", "nope", 1);
	CHECK(tp_cursor_create() == NULL);
	CHECK(tp_cursor_create_with_ops(&fake_ops, NULL) == NULL);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_null_ops_rejected(void) {
	setenv("TAM_PANE_CURSOR", "tam", 1);
	struct tp_cursor_ops bad = fake_ops;
	bad.layout_closest_point = NULL;
	CHECK(tp_cursor_create_with_ops(&bad, NULL) == NULL);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_wlr_path_create_destroy(void) {
	/* wlr_cursor_move/warp assert an attached layout; production always
	 * attaches one in tp_pointer_init. Unit-test only create/destroy.
	 * Default (unset) is tam since 0.7.17; explicit wlr stays accepted. */
	unsetenv("TAM_PANE_CURSOR");
	struct tp_cursor *cur = tp_cursor_create();
	CHECK(cur != NULL);
	tp_cursor_destroy(cur);

	setenv("TAM_PANE_CURSOR", "wlr", 1);
	cur = tp_cursor_create();
	CHECK(cur != NULL);
	tp_cursor_destroy(cur);
	unsetenv("TAM_PANE_CURSOR");
}

int main(void) {
	test_env_validation();
	test_tam_move_without_layout();
	test_bogus_env_rejected();
	test_null_ops_rejected();
	test_wlr_path_create_destroy();
	CHECK_DONE("test_cursor");
}
