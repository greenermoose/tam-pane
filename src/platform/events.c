/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/events.h"

/* Cursor survives removal of the current and following listeners. The
 * end marker excludes new listeners. Nested dispatch skips both markers.
 * Both stack markers are unlinked before return, so GCC's dangling-pointer
 * warning about linking them into the signal list is a false positive. */
#if defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 12
#pragma GCC diagnostic ignored "-Wdangling-pointer"
#endif
void tp_signal_emit_mutable(struct tp_signal *s, void *data) {
	struct tp_listener cursor = {0}, end = {0};
	tp_list_insert(&s->listener_list, &cursor.link);
	tp_signal_add(s, &end);
	while (cursor.link.next != &end.link) {
		struct tp_listener *l = tp_container_of(cursor.link.next, l, link);
		tp_list_remove(&cursor.link);
		tp_list_insert(&l->link, &cursor.link);
		if (l->notify)
			l->notify(l, data);
	}
	tp_list_remove(&cursor.link);
	tp_list_remove(&end.link);
}
