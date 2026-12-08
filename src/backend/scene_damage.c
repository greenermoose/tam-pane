/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdint.h>
#include <string.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/util/box.h>

void tp_damage_ring_init(struct tp_damage_ring *ring) {
	memset(ring, 0, sizeof(*ring));
	pixman_region32_init(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++)
		pixman_region32_init(&ring->slots[i].damage);
}

void tp_damage_ring_finish(struct tp_damage_ring *ring) {
	pixman_region32_fini(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++)
		pixman_region32_fini(&ring->slots[i].damage);
	memset(ring, 0, sizeof(*ring));
}

void tp_damage_ring_set_size(struct tp_damage_ring *ring, int width,
	int height) {
	if (ring->width == width && ring->height == height)
		return;
	ring->width = width;
	ring->height = height;
	tp_damage_ring_add_whole(ring);
}

void tp_damage_ring_add(struct tp_damage_ring *ring,
	const pixman_region32_t *damage) {
	if (!damage)
		return;
	pixman_region32_union(&ring->current, &ring->current, damage);
}

void tp_damage_ring_add_box(struct tp_damage_ring *ring,
	const struct wlr_box *box) {
	if (!box || box->width <= 0 || box->height <= 0)
		return;
	pixman_region32_union_rect(&ring->current, &ring->current, box->x, box->y,
		(unsigned)box->width, (unsigned)box->height);
}

void tp_damage_ring_add_whole(struct tp_damage_ring *ring) {
	if (ring->width > 0 && ring->height > 0) {
		pixman_region32_clear(&ring->current);
		pixman_region32_union_rect(&ring->current, &ring->current, 0, 0,
			(unsigned)ring->width, (unsigned)ring->height);
		return;
	}
	/* Unknown size: mark an unbounded region so rotate still redraws. */
	pixman_region32_fini(&ring->current);
	pixman_region32_init_rect(&ring->current, INT16_MIN / 2, INT16_MIN / 2,
		(unsigned)INT16_MAX, (unsigned)INT16_MAX);
}

static struct tp_damage_slot *find_slot(struct tp_damage_ring *ring,
	const struct wlr_buffer *buffer) {
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		if (ring->slots[i].used && ring->slots[i].buffer == buffer)
			return &ring->slots[i];
	}
	return NULL;
}

static struct tp_damage_slot *claim_slot(struct tp_damage_ring *ring,
	const struct wlr_buffer *buffer) {
	struct tp_damage_slot *free_slot = NULL;
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		if (!ring->slots[i].used) {
			free_slot = &ring->slots[i];
			break;
		}
	}
	if (!free_slot)
		free_slot = &ring->slots[0];
	free_slot->buffer = buffer;
	free_slot->used = true;
	pixman_region32_clear(&free_slot->damage);
	if (ring->width > 0 && ring->height > 0) {
		pixman_region32_union_rect(&free_slot->damage, &free_slot->damage, 0,
			0, (unsigned)ring->width, (unsigned)ring->height);
	} else {
		tp_damage_ring_add_whole(ring);
		pixman_region32_copy(&free_slot->damage, &ring->current);
	}
	return free_slot;
}

void tp_damage_ring_rotate(struct tp_damage_ring *ring,
	const struct wlr_buffer *buffer, pixman_region32_t *damage) {
	struct tp_damage_slot *slot = find_slot(ring, buffer);
	if (!slot)
		slot = claim_slot(ring, buffer);

	pixman_region32_clear(damage);
	pixman_region32_union(damage, &ring->current, &slot->damage);
	if (ring->width > 0 && ring->height > 0) {
		pixman_region32_intersect_rect(damage, damage, 0, 0,
			(unsigned)ring->width, (unsigned)ring->height);
	}

	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		struct tp_damage_slot *other = &ring->slots[i];
		if (!other->used || other == slot)
			continue;
		pixman_region32_union(&other->damage, &other->damage, &ring->current);
	}

	pixman_region32_clear(&ring->current);
	pixman_region32_clear(&slot->damage);
}
