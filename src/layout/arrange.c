/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/layout/arrange.h"
#include "tam-pane/client.h"
#include "tam-pane/cursor.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/mirror.h"
#include "tam-pane/monitor.h"
#include "tam-pane/presentation.h"
#include "tam-pane/server.h"
#include <tam_loop.h>
#include <limits.h>
#include <stdlib.h>

static bool is_tiled(const struct tp_client *c, const struct tp_monitor *m) {
	return tp_client_visible_on(c, m) && !c->floating && !c->fullscreen &&
		   !c->scratchpad;
}

static void place_tile(void *item, struct tp_rect box, bool visible, void *data) {
	struct tp_client *c = item;
	struct tp_monitor *m = data, *lead = tp_mirror_lead(m);
	if (lead != m)
		box = tp_mirror_map(box, lead->usable, tp_mirror_view(m));
	tp_presentation_place(c, m, box, visible);
}

/* The most recently focused window on m that is already in the layout. A
 * window being mapped is at the top of the focus stack before it is in the
 * layout, so tp_focus_top would return the newcomer itself. */
static struct tp_client *focused_in_layout(struct tp_server *s,
										   struct tp_monitor *m,
										   const struct tp_layout *layout) {
	struct tp_client *c;
	tp_list_for_each(c, &s->focus_stack, flink) {
		if (is_tiled(c, m) && tp_layout_contains(layout, c))
			return c;
	}
	return NULL;
}

/* Make the active layout hold exactly the monitor's visible tiled windows:
 * drop the ones that left, then add newcomers next to the focused window. */
static void sync_layout(struct tp_monitor *m, struct tp_layout *layout) {
	struct tp_server *s = m->server;
	size_t n = tp_layout_count(layout);
	if (n) {
		void *stack_items[64];
		void **items = n <= 64 ? stack_items : malloc(n * sizeof(*items));
		if (!items)
			return;
		tp_layout_items(layout, items, n);
		for (size_t i = 0; i < n; i++) {
			struct tp_client *c = items[i];
			if (!is_tiled(c, m))
				tp_layout_remove(layout, c);
		}
		if (items != stack_items)
			free(items);
	}

	struct tp_client *near = focused_in_layout(s, m, layout);
	double x = s->cursor ? s->cursor->x : 0.0;
	double y = s->cursor ? s->cursor->y : 0.0;
	struct tp_monitor *under = tp_monitor_at(s, x, y);
	if (under)
		tp_mirror_to_lead(under, &x, &y);
	struct tp_layout_insert_ctx ctx = {
		.fallback_box = m->usable,
		.cursor_x = x,
		.cursor_y = y,
		.smart_split = s->settings.smart_split,
		.split_ratio = s->settings.split_ratio,
	};

	struct tp_client *c;
	tp_list_for_each_reverse(c, &s->clients, link) {
		if (!is_tiled(c, m) || tp_layout_contains(layout, c))
			continue;
		tp_layout_insert(layout, c, near, &ctx);
		near = c;
	}
}

static void arrange_monitor(struct tp_monitor *m) {
	struct tp_server *s = m->server;
	struct tp_layout *layout = tp_monitor_layout(m);

	tp_presentations_clear_hidden(m);
	if (m->desktop_index == UINT_MAX) {
		struct tp_client *c;
		tp_list_for_each(c, &s->clients, link) {
			if (c->mon == m)
				tp_client_set_scene_enabled(c, false);
		}
		return;
	}

	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		bool show = tp_client_visible_on(c, m);
		/* Hide first; show only after place so size configure and scale
		 * hint land before the first paint. */
		if (c->mon == m && !show)
			tp_client_set_scene_enabled(c, false);
		if (!show)
			continue;
		if (c->fullscreen)
			tp_presentation_place(c, m, tp_mirror_active(s) && c->mon && c->mon != m
				? tp_mirror_fit(c->mon->area, m->area) : m->area, true);
		else if (c->floating)
			tp_presentation_place(c, m, tp_presentation_float_box(c, m), true);
	}

	struct tp_monitor *lead = tp_mirror_lead(m);
	sync_layout(lead, layout);
	struct tp_client *foc = focused_in_layout(s, lead, layout);
	tp_layout_layout(layout, tp_rect_inset(lead->usable, s->settings.gap_outer),
					 s->settings.gap_inner, foc, place_tile, m);
}

static void on_arrange_idle(void *data) {
	struct tp_server *s = data;
	s->arrange_idle = false;
	tp_arrange_flush(s);
}

static void schedule_arrange(struct tp_server *s) {
	if (!s || s->stopping || !s->event_loop || s->arrange_idle)
		return;
	s->arrange_idle = tam_loop_defer(s->event_loop, on_arrange_idle, s) == 0;
}

void tp_arrange(struct tp_monitor *m) {
	if (!m || !m->server || m->server->stopping)
		return;
	if (tp_mirror_active(m->server)) {
		/* One arrangement, shown everywhere. */
		tp_arrange_all(m->server);
		return;
	}
	m->arrange_dirty = true;
	schedule_arrange(m->server);
}

void tp_arrange_all(struct tp_server *s) {
	if (!s || s->stopping)
		return;
	bool any = false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		m->arrange_dirty = true;
		any = true;
	}
	if (any)
		schedule_arrange(s);
}

void tp_arrange_flush(struct tp_server *s) {
	if (!s)
		return;
	if (s->arrange_idle) {
		tam_loop_defer_cancel(s->event_loop, on_arrange_idle, s);
		s->arrange_idle = false;
	}
	if (s->stopping) {
		struct tp_monitor *m;
		tp_list_for_each(m, &s->monitors, link) m->arrange_dirty = false;
		return;
	}
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (tp_client_visible(c))
			continue;
		for (unsigned int i = 0; i < s->desktop_outputs; i++) {
			struct tp_monitor *target = tp_desktop_output(s, i);
			if (tp_client_visible_on(c, target)) {
				tp_client_present_on(c, target);
				break;
			}
		}
	}
	bool arranged = false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (!m->arrange_dirty)
			continue;
		m->arrange_dirty = false;
		arrange_monitor(m);
		m->arrange_count++;
		arranged = true;
	}
	if (arranged) {
		tp_presentations_sync(s);
		tp_idle_update_inhibit(s);
		tp_pointer_refocus_now(s);
	}
}

void tp_arrange_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->arrange_idle) {
		tam_loop_defer_cancel(s->event_loop, on_arrange_idle, s);
		s->arrange_idle = false;
	}
}
