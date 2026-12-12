/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/region.h"
#include <stdlib.h>
#include <string.h>

static int32_t min(int32_t a, int32_t b) { return a < b ? a : b; }
static int32_t max(int32_t a, int32_t b) { return a > b ? a : b; }

static int32_t endpoint(int32_t start, uint32_t len) {
	int64_t end = (int64_t)start + len;
	return end > INT32_MAX ? INT32_MAX : (int32_t)end;
}

static bool valid(struct tp_box32 b) { return b.x1 < b.x2 && b.y1 < b.y2; }

static bool overlaps(struct tp_box32 a, struct tp_box32 b) {
	return a.x1 < b.x2 && b.x1 < a.x2 && a.y1 < b.y2 && b.y1 < a.y2;
}

static bool covers(struct tp_box32 a, struct tp_box32 b) {
	return a.x1 <= b.x1 && a.y1 <= b.y1 && a.x2 >= b.x2 && a.y2 >= b.y2;
}

void tp_region_init(struct tp_region *r) { *r = (struct tp_region){0}; }

void tp_region_fini(struct tp_region *r) {
	free(r->boxes);
	tp_region_init(r);
}

void tp_region_clear(struct tp_region *r) {
	r->bounds = (struct tp_box32){0};
	r->count = 0;
}

void tp_region_reset(struct tp_region *r, const struct tp_box32 *box) {
	struct tp_box32 b = *box;
	tp_region_clear(r);
	if (valid(b)) {
		r->bounds = b;
		r->count = 1;
	}
}

void tp_region_init_rect(struct tp_region *r, int32_t x, int32_t y, uint32_t w, uint32_t h) {
	tp_region_init(r);
	tp_region_reset(r, &(struct tp_box32){x, y, endpoint(x, w), endpoint(y, h)});
}

void tp_region_move(struct tp_region *dst, struct tp_region *src) {
	if (dst != src) {
		tp_region_fini(dst);
		*dst = *src;
		tp_region_init(src);
	}
}

const struct tp_box32 *tp_region_rectangles(const struct tp_region *r, size_t *count) {
	*count = r->count;
	return r->count > 1 ? r->boxes : &r->bounds;
}

static bool reserve(struct tp_region *r, size_t count) {
	if (count <= r->capacity)
		return true;
	size_t limit = SIZE_MAX / sizeof(*r->boxes);
	if (count > limit)
		return false;
	size_t cap = r->capacity ? r->capacity : 4;
	while (cap < count)
		cap = cap <= limit / 2 ? cap * 2 : count;
	struct tp_box32 *boxes = realloc(r->boxes, cap * sizeof(*boxes));
	if (!boxes)
		return false;
	r->boxes = boxes;
	r->capacity = cap;
	return true;
}

bool tp_region_copy(struct tp_region *dst, const struct tp_region *src) {
	if (dst == src)
		return true;
	if (src->count > 1) {
		if (!reserve(dst, src->count))
			return false;
		memcpy(dst->boxes, src->boxes, src->count * sizeof(*src->boxes));
	}
	dst->count = src->count;
	dst->bounds = src->bounds;
	return true;
}

enum operation { UNION, INTERSECT, SUBTRACT };

struct bands {
	const struct tp_box32 *boxes;
	size_t first, end, count;
};

static void advance(struct bands *b, int32_t y) {
	if (b->first < b->count && b->boxes[b->first].y2 <= y)
		b->first = b->end;
	if (b->first == b->end && b->end < b->count) {
		int32_t top = b->boxes[b->end].y1;
		do {
			b->end++;
		} while (b->end < b->count && b->boxes[b->end].y1 == top);
	}
}

static int32_t boundary(struct bands b, int32_t y) {
	if (b.first == b.count)
		return INT32_MAX;
	struct tp_box32 box = b.boxes[b.first];
	return y < box.y1 ? box.y1 : box.y2;
}

struct spans {
	const struct tp_box32 *boxes;
	size_t i, end;
	bool inside;
};

static struct spans spans_at(struct bands b, int32_t y) {
	return (struct spans){b.boxes, b.first,
		b.first < b.count && b.boxes[b.first].y1 <= y ? b.end : b.first, false};
}

static int32_t edge(struct spans s) {
	return s.i == s.end ? INT32_MAX :
		(s.inside ? s.boxes[s.i].x2 : s.boxes[s.i].x1);
}

static void cross(struct spans *s, int32_t x) {
	if (s->i < s->end && edge(*s) == x) {
		if (s->inside)
			s->i++;
		s->inside = !s->inside;
	}
}

enum { STACK_BOXES = 32 };

static bool grow_output(struct tp_region *out, struct tp_box32 *scratch) {
	if (out->boxes == scratch) {
		struct tp_box32 *heap = malloc(2 * STACK_BOXES * sizeof(*heap));
		if (!heap)
			return false;
		memcpy(heap, scratch, sizeof(*heap) * STACK_BOXES);
		out->boxes = heap;
		out->capacity = 2 * STACK_BOXES;
		return true;
	}
	return reserve(out, out->count + 1);
}

static inline bool append_box(struct tp_region *out, struct tp_box32 box,
	struct tp_box32 *scratch) {
	if (out->count == out->capacity && !grow_output(out, scratch))
		return false;
	out->boxes[out->count++] = box;
	return true;
}

static void merge_band(struct tp_region *out, size_t start, int32_t y, int32_t bottom,
	size_t *previous) {
	if (start == out->count)
		return;
	size_t len = out->count - start;
	if (start > *previous && start - *previous == len &&
			out->boxes[*previous].y2 == y) {
		size_t i = 0;
		while (i < len && out->boxes[*previous + i].x1 == out->boxes[start + i].x1 &&
				out->boxes[*previous + i].x2 == out->boxes[start + i].x2)
			i++;
		if (i == len) {
			for (i = *previous; i < start; i++)
				out->boxes[i].y2 = bottom;
			out->count = start;
			return;
		}
	}
	*previous = start;
}

static bool append_band(struct tp_region *out, struct spans a, struct spans b,
	int32_t y, int32_t bottom, enum operation op, size_t *previous,
	struct tp_box32 *scratch) {
	size_t start = out->count;
	int32_t left = 0;
	bool inside = false;
	while (a.i < a.end || b.i < b.end) {
		int32_t x = min(edge(a), edge(b));
		cross(&a, x);
		cross(&b, x);
		bool next = op == UNION ? a.inside || b.inside : a.inside && !b.inside;
		if (next && !inside)
			left = x;
		if (!next && inside &&
				!append_box(out, (struct tp_box32){left, y, x, bottom}, scratch))
			return false;
		inside = next;
	}
	merge_band(out, start, y, bottom, previous);
	return true;
}

static const struct tp_box32 *band_end(const struct tp_box32 *p,
	const struct tp_box32 *limit) {
	const struct tp_box32 *end = p + 1;
	while (end < limit && end->y1 == p->y1)
		end++;
	return end;
}

/* Intersection emits only where both operands have a band. Skip gaps and
 * reuse the longer band's span range when only the other one advances. */
static bool intersect_bands(struct tp_region *out, struct tp_box32 *scratch,
	const struct tp_region *a, const struct tp_region *b) {
	size_t na, nb, previous = 0;
	const struct tp_box32 *pa = tp_region_rectangles(a, &na);
	const struct tp_box32 *pb = tp_region_rectangles(b, &nb);
	const struct tp_box32 *la = pa + na, *lb = pb + nb;
	const struct tp_box32 *ea = band_end(pa, la), *eb = band_end(pb, lb);
	for (;;) {
		int32_t top = max(pa->y1, pb->y1), bottom = min(pa->y2, pb->y2);
		if (top < bottom) {
			size_t start = out->count;
			const struct tp_box32 *x = pa, *y = pb;
			while (x < ea && y < eb) {
				int32_t left = max(x->x1, y->x1), right = min(x->x2, y->x2);
				if (x->x2 <= y->x2) {
					if (x->x2 == y->x2)
						y++;
					x++;
				} else {
					y++;
				}
				if (left < right && !append_box(out,
						(struct tp_box32){left, top, right, bottom}, scratch))
					return false;
			}
			merge_band(out, start, top, bottom, &previous);
		}
		if (pa->y2 == bottom) {
			pa = ea;
			if (pa == la)
				break;
			ea = band_end(pa, la);
		}
		if (pb->y2 == bottom) {
			pb = eb;
			if (pb == lb)
				break;
			eb = band_end(pb, lb);
		}
	}
	return true;
}

static bool sweep_bands(struct tp_region *out, struct tp_box32 *scratch,
	const struct tp_region *a, const struct tp_region *b, enum operation op) {
	if (op == INTERSECT)
		return intersect_bands(out, scratch, a, b);
	size_t previous = 0;
	struct bands ba = {0}, bs = {0};
	ba.boxes = tp_region_rectangles(a, &ba.count);
	bs.boxes = tp_region_rectangles(b, &bs.count);
	for (int32_t y = min(a->bounds.y1, b->bounds.y1); y < INT32_MAX;) {
		advance(&ba, y);
		advance(&bs, y);
		if (ba.first == ba.count && bs.first == bs.count)
			break;
		int32_t bottom = min(boundary(ba, y), boundary(bs, y));
		struct spans sa = spans_at(ba, y), sb = spans_at(bs, y);
		if (!append_band(out, sa, sb, y, bottom, op, &previous, scratch))
			return false;
		y = bottom;
	}
	return true;
}

/* A rectangular hole has at most four pieces in three bands. */
static bool subtract_box(struct tp_region *dst, struct tp_box32 a, struct tp_box32 cut) {
	struct tp_box32 pieces[] = {
		{a.x1, a.y1, a.x2, cut.y1},
		{a.x1, cut.y1, cut.x1, cut.y2},
		{cut.x2, cut.y1, a.x2, cut.y2},
		{a.x1, cut.y2, a.x2, a.y2},
	};
	size_t n = 0;
	for (size_t i = 0; i < sizeof(pieces) / sizeof(*pieces); i++)
		if (valid(pieces[i]))
			pieces[n++] = pieces[i];
	struct tp_box32 bounds = pieces[0];
	for (size_t i = 1; i < n; i++) {
		bounds.x1 = min(bounds.x1, pieces[i].x1);
		bounds.x2 = max(bounds.x2, pieces[i].x2);
		bounds.y2 = pieces[i].y2;
	}
	return tp_region_copy(dst, &(struct tp_region){.bounds = bounds, .boxes = pieces, .count = n});
}

static bool combine(struct tp_region *dst, const struct tp_region *a,
	const struct tp_region *b, enum operation op) {
	if (!a->count || !b->count || a == b) {
		if (op == UNION)
			return tp_region_copy(dst, a->count ? a : b);
		if (op == INTERSECT && a == b)
			return tp_region_copy(dst, a);
		if (op == SUBTRACT && a != b)
			return tp_region_copy(dst, a);
		tp_region_clear(dst);
		return true;
	}
	struct tp_box32 ab = a->bounds, bb = b->bounds;
	if (!overlaps(ab, bb) && op != UNION) {
		if (op == SUBTRACT)
			return tp_region_copy(dst, a);
		tp_region_clear(dst);
		return true;
	}
	if (b->count == 1 && covers(bb, ab)) {
		if (op == SUBTRACT)
			tp_region_clear(dst);
		else
			return tp_region_copy(dst, op == UNION ? b : a);
		return true;
	}
	if (a->count == 1 && covers(ab, bb) && op != SUBTRACT)
		return tp_region_copy(dst, op == UNION ? a : b);
	if (a->count == 1 && b->count == 1) {
		struct tp_box32 box = {max(ab.x1, bb.x1), max(ab.y1, bb.y1),
			min(ab.x2, bb.x2), min(ab.y2, bb.y2)};
		if (op == SUBTRACT)
			return subtract_box(dst, ab, box);
		if (op == INTERSECT) {
			tp_region_reset(dst, &box);
			return true;
		}
		if (op == UNION && ((ab.y1 == bb.y1 && ab.y2 == bb.y2 && box.x1 <= box.x2) ||
				(ab.x1 == bb.x1 && ab.x2 == bb.x2 && box.y1 <= box.y2))) {
			tp_region_reset(dst, &(struct tp_box32){min(ab.x1, bb.x1), min(ab.y1, bb.y1),
				max(ab.x2, bb.x2), max(ab.y2, bb.y2)});
			return true;
		}
	}
	/* Build separately so aliases remain readable and failure is atomic.
	 * Small intermediates use stack storage even when the result fragments. */
	struct tp_box32 scratch[STACK_BOXES];
	struct tp_region out = {.boxes = scratch, .capacity = STACK_BOXES};
	bool ok = sweep_bands(&out, scratch, a, b, op);
	if (ok && out.count) {
		out.bounds = out.boxes[0];
		out.bounds.y2 = out.boxes[out.count - 1].y2;
		for (size_t i = 1; i < out.count; i++) {
			out.bounds.x1 = min(out.bounds.x1, out.boxes[i].x1);
			out.bounds.x2 = max(out.bounds.x2, out.boxes[i].x2);
		}
	}
	if (ok)
		ok = tp_region_copy(dst, &out);
	if (out.boxes != scratch)
		free(out.boxes);
	return ok;
}

bool tp_region_union(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b) {
	return combine(dst, a, b, UNION);
}

bool tp_region_intersect(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b) {
	return combine(dst, a, b, INTERSECT);
}

bool tp_region_subtract(struct tp_region *dst, const struct tp_region *a, const struct tp_region *b) {
	return combine(dst, a, b, SUBTRACT);
}

bool tp_region_union_rect(struct tp_region *dst, const struct tp_region *src,
	int32_t x, int32_t y, uint32_t w, uint32_t h) {
	struct tp_region box;
	tp_region_init_rect(&box, x, y, w, h);
	return tp_region_union(dst, src, &box);
}

bool tp_region_intersect_rect(struct tp_region *dst, const struct tp_region *src,
	int32_t x, int32_t y, uint32_t w, uint32_t h) {
	struct tp_region box;
	tp_region_init_rect(&box, x, y, w, h);
	return tp_region_intersect(dst, src, &box);
}

bool tp_region_contains_point(const struct tp_region *r, int32_t x, int32_t y) {
	if (x < r->bounds.x1 || x >= r->bounds.x2 || y < r->bounds.y1 || y >= r->bounds.y2)
		return false;
	size_t n;
	const struct tp_box32 *boxes = tp_region_rectangles(r, &n);
	size_t i = 0;
	while (i < n) {
		size_t mid = i + (n - i) / 2;
		if (boxes[mid].y2 <= y || (boxes[mid].y1 <= y && boxes[mid].x2 <= x))
			i = mid + 1;
		else
			n = mid;
	}
	return i < r->count && boxes[i].y1 <= y && boxes[i].x1 <= x;
}

enum tp_region_overlap tp_region_contains_rectangle(const struct tp_region *r,
	const struct tp_box32 *box) {
	if (!valid(*box) || !r->count || !overlaps(r->bounds, *box))
		return TP_REGION_OUT;
	size_t n;
	const struct tp_box32 *boxes = tp_region_rectangles(r, &n);
	int32_t covered = box->y1;
	bool partial = false;
	for (size_t i = 0; i < n && boxes[i].y1 < box->y2; i++) {
		struct tp_box32 b = boxes[i];
		if (!overlaps(b, *box))
			continue;
		partial = true;
		if (b.y1 <= covered && b.y2 > covered && b.x1 <= box->x1 && b.x2 >= box->x2)
			covered = b.y2;
		if (covered >= box->y2)
			return TP_REGION_IN;
	}
	return partial ? TP_REGION_PART : TP_REGION_OUT;
}
