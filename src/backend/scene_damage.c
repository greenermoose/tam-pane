/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdint.h>
#include <string.h>
#include <wlr/types/wlr_buffer.h>

static void slot_release(struct tp_damage_slot *slot);

void tp_damage_ring_init(struct tp_damage_ring *ring) {
	memset(ring, 0, sizeof(*ring));
	pixman_region32_init(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++)
		pixman_region32_init(&ring->slots[i].damage);
}

void tp_damage_ring_finish(struct tp_damage_ring *ring) {
	pixman_region32_fini(&ring->current);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		slot_release(&ring->slots[i]);
		pixman_region32_fini(&ring->slots[i].damage);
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

void tp_damage_ring_add(struct tp_damage_ring *ring,
	const pixman_region32_t *damage) {
	if (!damage)
		return;
	pixman_region32_union(&ring->current, &ring->current, damage);
}

void tp_damage_ring_add_box(struct tp_damage_ring *ring,
	const struct tp_rect *box) {
	if (!box || box->w <= 0 || box->h <= 0)
		return;
	pixman_region32_union_rect(&ring->current, &ring->current, box->x, box->y,
		(unsigned)box->w, (unsigned)box->h);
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

static void slot_release(struct tp_damage_slot *slot) {
	if (slot->buffer_destroy.notify) {
		wl_list_remove(&slot->buffer_destroy.link);
		slot->buffer_destroy.notify = NULL;
	}
	slot->buffer = NULL;
	slot->used = false;
	pixman_region32_clear(&slot->damage);
}

static void on_slot_buffer_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_damage_slot *slot = wl_container_of(l, slot, buffer_destroy);
	slot_release(slot);
}

static struct tp_damage_slot *find_slot(struct tp_damage_ring *ring,
	const struct wlr_buffer *buffer) {
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
		if (ring->slots[i].used && ring->slots[i].buffer == buffer)
			return &ring->slots[i];
	}
	return NULL;
}

/* A buffer the ring has not seen holds undefined content: its age damage
 * is the whole buffer. */
static struct tp_damage_slot *claim_slot(struct tp_damage_ring *ring,
	struct wlr_buffer *buffer) {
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
	wl_signal_add(&buffer->events.destroy, &slot->buffer_destroy);
	if (ring->width > 0 && ring->height > 0) {
		pixman_region32_union_rect(&slot->damage, &slot->damage, 0, 0,
			(unsigned)ring->width, (unsigned)ring->height);
	} else {
		tp_damage_ring_add_whole(ring);
		pixman_region32_copy(&slot->damage, &ring->current);
	}
	return slot;
}

/* Cap fragmented damage regions (wlroots WLR_DAMAGE_RING_MAX_RECTS = 20)
 * so scissor/clip rect loops stay bounded on older GPUs. */
#define TP_DAMAGE_RING_MAX_RECTS 20

static void collapse_if_fragmented(pixman_region32_t *region) {
	if (pixman_region32_n_rects(region) > TP_DAMAGE_RING_MAX_RECTS) {
		pixman_box32_t *ext = pixman_region32_extents(region);
		pixman_region32_reset(region, ext);
	}
}

void tp_damage_ring_rotate(struct tp_damage_ring *ring,
	struct wlr_buffer *buffer, pixman_region32_t *damage) {
	struct tp_damage_slot *slot = find_slot(ring, buffer);
	if (!slot)
		slot = claim_slot(ring, buffer);

	/* Empty current damage is the common idle case: the outgoing
	 * buffer's damage is just its slot, and no other slot changes.
	 * Skip the unions (0.7.51 hardening, same results). */
	bool current_empty = !pixman_region32_not_empty(&ring->current);
	pixman_region32_clear(damage);
	if (current_empty) {
		pixman_region32_copy(damage, &slot->damage);
	} else {
		pixman_region32_union(damage, &ring->current, &slot->damage);
	}
	if (ring->width > 0 && ring->height > 0) {
		pixman_region32_intersect_rect(damage, damage, 0, 0,
			(unsigned)ring->width, (unsigned)ring->height);
	}
	collapse_if_fragmented(damage);

	if (!current_empty) {
		for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; i++) {
			struct tp_damage_slot *other = &ring->slots[i];
			if (!other->used || other == slot)
				continue;
			pixman_region32_union(&other->damage, &other->damage,
				&ring->current);
			collapse_if_fragmented(&other->damage);
		}
	}

	pixman_region32_clear(&ring->current);
	pixman_region32_clear(&slot->damage);
}
