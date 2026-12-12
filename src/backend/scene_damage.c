/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdint.h>
#include <string.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_buffer.h>
#else
#include "tam-pane/platform/native.h"
#endif

static void slot_release(struct tp_damage_slot *slot);

void tp_damage_ring_init(struct tp_damage_ring *ring) {
	memset(ring, 0, sizeof(*ring));
	tp_region_init(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++)
		tp_region_init(&ring->slots[i].damage);
}

void tp_damage_ring_finish(struct tp_damage_ring *ring) {
	tp_region_fini(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		slot_release(&ring->slots[i]);
		tp_region_fini(&ring->slots[i].damage);
	}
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

static void whole(const struct tp_damage_ring *ring, struct tp_region *damage) {
	if (ring->width > 0 && ring->height > 0) {
		tp_region_reset(damage, &(struct tp_box32){0, 0, ring->width, ring->height});
	} else {
		/* Preserve the sentinel used before output geometry is known. */
		tp_region_reset(damage, &(struct tp_box32){INT16_MIN / 2, INT16_MIN / 2,
			INT16_MIN / 2 + INT16_MAX, INT16_MIN / 2 + INT16_MAX});
	}
}

void tp_damage_ring_add(struct tp_damage_ring *ring,
	const struct tp_region *damage) {
	if (!damage)
		return;
	if (!tp_region_union(&ring->current, &ring->current, damage))
		whole(ring, &ring->current);
}

void tp_damage_ring_add_box(struct tp_damage_ring *ring,
	const struct tp_rect *box) {
	if (!box || box->w <= 0 || box->h <= 0)
		return;
	if (!tp_region_union_rect(&ring->current, &ring->current, box->x, box->y,
			box->w, box->h))
		whole(ring, &ring->current);
}

void tp_damage_ring_add_whole(struct tp_damage_ring *ring) {
	whole(ring, &ring->current);
}

static void slot_release(struct tp_damage_slot *slot) {
	if (slot->buffer_destroy.notify) {
		tp_list_remove(&slot->buffer_destroy.link);
		slot->buffer_destroy.notify = NULL;
	}
	slot->buffer = NULL;
	slot->used = false;
	tp_region_clear(&slot->damage);
}

static void on_slot_buffer_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_damage_slot *slot = tp_container_of(l, slot, buffer_destroy);
	slot_release(slot);
}

static struct tp_damage_slot *find_slot(struct tp_damage_ring *ring,
	const struct tp_hw_buffer *buffer) {
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		if (ring->slots[i].used && ring->slots[i].buffer == buffer)
			return &ring->slots[i];
	}
	return NULL;
}

/* A buffer the ring has not seen holds undefined content: its age damage
 * is the whole buffer. */
static struct tp_damage_slot *claim_slot(struct tp_damage_ring *ring,
	struct tp_hw_buffer *buffer) {
	struct tp_damage_slot *slot = &ring->slots[0];
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		if (!ring->slots[i].used) {
			slot = &ring->slots[i];
			break;
		}
	}
	slot_release(slot);
	slot->buffer = buffer;
	slot->used = true;
	slot->buffer_destroy.notify = on_slot_buffer_destroy;
	tp_signal_add(&buffer->events.destroy, &slot->buffer_destroy);
	whole(ring, &slot->damage);
	return slot;
}

/* Cap fragmented damage regions (wlroots WLR_DAMAGE_RING_MAX_RECTS = 20)
 * so scissor/clip rect loops stay bounded on older GPUs. */
#define TP_DAMAGE_RING_MAX_RECTS 20

static void collapse_if_fragmented(struct tp_region *region) {
	if (tp_region_n_rects(region) > TP_DAMAGE_RING_MAX_RECTS) {
		const struct tp_box32 *ext = tp_region_extents(region);
		tp_region_reset(region, ext);
	}
}

void tp_damage_ring_rotate(struct tp_damage_ring *ring,
	struct tp_hw_buffer *buffer, struct tp_region *damage) {
	struct tp_damage_slot *slot = find_slot(ring, buffer);
	if (!slot)
		slot = claim_slot(ring, buffer);

	/* Empty current damage is the common idle case: the outgoing
	 * buffer's damage is just its slot, and no other slot changes.
	 * Skip the unions (0.7.51 hardening, same results). */
	bool current_empty = !tp_region_not_empty(&ring->current);
	bool ok = current_empty ? tp_region_copy(damage, &slot->damage) :
		tp_region_union(damage, &ring->current, &slot->damage);
	if (ok && ring->width > 0 && ring->height > 0)
		ok = tp_region_intersect_rect(damage, damage, 0, 0, ring->width, ring->height);
	if (!ok)
		whole(ring, damage);
	collapse_if_fragmented(damage);

	if (!current_empty) {
		for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
			struct tp_damage_slot *other = &ring->slots[i];
			if (!other->used || other == slot)
				continue;
			if (!tp_region_union(&other->damage, &other->damage, &ring->current))
				whole(ring, &other->damage);
			collapse_if_fragmented(&other->damage);
		}
	}

	tp_region_clear(&ring->current);
	tp_region_clear(&slot->damage);
}
