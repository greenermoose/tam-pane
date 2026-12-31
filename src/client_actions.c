/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "client_private.h"
#include "tam-pane/swallow.h"

struct tp_client *tp_client_by_id(struct tp_server *s, uint64_t id) {
	if (!s || id == 0)
		return NULL;
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (c->mapped && c->id == id)
			return c;
	}
	return NULL;
}

void tp_client_toggle_tags(struct tp_client *c, tp_tags_t mask) {
	tp_client_set_tags(c, c->tags ^ (mask & TP_TAG_ALL));
}

void tp_client_set_tags(struct tp_client *c, tp_tags_t tags) {
	tags &= TP_TAG_ALL;
	if (!tags)
		return;
	if (!c->scratchpad && !c->swallowed_by && tags == c->tags)
		return;
	if (c->swallowed_by) {
		tp_swallow_cancel(c);
		if (!c->mon)
			c->mon = c->server->selmon;
		tp_client_set_scene_enabled(c, true);
	}
	c->scratchpad = false;
	c->scratchpad_visible = false;
	c->tags = tags;
	if (c->mon) {
		for (unsigned int i = 1; i < TP_TAG_SLOTS; i++)
			if (!(tags & tp_tag_mask(i)) && c->mon->focus[i] == c)
				c->mon->focus[i] = NULL;
		if (!tp_client_visible(c) && c->mon->focus[0] == c)
			c->mon->focus[0] = NULL;
	}
	tp_arrange_all(c->server);
	tp_focus_refresh(c->server);
	tp_events_emit_window(c->server, TP_EVENT_WINDOW_CHANGE, c,
						  tp_focused(c->server) == c);
}

static void ensure_float_geom(struct tp_client *c) {
	if (!c || !c->mon)
		return;
	if (!tp_client_float_on_monitor(c)) {
		/* A window that mapped with no monitor has no floating place
		 * yet: treat it as a first float (B9). */
		tp_client_half_monitor_size(c);
		tp_client_center_float(c);
	} else if (tp_client_default_float_size(c)) {
		tp_client_center_float(c);
	}
}

void tp_client_set_floating(struct tp_client *c, bool floating) {
	if (c->floating == floating || c->fullscreen)
		return;
	tp_pointer_cancel_grab(c->server, c);
	c->floating = floating;
	if (!floating)
		c->pinned = false;
	if (!floating && c->scratchpad) {
		c->scratchpad = false;
		c->scratchpad_visible = false;
		if (c->mon && tp_tagview_current(&c->mon->view))
			c->tags = tp_tagview_current(&c->mon->view);
	}
	if (floating)
		ensure_float_geom(c);
	tp_client_apply_floating(c);
	tp_arrange_all(c->server);
}

void tp_client_set_fullscreen(struct tp_client *c, bool fullscreen) {
	tp_pointer_cancel_grab(c->server, c);
	tp_client_apply_fullscreen(c, fullscreen);
	tp_arrange_all(c->server);
}

void tp_client_set_pinned(struct tp_client *c, bool pinned) {
	if (!c || !c->mapped || c->fullscreen)
		return;
	if (pinned && !c->floating)
		tp_client_set_floating(c, true);
	if (c->pinned == pinned)
		return;
	c->pinned = pinned;
	if (pinned)
		tp_client_raise_scene(c);
	tp_arrange_all(c->server);
	tp_focus_refresh(c->server);
	tp_events_emit_window(c->server, TP_EVENT_WINDOW_CHANGE, c,
						  tp_focused(c->server) == c);
}

void tp_client_resize_exact(struct tp_client *c, int32_t w, int32_t h) {
	if (!c || !c->mapped || c->fullscreen)
		return;
	if (w < TP_FLOAT_MIN_W)
		w = TP_FLOAT_MIN_W;
	if (w > 16384)
		w = 16384;
	if (h < TP_FLOAT_MIN_H)
		h = TP_FLOAT_MIN_H;
	if (h > 16384)
		h = 16384;
	c->float_geom.w = w;
	c->float_geom.h = h;
	if (c->floating)
		tp_client_place(c, c->float_geom);
}

void tp_client_move_exact(struct tp_client *c, int32_t x, int32_t y) {
	if (!c || !c->mapped || !c->mon || c->fullscreen)
		return;
	c->float_geom.x = c->mon->usable.x + x;
	c->float_geom.y = c->mon->usable.y + y;
	if (c->floating)
		tp_client_place(c, c->float_geom);
}

void tp_client_center(struct tp_client *c) {
	if (!c || !c->mapped || !c->mon || c->fullscreen)
		return;
	tp_client_center_float(c);
	if (c->floating)
		tp_client_place(c, c->float_geom);
}

void tp_client_raise(struct tp_client *c) {
	if (!c || !c->mapped || !tp_client_has_scene(c))
		return;
	tp_client_raise_scene(c);
	tp_presentations_schedule(c->server);
}

void tp_client_scratchpad_move(struct tp_client *c) {
	if (!c || !c->mapped)
		return;
	struct tp_server *s = c->server;
	tp_pointer_cancel_grab(s, c);

	if (c->scratchpad) {
		c->scratchpad = false;
		c->scratchpad_visible = false;
		if (c->mon && tp_tagview_current(&c->mon->view))
			c->tags = tp_tagview_current(&c->mon->view);
		tp_arrange_all(s);
		tp_focus(s, c);
		return;
	}

	if (c->fullscreen)
		tp_client_apply_fullscreen(c, false);
	if (!c->floating) {
		c->floating = true;
		ensure_float_geom(c);
		tp_client_apply_floating(c);
	}
	c->scratchpad = true;
	c->scratchpad_visible = false;
	if (c->mon) {
		tp_client_detach(c);
		tp_arrange_all(s);
	}
	tp_focus_refresh(s);
}

void tp_scratchpad_toggle(struct tp_server *s) {
	if (!s || !s->selmon)
		return;
	struct tp_monitor *m = s->selmon;

	bool hid_any = false;
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (c->mapped && c->scratchpad && c->scratchpad_visible && c->mon == m) {
			tp_pointer_cancel_grab(s, c);
			c->scratchpad_visible = false;
			hid_any = true;
		}
	}
	if (hid_any) {
		tp_arrange(m);
		tp_focus_refresh(s);
		return;
	}

	/* Find the most recently focused scratchpad window. */
	struct tp_client *pick = NULL;
	tp_list_for_each(c, &s->focus_stack, flink) {
		if (c->mapped && c->scratchpad) {
			pick = c;
			break;
		}
	}
	if (!pick)
		return;

	struct tp_monitor *old = pick->mon;
	if (old != m) {
		if (old)
			tp_client_carry_float(pick, old->usable, m->usable);
		tp_client_attach(pick, m, 0);
		tp_client_clear_home(pick);
		if (old)
			tp_arrange(old);
	}
	ensure_float_geom(pick);
	pick->scratchpad_visible = true;
	tp_arrange(m);
	tp_focus(s, pick);
}

void tp_client_resize_floating(struct tp_client *c, enum tp_dir dir,
							   int32_t delta) {
	if (!c || !c->floating || c->fullscreen || !delta)
		return;
	struct tp_rect r = c->float_geom;
	switch (dir) {
	case TP_DIR_RIGHT:
		r.w += delta;
		break;
	case TP_DIR_LEFT:
		r.w -= delta;
		break;
	case TP_DIR_DOWN:
		r.h += delta;
		break;
	case TP_DIR_UP:
		r.h -= delta;
		break;
	}
	if (r.w < TP_FLOAT_MIN_W)
		r.w = TP_FLOAT_MIN_W;
	if (r.h < TP_FLOAT_MIN_H)
		r.h = TP_FLOAT_MIN_H;
	c->float_geom = r;
	tp_client_place(c, c->float_geom);
}

void tp_client_set_monitor(struct tp_client *c, struct tp_monitor *m,
						   bool follow) {
	if (!c || !m || c->mon == m)
		return;
	struct tp_server *s = c->server;
	struct tp_monitor *old = c->mon;
	tp_pointer_cancel_grab(s, c);

	if (tp_mirror_active(s) && tp_client_visible_on(c, m)) {
		/* Already shown there: keep its tags and its place in the one
		 * arrangement. */
		tp_client_present_on(c, m);
	} else {
		if (old)
			tp_client_carry_float(c, old->usable, m->usable);
		tp_client_attach(c, m, tp_tagview_current(&m->view));
	}
	tp_client_clear_home(c);

	if (old)
		tp_arrange(old);
	tp_arrange(m);
	if (follow) {
		tp_monitor_focus(s, m);
		tp_focus(s, c);
	} else if (!tp_client_visible_on(tp_focused(s), s->selmon)) {
		tp_focus_refresh(s);
	}
}

void tp_client_detach(struct tp_client *c) {
	struct tp_monitor *m = c->mon;
	if (!m)
		return;
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		if (m->focus[i] == c)
			m->focus[i] = NULL;
	}
	tp_monitor_forget(m, c);
}

void tp_client_attach(struct tp_client *c, struct tp_monitor *m,
					  tp_tags_t tags) {
	struct tp_monitor *old = c->mon;
	tp_tags_t previous_tags = c->tags;
	tp_client_detach(c);
	c->mon = m;
	if (tags & TP_TAG_ALL)
		c->tags = tags & TP_TAG_ALL;
	if (c->mapped && previous_tags != c->tags)
		tp_arrange_all(c->server);
	if (c->mapped && (old != m || previous_tags != c->tags))
		tp_events_emit_window(c->server, TP_EVENT_WINDOW_CHANGE, c,
							  tp_focused(c->server) == c);
}

void tp_client_carry_float(struct tp_client *c, struct tp_rect from,
						   struct tp_rect to) {
	/* Tiled windows too: their floating place is where Meta+V puts them,
	 * and it must stay on their monitor (B9). */
	if (to.w <= 0 || to.h <= 0)
		return;
	struct tp_rect r = c->float_geom;
	if (r.w > to.w)
		r.w = to.w < TP_FLOAT_MIN_W ? TP_FLOAT_MIN_W : to.w;
	if (r.h > to.h)
		r.h = to.h < TP_FLOAT_MIN_H ? TP_FLOAT_MIN_H : to.h;
	r.x = to.x + (r.x - from.x);
	r.y = to.y + (r.y - from.y);
	if (r.x < to.x)
		r.x = to.x;
	if (r.y < to.y)
		r.y = to.y;
	if (r.x + r.w > to.x + to.w)
		r.x = to.x + to.w - r.w;
	if (r.y + r.h > to.y + to.h)
		r.y = to.y + to.h - r.h;
	c->float_geom = r;
}

void tp_client_clear_home(struct tp_client *c) {
	if (c->home_output)
		tp_monitors_forget_parked(c->server, c);
	free(c->home_output);
	c->home_output = NULL;
}

/* A rect or buffer with no client data consumes the point. Walk from the
 * parent so presentation-copy buffers (whose node data is the copy record)
 * still resolve to the client on the presentation tree. */
static bool tam_hit_client(struct tp_scene_hit *hit, struct tp_client **out,
	struct tp_hw_surface **surface, double *sx, double *sy) {
	if (!hit || !hit->node)
		return false;
	if (surface)
		*surface = hit->surface;
	if (sx)
		*sx = hit->sx;
	if (sy)
		*sy = hit->sy;
	for (struct tp_scene_node *n = tp_scene_node_parent(hit->node); n;
		n = tp_scene_node_parent(n)) {
		void *data = tp_scene_node_data(n);
		if (data) {
			*out = data;
			return true;
		}
	}
	*out = NULL;
	return true;
}

struct tp_client *tp_client_at(struct tp_server *s, double x, double y,
							   struct tp_hw_surface **surface, double *sx,
							   double *sy) {
	for (int layer = TP_LAYER_LOCK; layer >= TP_LAYER_BACKGROUND; layer--) {
		if (!s->layer_enabled[layer])
			continue;
		struct tp_scene_hit hit;
		if (tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_AFTER, x, y,
				&hit)) {
			struct tp_client *client = NULL;
			if (tam_hit_client(&hit, &client, surface, sx, sy))
				return client;
		}
		if (tp_scene_anchored_at(s, layer, TP_SCENE_ANCHOR_BEFORE, x, y,
				&hit)) {
			struct tp_client *client = NULL;
			if (tam_hit_client(&hit, &client, surface, sx, sy))
				return client;
		}
	}
	return NULL;
}
