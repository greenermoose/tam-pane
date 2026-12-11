/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_REGION_H
#define TAM_PANE_REGION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tp_box32 {
	int32_t x1, y1, x2, y2;
};

/* Zero initializes an empty region. Complex regions own their storage.
 * Use copy or move for transfers. Read-only views last until mutation. */
struct tp_region {
	struct tp_box32 bounds;
	struct tp_box32 *boxes;
	size_t count, capacity;
};

enum tp_region_overlap { TP_REGION_OUT, TP_REGION_IN, TP_REGION_PART };

static inline bool tp_region_empty(const struct tp_region *r) { return !r->count; }
static inline bool tp_region_not_empty(const struct tp_region *r) { return r->count != 0; }
static inline size_t tp_region_n_rects(const struct tp_region *r) { return r->count; }
static inline const struct tp_box32 *tp_region_extents(const struct tp_region *r) {
	return &r->bounds;
}

void tp_region_init(struct tp_region *r);
void tp_region_init_rect(struct tp_region *r, int32_t x, int32_t y, uint32_t w, uint32_t h);
void tp_region_fini(struct tp_region *r);
void tp_region_clear(struct tp_region *r);
void tp_region_reset(struct tp_region *r, const struct tp_box32 *box);
void tp_region_move(struct tp_region *dst, struct tp_region *src);
bool tp_region_copy(struct tp_region *dst, const struct tp_region *src);
const struct tp_box32 *tp_region_rectangles(const struct tp_region *r, size_t *count);
bool tp_region_union(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b);
bool tp_region_intersect(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b);
bool tp_region_subtract(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b);
bool tp_region_union_rect(struct tp_region *dst, const struct tp_region *src,
	int32_t x, int32_t y, uint32_t w, uint32_t h);
bool tp_region_intersect_rect(struct tp_region *dst, const struct tp_region *src,
	int32_t x, int32_t y, uint32_t w, uint32_t h);
bool tp_region_contains_point(const struct tp_region *r, int32_t x, int32_t y);
enum tp_region_overlap tp_region_contains_rectangle(const struct tp_region *r,
	const struct tp_box32 *box);

#endif
