/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Intrusive lists and signals for the native platform (0.8.29).
 * Same semantics as the libwayland containers they replace: a listener
 * may remove itself or later listeners during emission, and listeners
 * added during emission are not called until the next emit.
 * See arch/platform.md. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
struct tp_list { struct tp_list *prev, *next; };
static inline void tp_list_init(struct tp_list *l) { l->prev = l->next = l; }
static inline bool tp_list_empty(const struct tp_list *l) { return l->next == l; }
static inline void tp_list_insert(struct tp_list *at, struct tp_list *l) {
	l->prev = at;
	l->next = at->next;
	l->next->prev = l;
	at->next = l;
}
static inline void tp_list_remove(struct tp_list *l) {
	l->prev->next = l->next;
	l->next->prev = l->prev;
	l->prev = l->next = NULL;
}
static inline int tp_list_length(const struct tp_list *l) {
	int n = 0;
	for (const struct tp_list *it = l->next; it != l; it = it->next)
		n++;
	return n;
}
#define tp_container_of(ptr, var, member) \
	((__typeof__(var))((char *)(ptr) - offsetof(__typeof__(*(var)), member)))
#define tp_list_for_each(it, head, member) \
	for ((it) = tp_container_of((head)->next, it, member); &(it)->member != (head); \
		(it) = tp_container_of((it)->member.next, it, member))
#define tp_list_for_each_reverse(it, head, member) \
	for ((it) = tp_container_of((head)->prev, it, member); &(it)->member != (head); \
		(it) = tp_container_of((it)->member.prev, it, member))
#define tp_list_for_each_safe(it, tmp, head, member) \
	for ((it) = tp_container_of((head)->next, it, member); \
		&(it)->member != (head) && ((tmp) = tp_container_of((it)->member.next, tmp, member), 1); \
		(it) = (tmp))
struct tp_listener {
	struct tp_list link;
	void (*notify)(struct tp_listener *, void *);
};
struct tp_signal { struct tp_list listener_list; };
static inline void tp_signal_init(struct tp_signal *s) { tp_list_init(&s->listener_list); }
static inline void tp_signal_add(struct tp_signal *s, struct tp_listener *l) {
	tp_list_insert(s->listener_list.prev, &l->link);
}
void tp_signal_emit_mutable(struct tp_signal *, void *);
enum tp_hw_output_transform {
	WL_OUTPUT_TRANSFORM_NORMAL, WL_OUTPUT_TRANSFORM_90, WL_OUTPUT_TRANSFORM_180,
	WL_OUTPUT_TRANSFORM_270, WL_OUTPUT_TRANSFORM_FLIPPED, WL_OUTPUT_TRANSFORM_FLIPPED_90,
	WL_OUTPUT_TRANSFORM_FLIPPED_180, WL_OUTPUT_TRANSFORM_FLIPPED_270
};
struct tp_hw_box { int x, y, width, height; };
struct tp_hw_fbox { double x, y, width, height; };
