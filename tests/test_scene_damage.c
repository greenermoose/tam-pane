/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/box.h>

static void test_add_box_and_whole(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 100, 50);

	CHECK(pixman_region32_not_empty(&ring.current));
	pixman_box32_t *ext = pixman_region32_extents(&ring.current);
	CHECK(ext->x1 == 0 && ext->y1 == 0 && ext->x2 == 100 && ext->y2 == 50);

	pixman_region32_clear(&ring.current);
	struct wlr_box box = {.x = 10, .y = 5, .width = 20, .height = 15};
	tp_damage_ring_add_box(&ring, &box);
	ext = pixman_region32_extents(&ring.current);
	CHECK(ext->x1 == 10 && ext->y1 == 5 && ext->x2 == 30 && ext->y2 == 20);

	tp_damage_ring_add_whole(&ring);
	ext = pixman_region32_extents(&ring.current);
	CHECK(ext->x1 == 0 && ext->y1 == 0 && ext->x2 == 100 && ext->y2 == 50);

	tp_damage_ring_finish(&ring);
}

static void test_rotate_across_slots(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 64, 64);
	pixman_region32_clear(&ring.current);

	struct wlr_buffer buf_a = {0}, buf_b = {0};
	pixman_region32_t dmg;
	pixman_region32_init(&dmg);

	struct wlr_box box = {.x = 0, .y = 0, .width = 8, .height = 8};
	tp_damage_ring_add_box(&ring, &box);
	tp_damage_ring_rotate(&ring, &buf_a, &dmg);
	CHECK(pixman_region32_not_empty(&dmg));
	CHECK(!pixman_region32_not_empty(&ring.current));

	/* Second buffer sees prior damage plus any new damage. */
	tp_damage_ring_add_box(&ring,
		&(struct wlr_box){.x = 16, .y = 16, .width = 4, .height = 4});
	tp_damage_ring_rotate(&ring, &buf_b, &dmg);
	CHECK(pixman_region32_not_empty(&dmg));

	/* Reusing buf_a collects damage accumulated while it was away. */
	tp_damage_ring_add_box(&ring,
		&(struct wlr_box){.x = 40, .y = 40, .width = 2, .height = 2});
	tp_damage_ring_rotate(&ring, &buf_a, &dmg);
	pixman_box32_t *ext = pixman_region32_extents(&dmg);
	CHECK(ext->x2 > 40 || ext->y2 > 40);

	pixman_region32_fini(&dmg);
	tp_damage_ring_finish(&ring);
}

static void test_empty_and_failure_redamage(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 32, 32);
	pixman_region32_clear(&ring.current);

	struct wlr_buffer buf = {0};
	pixman_region32_t dmg;
	pixman_region32_init(&dmg);
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	/* First claim of a buffer is fully damaged. */
	CHECK(pixman_region32_not_empty(&dmg));

	pixman_region32_clear(&dmg);
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	CHECK(!pixman_region32_not_empty(&dmg));

	tp_damage_ring_add_whole(&ring);
	CHECK(pixman_region32_not_empty(&ring.current));

	pixman_region32_fini(&dmg);
	tp_damage_ring_finish(&ring);
}

static void test_add_region(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 50, 50);
	pixman_region32_clear(&ring.current);

	pixman_region32_t extra;
	pixman_region32_init_rect(&extra, 5, 5, 10, 10);
	tp_damage_ring_add(&ring, &extra);
	CHECK(pixman_region32_not_empty(&ring.current));
	pixman_region32_fini(&extra);
	tp_damage_ring_finish(&ring);
}

int main(void) {
	test_add_box_and_whole();
	test_rotate_across_slots();
	test_empty_and_failure_redamage();
	test_add_region();
	CHECK_DONE("test_scene_damage");
}
