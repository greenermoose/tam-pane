/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/native_scene.h"
#include "tam-pane/layer.h"
#include "tam-pane/focus.h"
#include "tam-pane/client.h"
#include "tam-pane/input.h"
#include "tam-pane/text_input.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <stdlib.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>
#else
#include "tam-pane/platform/native.h"
#endif

#ifndef TP_NATIVE_PRODUCTION
static enum tp_layer scene_layer_for(enum zwlr_layer_shell_v1_layer l) {
	switch (l) {
	case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
		return TP_LAYER_BACKGROUND;
	case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
		return TP_LAYER_BOTTOM;
	case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
		return TP_LAYER_TOP;
	case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
		return TP_LAYER_OVERLAY;
	}
	return TP_LAYER_TOP;
}

static bool rect_eq(struct tp_rect a, struct tp_rect b) {
	return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/* ---- layer popups ---- */

struct tp_layer_popup {
	struct tp_hw_xdg_popup *popup;
	struct tp_hw_xdg_popup *parent_popup; /* NULL for a first-level popup */
	struct tp_server *server;
	struct tp_scene_node *tp_tree;
	struct tp_listener map;
	struct tp_rect constrain_box;
	struct tp_listener commit;
	struct tp_listener reposition;
	struct tp_listener new_popup;
	struct tp_listener destroy;
};

static void popup_reject(void *data) {
	struct tp_layer_popup *p = data;
	wlr_xdg_popup_destroy(p->popup);
}

static void popup_commit(struct tp_listener *l, void *data) {
	struct tp_layer_popup *p = tp_container_of(l, p, commit);
	if (p->popup->base->initial_commit) {
		if (p->server->locked && p->popup->seat) {
			if (tam_loop_defer(p->server->event_loop, popup_reject, p) < 0)
				tam_log_error("cannot queue locked layer popup rejection");
			return;
		}
		wlr_xdg_popup_unconstrain_from_box(p->popup,
			&(struct tp_hw_box){.x = p->constrain_box.x,
				.y = p->constrain_box.y,
				.width = p->constrain_box.w,
				.height = p->constrain_box.h});
		wlr_xdg_surface_schedule_configure(p->popup->base);
	}
}

/* New rules from xdg_popup.reposition are configured on the next idle;
 * unconstrain them first, as on the first commit (B7). */
static void popup_reposition(struct tp_listener *l, void *data) {
	struct tp_layer_popup *p = tp_container_of(l, p, reposition);
	wlr_xdg_popup_unconstrain_from_box(p->popup,
			&(struct tp_hw_box){.x = p->constrain_box.x,
				.y = p->constrain_box.y,
				.width = p->constrain_box.w,
				.height = p->constrain_box.h});
}

static void popup_map(struct tp_listener *l, void *data) {
	struct tp_layer_popup *p = tp_container_of(l, p, map);
	struct tp_server *s = p->server;
	if (p->popup->seat != s->seat)
		return;
	if (s->locked) {
		if (tam_loop_defer(s->event_loop, popup_reject, p) < 0)
			tam_log_error("cannot queue locked layer popup rejection");
		return;
	}
	s->layer_popup = p->popup;
	tp_keyboard_enter_popup(s, p->popup->base->surface);
	tp_text_input_set_focus(s, p->popup->base->surface);
}

void tp_layer_popup_cancel(struct tp_server *s) {
	if (s->layer_popup)
		wlr_xdg_popup_destroy(s->layer_popup);
}

static void popup_destroy(struct tp_listener *l, void *data) {
	struct tp_layer_popup *p = tp_container_of(l, p, destroy);
	struct tp_server *s = p->server;
	if (s->layer_popup == p->popup) {
		/* A closing submenu hands the keyboard back to its parent menu. */
		s->layer_popup = p->parent_popup;
		if (!s->locked && !s->stopping) {
			struct tp_hw_surface *restore = NULL;
			if (p->parent_popup)
				restore = p->parent_popup->base->surface;
			else if (s->focused_layer && s->focused_layer->mapped)
				restore = s->focused_layer->layer_surface->surface;
			else if (s->focused_client && s->focused_client->mapped &&
					 tp_client_visible(s->focused_client))
				restore = tp_client_surface(s->focused_client);
			if (restore) {
				tp_keyboard_enter_popup(s, restore);
				tp_text_input_set_focus(s, restore);
			} else {
				tp_focus_refresh(s);
			}
		}
	}
	tam_loop_defer_cancel(s->event_loop, popup_reject, p);
	tp_list_remove(&p->map.link);
	tp_list_remove(&p->commit.link);
	tp_list_remove(&p->reposition.link);
	tp_list_remove(&p->new_popup.link);
	tp_list_remove(&p->destroy.link);
	if (p->tp_tree) {
		tp_scene_node_destroy(p->tp_tree);
		p->tp_tree = NULL;
	}
	free(p);
}

static void layer_surface_box(struct tp_hw_layer_surface_v1 *layer_surface,
	const struct tp_rect *full_area, struct tp_rect *usable_area,
	struct tp_rect *out_box) {
	struct wlr_layer_surface_v1_state *state = &layer_surface->current;
	struct tp_rect bounds =
		state->exclusive_zone == -1 ? *full_area : *usable_area;
	struct tp_rect box = {
		.w = (int)state->desired_width,
		.h = (int)state->desired_height,
	};
	if (box.w == 0) {
		box.x = bounds.x + state->margin.left;
		box.w = bounds.w - (state->margin.left + state->margin.right);
	} else if ((state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) &&
			   (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT)) {
		box.x = bounds.x + bounds.w / 2 - box.w / 2;
	} else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) {
		box.x = bounds.x + state->margin.left;
	} else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) {
		box.x = bounds.x + bounds.w - box.w - state->margin.right;
	} else {
		box.x = bounds.x + bounds.w / 2 - box.w / 2;
	}
	if (box.h == 0) {
		box.y = bounds.y + state->margin.top;
		box.h = bounds.h - (state->margin.top + state->margin.bottom);
	} else if ((state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) &&
			   (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM)) {
		box.y = bounds.y + bounds.h / 2 - box.h / 2;
	} else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) {
		box.y = bounds.y + state->margin.top;
	} else if (state->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) {
		box.y = bounds.y + bounds.h - box.h - state->margin.bottom;
	} else {
		box.y = bounds.y + bounds.h / 2 - box.h / 2;
	}
	if (box.w < 0)
		box.w = 0;
	if (box.h < 0)
		box.h = 0;
	*out_box = box;
	uint32_t pending_w = layer_surface->current.actual_width;
	uint32_t pending_h = layer_surface->current.actual_height;
	if (!tp_list_empty(&layer_surface->configure_list)) {
		struct wlr_layer_surface_v1_configure *conf =
			tp_container_of(layer_surface->configure_list.prev, conf, link);
		pending_w = conf->width;
		pending_h = conf->height;
	}
	bool configured = layer_surface->configured ||
					  !tp_list_empty(&layer_surface->configure_list);
	if (!configured || box.w != (int)pending_w ||
		box.h != (int)pending_h)
		wlr_layer_surface_v1_configure(layer_surface, (uint32_t)box.w,
			(uint32_t)box.h);
	if (layer_surface->surface->mapped && state->exclusive_zone > 0) {
		enum tp_hw_edges edge =
			wlr_layer_surface_v1_get_exclusive_edge(layer_surface);
		int exclusive = state->exclusive_zone;
		switch (edge) {
		case TP_HW_EDGE_TOP:
			usable_area->y += exclusive + state->margin.top;
			usable_area->h -= exclusive + state->margin.top;
			break;
		case TP_HW_EDGE_BOTTOM:
			usable_area->h -= exclusive + state->margin.bottom;
			break;
		case TP_HW_EDGE_LEFT:
			usable_area->x += exclusive + state->margin.left;
			usable_area->w -= exclusive + state->margin.left;
			break;
		case TP_HW_EDGE_RIGHT:
			usable_area->w -= exclusive + state->margin.right;
			break;
		default:
			break;
		}
		if (usable_area->w < 0)
			usable_area->w = 0;
		if (usable_area->h < 0)
			usable_area->h = 0;
	}
}

static int layer_tree_x(const struct tp_layer_surface *ls) {
	int lx = 0, ly = 0;
	tp_scene_node_coords(ls->tp_tree, &lx, &ly);
	return lx;
}

static int layer_tree_y(const struct tp_layer_surface *ls) {
	int lx = 0, ly = 0;
	tp_scene_node_coords(ls->tp_tree, &lx, &ly);
	return ly;
}

static void layer_popup_create(struct tp_server *s,
	struct tp_hw_xdg_popup *popup, struct tp_scene_node *parent_tree,
	struct tp_rect constrain_box, struct tp_hw_xdg_popup *parent_popup);

/* B29: a popup of a layer popup (a submenu in a dock or tray menu) goes
 * under its parent popup's tree, with the same constraint box, which
 * wlroots reads in the root layer surface's coordinates. */
static void popup_new_popup(struct tp_listener *l, void *data) {
	struct tp_layer_popup *p = tp_container_of(l, p, new_popup);
	layer_popup_create(p->server, data, p->tp_tree, p->constrain_box,
		p->popup);
}

static void layer_popup_create(struct tp_server *s,
	struct tp_hw_xdg_popup *popup, struct tp_scene_node *parent_tree,
	struct tp_rect constrain_box, struct tp_hw_xdg_popup *parent_popup) {
	struct tp_layer_popup *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	p->popup = popup;
	p->parent_popup = parent_popup;
	p->server = s;
	p->constrain_box = constrain_box;
	struct tp_scene_node *tree = tp_scene_tree_create(parent_tree);
	struct tp_scene_node *surface = tree ? tp_scene_surface_create(tree) : NULL;
	if (!surface || !tp_scene_surface_bind_xdg(surface, popup->base)) {
		tp_scene_node_destroy(tree);
		free(p);
		return;
	}
	p->tp_tree = tree;
	popup->base->data = surface;

	p->map.notify = popup_map;
	tp_signal_add(&popup->base->surface->events.map, &p->map);
	p->commit.notify = popup_commit;
	tp_signal_add(&popup->base->surface->events.commit, &p->commit);
	p->reposition.notify = popup_reposition;
	tp_signal_add(&popup->events.reposition, &p->reposition);
	p->new_popup.notify = popup_new_popup;
	tp_signal_add(&popup->base->events.new_popup, &p->new_popup);
	p->destroy.notify = popup_destroy;
	tp_signal_add(&popup->events.destroy, &p->destroy);
}

static void on_new_popup(struct tp_listener *l, void *data) {
	struct tp_layer_surface *ls = tp_container_of(l, ls, new_popup);
	if (!ls->mon || !ls->tp_popup_tree)
		return;
	struct tp_rect box = {
		.x = ls->mon->area.x - layer_tree_x(ls),
		.y = ls->mon->area.y - layer_tree_y(ls),
		.w = ls->mon->area.w,
		.h = ls->mon->area.h,
	};
	layer_popup_create(ls->server, data, ls->tp_popup_tree, box, NULL);
}

/* ---- arrangement ---- */

static void arrange_pass(struct tp_monitor *m, enum zwlr_layer_shell_v1_layer l,
						 bool exclusive, const struct tp_rect *full,
						 struct tp_rect *usable) {
	struct tp_layer_surface *ls;
	tp_list_for_each(ls, &m->layers, link) {
		if (!ls->layer_surface->initialized &&
			!ls->layer_surface->initial_commit)
			continue;
		if (ls->layer != (uint32_t)l)
			continue;
		bool is_excl = ls->layer_surface->current.exclusive_zone > 0;
		if (is_excl != exclusive)
			continue;
		struct tp_rect box;
		layer_surface_box(ls->layer_surface, full, usable, &box);
		tp_scene_node_set_position(ls->tp_tree, box.x, box.y, NULL, NULL);
	}
}

void tp_layers_arrange(struct tp_monitor *m) {
	static const enum zwlr_layer_shell_v1_layer order[4] = {
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
		ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
	};
	struct tp_server *s = m->server;
	struct tp_rect full = {m->area.x, m->area.y, m->area.w, m->area.h};
	if (s->native_public) {
		m->usable = m->disabled ? (struct tp_rect){0} : full;
		if (!m->disabled)
			tp_native_layer_usable(m, &m->usable);
		return;
	}
	struct tp_rect usable = full;

	/* B30: a disabled monitor has no area. Hide its layer surfaces
	 * instead of placing them at (margin) with a 0-size configure. */
	struct tp_layer_surface *ls;
	tp_list_for_each(ls, &m->layers, link) {
		tp_scene_node_set_enabled(ls->tp_tree, !m->disabled);
		if (ls->tp_popup_tree)
			tp_scene_node_set_enabled(ls->tp_popup_tree,
				!m->disabled && ls->mapped);
	}
	if (m->disabled) {
		m->usable = (struct tp_rect){0};
		return;
	}

	tp_list_for_each(ls, &m->layers, link) {
		uint32_t cur = ls->layer_surface->current.layer;
		if (ls->layer != cur) {
			ls->layer = cur;
			tp_scene_node_reanchor(ls->tp_tree, s, scene_layer_for(cur),
				TP_SCENE_ANCHOR_AFTER);
		}
	}

	/* Exclusive surfaces reserve space first, top to bottom, so non-exclusive
	 * overlays and wallpapers see the final usable area. */
	for (int i = 0; i < 4; i++)
		arrange_pass(m, order[i], true, &full, &usable);
	for (int i = 0; i < 4; i++)
		arrange_pass(m, order[i], false, &full, &usable);

	tp_list_for_each(ls, &m->layers, link) {
		int x = layer_tree_x(ls);
		int y = layer_tree_y(ls);
		if (ls->tp_popup_tree)
			tp_scene_node_set_position(ls->tp_popup_tree, x, y, NULL, NULL);
	}

	m->usable = (struct tp_rect){usable.x, usable.y, usable.w, usable.h};
}

/* ---- surface lifecycle ---- */

static void on_commit(struct tp_listener *l, void *data) {
	struct tp_layer_surface *ls = tp_container_of(l, ls, commit);
	if (!ls->mon)
		return;
	struct tp_hw_layer_surface_v1 *wlr = ls->layer_surface;
	if (!wlr->initial_commit && wlr->current.committed == 0)
		return;

	struct tp_rect before = ls->mon->usable;
	tp_layers_arrange(ls->mon);
	if (!rect_eq(before, ls->mon->usable))
		tp_arrange(ls->mon);

	if (ls->mapped &&
		(wlr->current.committed &
		 WLR_LAYER_SURFACE_V1_STATE_KEYBOARD_INTERACTIVITY)) {
		if (wlr->current.keyboard_interactive ==
				ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE &&
			ls->server->focused_layer == ls) {
			ls->server->focused_layer = NULL;
			tp_focus_refresh(ls->server);
		} else if (wlr->current.keyboard_interactive ==
				   ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
			tp_focus_refresh(ls->server);
		}
	}
}

static void on_map(struct tp_listener *l, void *data) {
	struct tp_layer_surface *ls = tp_container_of(l, ls, map);
	ls->mapped = true;
	if (ls->tp_popup_tree)
		tp_scene_node_set_enabled(ls->tp_popup_tree, true);
	if (ls->mon) {
		tp_layers_arrange(ls->mon);
		tp_arrange(ls->mon);
	}
	if (ls->layer_surface->current.keyboard_interactive ==
	    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
		tp_focus_refresh(ls->server);
	tam_log_debug("layer surface mapped: %s (layer %u, excl %d, kb %d)",
				  ls->layer_surface->namespace ? ls->layer_surface->namespace
											   : "(none)",
				  ls->layer, ls->layer_surface->current.exclusive_zone,
				  ls->layer_surface->current.keyboard_interactive);
}

static void on_unmap(struct tp_listener *l, void *data) {
	struct tp_layer_surface *ls = tp_container_of(l, ls, unmap);
	struct tp_server *s = ls->server;
	ls->mapped = false;
	if (ls->tp_popup_tree)
		tp_scene_node_set_enabled(ls->tp_popup_tree, false);
	bool had_focus = s->focused_layer == ls;
	if (had_focus)
		s->focused_layer = NULL;
	if (s->stopping)
		return;
	if (ls->mon) {
		tp_layers_arrange(ls->mon);
		tp_arrange(ls->mon);
	}
	if (had_focus)
		tp_focus_refresh(s);
}

static void on_destroy(struct tp_listener *l, void *data) {
	struct tp_layer_surface *ls = tp_container_of(l, ls, destroy);
	struct tp_server *s = ls->server;
	struct tp_monitor *m = ls->mon;

	tp_list_remove(&ls->map.link);
	tp_list_remove(&ls->unmap.link);
	tp_list_remove(&ls->commit.link);
	tp_list_remove(&ls->destroy.link);
	tp_list_remove(&ls->new_popup.link);
	tp_list_remove(&ls->link);
	bool had_focus = s->focused_layer == ls;
	if (had_focus)
		s->focused_layer = NULL;
	if (ls->tp_tree)
		tp_scene_node_destroy(ls->tp_tree);
	if (ls->tp_popup_tree)
		tp_scene_node_destroy(ls->tp_popup_tree);
	free(ls);

	if (m && !s->stopping) {
		tp_layers_arrange(m);
		tp_arrange(m);
		if (had_focus)
			tp_focus_refresh(s);
	}
}

static void on_new_layer_surface(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, new_layer_surface);
	struct tp_hw_layer_surface_v1 *layer_surface = data;

	if (!layer_surface->output) {
		if (!s->selmon) {
			wlr_layer_surface_v1_destroy(layer_surface);
			return;
		}
		layer_surface->output = s->selmon->output;
	}
	struct tp_monitor *m = layer_surface->output->data;
	if (!m) {
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}

	struct tp_layer_surface *ls = calloc(1, sizeof(*ls));
	if (!ls) {
		tam_log_error("new layer surface: out of memory");
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}
	ls->server = s;
	ls->mon = m;
	ls->layer_surface = layer_surface;
	ls->layer = layer_surface->pending.layer;
	ls->tp_tree = tp_scene_tree_anchor(s, scene_layer_for(ls->layer),
		TP_SCENE_ANCHOR_AFTER);
	ls->tp_content =
		ls->tp_tree ? tp_scene_surface_create(ls->tp_tree) : NULL;
	if (!ls->tp_content ||
		!tp_scene_surface_bind(ls->tp_content, layer_surface->surface)) {
		tp_scene_node_destroy(ls->tp_tree);
		free(ls);
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}
	/* Leave node data NULL so tp_client_at() never mistakes a layer surface
	 * for a toplevel client. */
	ls->tp_popup_tree = tp_scene_tree_anchor(s, TP_LAYER_OVERLAY,
		TP_SCENE_ANCHOR_AFTER);
	if (ls->tp_popup_tree)
		tp_scene_node_set_enabled(ls->tp_popup_tree, false);
	layer_surface->data = ls;
	tp_list_insert(m->layers.prev, &ls->link);

	struct tp_hw_surface *surface = layer_surface->surface;
	ls->map.notify = on_map;
	tp_signal_add(&surface->events.map, &ls->map);
	ls->unmap.notify = on_unmap;
	tp_signal_add(&surface->events.unmap, &ls->unmap);
	ls->commit.notify = on_commit;
	tp_signal_add(&surface->events.commit, &ls->commit);
	ls->destroy.notify = on_destroy;
	tp_signal_add(&layer_surface->events.destroy, &ls->destroy);
	ls->new_popup.notify = on_new_popup;
	tp_signal_add(&layer_surface->events.new_popup, &ls->new_popup);
}

void tp_layers_init(struct tp_server *s) {
	s->new_layer_surface.notify = on_new_layer_surface;
	tp_signal_add(&s->layer_shell->events.new_surface, &s->new_layer_surface);
}

void tp_layers_finish(struct tp_server *s) {
	if (s->new_layer_surface.notify)
		tp_list_remove(&s->new_layer_surface.link);
	s->new_layer_surface.notify = NULL;
	s->focused_layer = NULL;
}

void tp_layers_monitor_destroy(struct tp_monitor *m) {
	struct tp_layer_surface *ls, *tmp;
	tp_list_for_each_safe(ls, tmp, &m->layers, link) {
		ls->mon = NULL;
		wlr_layer_surface_v1_destroy(ls->layer_surface);
	}
}

struct tp_layer_surface *tp_layer_from_surface(struct tp_hw_surface *surface) {
	while (surface) {
		struct tp_hw_layer_surface_v1 *wlr =
			wlr_layer_surface_v1_try_from_wlr_surface(surface);
		if (wlr)
			return wlr->data;
		struct tp_hw_xdg_popup *popup =
			wlr_xdg_popup_try_from_wlr_surface(surface);
		if (!popup)
			break;
		surface = popup->parent;
	}
	return NULL;
}
#else
void tp_layers_arrange(struct tp_monitor *m) {
	m->usable = m->disabled ? (struct tp_rect){0} : m->area;
	if (!m->disabled)
		tp_native_layer_usable(m, &m->usable);
}
#endif
