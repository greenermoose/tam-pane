/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"
#include <wlr/types/wlr_buffer.h>

static void test_add_box_and_whole(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 100, 50);

	CHECK(pixman_region32_not_empty(&ring.current));
	pixman_box32_t *ext = pixman_region32_extents(&ring.current);
	CHECK(ext->x1 == 0 && ext->y1 == 0 && ext->x2 == 100 && ext->y2 == 50);

	pixman_region32_clear(&ring.current);
	struct tp_rect box = {.x = 10, .y = 5, .w = 20, .h = 15};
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
	wl_signal_init(&buf_a.events.destroy);
	wl_signal_init(&buf_b.events.destroy);
	pixman_region32_t dmg;
	pixman_region32_init(&dmg);

	struct tp_rect box = {.x = 0, .y = 0, .w = 8, .h = 8};
	tp_damage_ring_add_box(&ring, &box);
	tp_damage_ring_rotate(&ring, &buf_a, &dmg);
	CHECK(pixman_region32_not_empty(&dmg));
	CHECK(!pixman_region32_not_empty(&ring.current));

	/* Second buffer sees prior damage plus any new damage. */
	tp_damage_ring_add_box(&ring,
		&(struct tp_rect){.x = 16, .y = 16, .w = 4, .h = 4});
	tp_damage_ring_rotate(&ring, &buf_b, &dmg);
	CHECK(pixman_region32_not_empty(&dmg));

	/* Reusing buf_a collects damage accumulated while it was away. */
	tp_damage_ring_add_box(&ring,
		&(struct tp_rect){.x = 40, .y = 40, .w = 2, .h = 2});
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
	wl_signal_init(&buf.events.destroy);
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

/* B27: a destroyed buffer frees its slot, so a new buffer at the same
 * address (as after a swapchain rebuild) gets whole-buffer damage. */
static void test_destroyed_buffer_forgotten(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 32, 32);
	pixman_region32_clear(&ring.current);

	struct wlr_buffer buf = {0};
	wl_signal_init(&buf.events.destroy);
	pixman_region32_t dmg;
	pixman_region32_init(&dmg);
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	CHECK(!pixman_region32_not_empty(&dmg));

	wl_signal_emit_mutable(&buf.events.destroy, NULL);
	bool any_used = false;
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++)
		any_used = any_used || ring.slots[i].used;
	CHECK(!any_used);

	/* Same address, new buffer: full damage, not the empty stale slot. */
	wl_signal_init(&buf.events.destroy);
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	pixman_box32_t *ext = pixman_region32_extents(&dmg);
	CHECK(ext->x1 == 0 && ext->y1 == 0 && ext->x2 == 32 && ext->y2 == 32);

	/* finish detaches the live listener. */
	tp_damage_ring_finish(&ring);
	CHECK(wl_list_empty(&buf.events.destroy.listener_list));
	pixman_region32_fini(&dmg);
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

static void test_max_rects_coalesce(void) {
	struct tp_damage_ring ring;
	tp_damage_ring_init(&ring);
	tp_damage_ring_set_size(&ring, 500, 500);

	struct wlr_buffer buf = {0};
	wl_signal_init(&buf.events.destroy);
	pixman_region32_t dmg;
	pixman_region32_init(&dmg);
	tp_damage_ring_rotate(&ring, &buf, &dmg);

	/* Add 25 disjoint 2x2 rects (> TP_DAMAGE_RING_MAX_RECTS = 20). */
	for (int i = 0; i < 25; i++) {
		struct tp_rect b = {.x = i * 10, .y = i * 10, .w = 2, .h = 2};
		tp_damage_ring_add_box(&ring, &b);
	}
	tp_damage_ring_rotate(&ring, &buf, &dmg);
	CHECK(pixman_region32_n_rects(&dmg) == 1);
	pixman_box32_t *ext = pixman_region32_extents(&dmg);
	CHECK(ext->x1 == 0 && ext->y1 == 0 && ext->x2 == 242 && ext->y2 == 242);

	tp_damage_ring_finish(&ring);
	pixman_region32_fini(&dmg);
}

int main(void) {
	test_add_box_and_whole();
	test_rotate_across_slots();
	test_empty_and_failure_redamage();
	test_destroyed_buffer_forgotten();
	test_add_region();
	test_max_rects_coalesce();
	CHECK_DONE("test_scene_damage");
}
