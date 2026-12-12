/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/client.h"
#include "tam-pane/capture.h"
#include "tam-pane/decoration.h"
#include "tam-pane/focus.h"
#include "tam-pane/foreign_toplevel.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/presentation.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/visuals.h"
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/surface.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/edges.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* ---- popups: menus and tooltips ride on their parent's scene tree ---- */

struct tp_popup {
	struct tp_hw_xdg_popup *popup;
	struct tp_scene_node *tp_tree;
	struct tp_listener commit;
	struct tp_listener reposition;
	struct tp_listener destroy;
};

#ifndef TP_NATIVE_PRODUCTION
/* The window a popup belongs to: follow parent popups up to the root.
 * NULL when the root is not one of our toplevels (a layer surface). */
static struct tp_client *popup_client(struct tp_hw_xdg_popup *popup) {
	struct tp_hw_xdg_surface *xs = NULL;
	while (popup && popup->parent) {
		xs = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
		if (!xs || xs->role != WLR_XDG_SURFACE_ROLE_POPUP)
			break;
		popup = xs->popup;
	}
	if (!xs || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL)
		return NULL;
	return tp_client_from_xdg_surface(xs);
}
#endif

static enum tp_layer client_layer(const struct tp_client *c) {
	if (c->fullscreen)
		return TP_LAYER_FULLSCREEN;
	if (c->floating)
		return TP_LAYER_FLOAT;
	return TP_LAYER_TILE;
}

#ifndef TP_NATIVE_PRODUCTION
struct tp_client *tp_client_from_xdg_surface(struct tp_hw_xdg_surface *xs) {
	if (!xs || !xs->data)
		return NULL;
	for (struct tp_scene_node *n = xs->data; n;
		n = tp_scene_node_parent(n)) {
		void *data = tp_scene_node_data(n);
		if (data)
			return data;
	}
	return NULL;
}
#endif

bool tp_client_has_scene(const struct tp_client *c) {
	return c && c->tp_tree;
}

bool tp_client_scene_is_enabled(const struct tp_client *c) {
	if (!c)
		return false;
	return c->tp_tree && tp_scene_node_enabled(c->tp_tree);
}

bool tp_client_on_layer(const struct tp_client *c, int layer) {
	if (!c || layer < 0 || layer >= TP_LAYER_COUNT)
		return false;
	return c->tp_tree && tp_scene_node_slot_layer(c->tp_tree) == layer;
}

bool tp_client_border_is_enabled(const struct tp_client *c, size_t edge) {
	if (!c || edge >= 4)
		return false;
	return c->tp_border[edge] && tp_scene_node_enabled(c->tp_border[edge]);
}

void tp_client_border_color(const struct tp_client *c, size_t edge, float out[4]) {
	if (!out)
		return;
	if (!c || edge >= 4) {
		memset(out, 0, sizeof(float) * 4);
		return;
	}
	if (c->tp_border[edge]) {
		tp_scene_rect_color(c->tp_border[edge], out);
		return;
	}
	memset(out, 0, sizeof(float) * 4);
}

static void update_border(struct tp_client *c, bool active);
static int32_t client_border_width(const struct tp_client *c);

/* Journal-visible first-show order. Grep: show: */
static unsigned int show_seq;

struct tp_wire_surface *tp_client_wire_surface(const struct tp_client *c) {
	return c && c->wire_window ? tp_wire_window_surface(c->wire_window) : NULL;
}

static void configure_native(struct tp_client *c) {
	struct tp_monitor *m = c->mon;
	tp_wire_window_configure(c->wire_window, &(struct tp_wire_toplevel_configure){
		.width = c->content_geom.w > 0 ? c->content_geom.w : 0,
		.height = c->content_geom.h > 0 ? c->content_geom.h : 0,
		.bounds_width = m && m->usable.w > 0 ? m->usable.w : 0,
		.bounds_height = m && m->usable.h > 0 ? m->usable.h : 0,
		.states = (c->wire_active ? 1u << 4 : 0) | (c->fullscreen ? 1u << 2 : 0),
		.floating = c->floating,
	});
}

static void client_surface_size(const struct tp_client *c, int *w, int *h) {
	struct tp_wire_surface *wire = tp_client_wire_surface(c);
	if (wire) {
		const struct tp_wire_surface_state *state = tp_wire_surface_current(wire);
		if (w)
			*w = state->width;
		if (h)
			*h = state->height;
		return;
	}
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_surface *surf = tp_client_surface(c);
	if (w)
		*w = surf ? surf->current.width : 0;
	if (h)
		*h = surf ? surf->current.height : 0;
#else
	if (w) *w = 0;
	if (h) *h = 0;
#endif
}

static bool client_buffer_matches_place(const struct tp_client *c) {
	int w = 0, h = 0;
	client_surface_size(c, &w, &h);
	return w > 0 && h > 0 && w == c->content_geom.w && h == c->content_geom.h;
}

static void client_show_log(const struct tp_client *c, const char *step) {
	int bw = 0, bh = 0;
	client_surface_size(c, &bw, &bh);
	const char *app = tp_client_app_id(c);
	tam_log_info(
		"show: #%u %s id=%llu app=%s scene=%s chrome=%d content=%d await=%u "
		"buf=%dx%d win=%dx%d content=%dx%d mon=%s",
		++show_seq, step, (unsigned long long)c->id, app ? app : "-",
		tp_client_scene_is_enabled(c) ? "on" : "off", c->shown_once ? 1 : 0,
		c->content_shown ? 1 : 0, c->await_configure, bw, bh, c->geom.w,
		c->geom.h, c->content_geom.w, c->content_geom.h,
		c->mon && c->mon->output && c->mon->output->name ? c->mon->output->name
														 : "-");
}

static void client_set_content_node(struct tp_client *c, bool enabled) {
	if (c->tp_content)
		tp_scene_node_set_enabled(c->tp_content, enabled);
}

static void update_fill(struct tp_client *c, bool show) {
	int32_t border = client_border_width(c);
	const float *col = c->server->settings.window_fill_color;
	/* Alpha 0 ('none') hides the empty pane. */
	if (col[3] <= 0.0f)
		show = false;
	int w = c->content_geom.w;
	int h = c->content_geom.h;
	if (w < 1 || h < 1)
		show = false;
	if (show && !c->tp_fill) {
		c->tp_fill = tp_scene_rect_create(c->tp_tree, w, h, col);
		if (c->tp_fill && c->tp_content)
			tp_scene_node_place_below(c->tp_fill, c->tp_content);
	}
	if (!c->tp_fill)
		return;
	if (show) {
		tp_scene_rect_set_color(c->tp_fill, col);
		tp_scene_rect_set_size(c->tp_fill, w, h);
		tp_scene_node_set_position(c->tp_fill, border, border, NULL, NULL);
	}
	tp_scene_node_set_enabled(c->tp_fill, show);
}

/* Chrome (tree + border + empty fill) may show before the size configure is
 * acked. App content waits for that ack so we do not paint a pre-tile buffer
 * in the corner; after ack, a matching buffer is preferred. */
static bool client_content_ready(const struct tp_client *c) {
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_surface *surf;
#endif
	if (!c)
		return false;
	if (c->content_shown)
		return true;
	if (c->await_configure)
		return false;
	struct tp_wire_surface *wire = tp_client_wire_surface(c);
	if (wire)
		return tp_wire_surface_current(wire)->buffer != NULL;
#ifndef TP_NATIVE_PRODUCTION
	surf = tp_client_surface(c);
	return surf && surf->buffer;
#else
	return false;
#endif
}

/* Chrome is up but the app surface is still off the scene. Neither scene
 * path sends frame callbacks to a surface that is not on screen, and
 * Chromium and Electron wait for one before drawing the acked size: without
 * this they never ack and only the empty fill ever shows. */
static bool client_content_pending(const struct tp_client *c) {
	return c && c->mapped && !c->content_shown &&
		   tp_client_scene_is_enabled(c);
}

#ifndef TP_NATIVE_PRODUCTION
static void send_frame_done_iter(struct tp_hw_surface *surface, int sx, int sy,
	void *data) {
	(void)sx;
	(void)sy;
	wlr_surface_send_frame_done(surface, data);
}
#endif

/* Native windows need this in production too: tp_native_frame_done answers
 * only surfaces on the scene, and deferred content is off it (B50). */
void tp_client_frame_done_pending(struct tp_monitor *m,
	const struct timespec *when) {
	if (!m || !m->server || !when)
		return;
	struct tp_client *c;
	tp_list_for_each(c, &m->server->clients, link) {
		if (c->mon != m || !client_content_pending(c))
			continue;
		if (c->wire_window)
			tp_wire_surface_frame_done(tp_client_wire_surface(c),
				(uint32_t)(when->tv_sec * 1000ull + when->tv_nsec / 1000000));
#ifndef TP_NATIVE_PRODUCTION
		else if (c->toplevel)
			wlr_xdg_surface_for_each_surface(c->toplevel->base,
			send_frame_done_iter, (void *)when);
#endif
	}
}

void tp_client_set_scene_enabled(struct tp_client *c, bool enabled) {
	if (!c)
		return;
	bool tracing = !c->shown_once || !c->content_shown || c->await_configure;
	bool before = tp_client_scene_is_enabled(c);

	if (!enabled) {
		if (c->tp_tree)
			tp_scene_node_set_enabled(c->tp_tree, false);
		client_set_content_node(c, false);
		update_fill(c, false);
		if (tracing && before)
			client_show_log(c, "hide");
		return;
	}

	/* Show correctly sized chrome immediately. */
	if (c->tp_tree)
		tp_scene_node_set_enabled(c->tp_tree, true);
	update_border(c, c->server->focused_client == c && !c->server->locked);

	bool content_ok = client_content_ready(c);
	if (!content_ok && tracing)
		client_show_log(c, "chrome (content deferred)");

	client_set_content_node(c, content_ok);
	update_fill(c, !content_ok);
	if (!c->shown_once) {
		c->shown_once = true;
		client_show_log(c, "chrome visible");
	}
	if (content_ok && !c->content_shown) {
		if (c->content_geom.w > 0 && c->content_geom.h > 0 &&
			!client_buffer_matches_place(c)) {
			tam_log_warn(
				"show: content after ack still smaller than window");
			client_show_log(c, "content visible (size mismatch)");
		} else {
			client_show_log(c, "content visible");
		}
		c->content_shown = true;
	}
}

/* Enter + preferred scale for the window's monitor even while the scene is
 * still hidden waiting for a configure ack. */
#ifndef TP_NATIVE_PRODUCTION
static void client_hint_output_scale(struct tp_client *c) {
	struct tp_hw_surface *surf = tp_client_surface(c);
	if (!surf || !c->mon || !c->mon->output)
		return;
	struct tp_hw_output *out = c->mon->output;
	wlr_surface_send_enter(surf, out);
	double scale = out->scale > 0.0 ? out->scale : 1.0;
	wlr_fractional_scale_v1_notify_scale(surf, scale);
	wlr_surface_set_preferred_buffer_scale(surf, (int32_t)ceil(scale));
	if (!c->shown_once)
		tam_log_info("show: #%u hint-scale id=%llu out=%s scale=%.2f",
			++show_seq, (unsigned long long)c->id,
			out->name ? out->name : "-", scale);
}
#endif

void tp_client_raise_scene(struct tp_client *c) {
	if (!c)
		return;
	if (c->tp_tree)
		tp_scene_node_raise_to_top(c->tp_tree);
}

static void client_reparent_layer(struct tp_client *c, enum tp_layer layer) {
	if (c->tp_tree)
		tp_scene_node_reanchor(c->tp_tree, c->server, layer,
			TP_SCENE_ANCHOR_AFTER);
}

/* Keep a new popup on its window's monitor. The box is in the root
 * toplevel's surface coordinates: the scene places the window's
 * geometry at c->geom, so its surface origin is c->geom minus the
 * geometry offset. A fullscreen window covers the bars, so it gets the
 * whole monitor. */
#ifndef TP_NATIVE_PRODUCTION
static void popup_unconstrain(struct tp_hw_xdg_popup *popup) {
	struct tp_client *c = popup_client(popup);
	if (!c || !c->mon)
		return;
	if (c->mon->arrange_dirty)
		tp_arrange_flush(c->server);
	struct tp_rect r = c->fullscreen ? c->mon->area : c->mon->usable;
	struct tp_rect g = {.x = c->toplevel->base->geometry.x,
		.y = c->toplevel->base->geometry.y,
		.w = c->toplevel->base->geometry.width,
		.h = c->toplevel->base->geometry.height};
	struct tp_rect box = {
		.x = r.x - (c->content_geom.x - g.x),
		.y = r.y - (c->content_geom.y - g.y),
		.w = r.w,
		.h = r.h,
	};
	wlr_xdg_popup_unconstrain_from_box(popup,
		&(struct tp_hw_box){.x = box.x, .y = box.y,
			.width = box.w, .height = box.h});
	struct tp_rect got = {.x = popup->scheduled.geometry.x,
		.y = popup->scheduled.geometry.y,
		.w = popup->scheduled.geometry.width,
		.h = popup->scheduled.geometry.height};
	tam_log_debug("popup on %s: box %d,%d %dx%d, placed %d,%d %dx%d",
				  c->mon->output->name, box.x, box.y, box.w, box.h,
				  got.x, got.y, got.w, got.h);
}

static void popup_commit(struct tp_listener *l, void *data) {
	struct tp_popup *p = tp_container_of(l, p, commit);
	if (p->popup->base->initial_commit) {
		popup_unconstrain(p->popup);
		wlr_xdg_surface_schedule_configure(p->popup->base);
	}
}

/* xdg_popup.reposition gives new rules; wlroots configures them on the
 * next idle, so unconstrain them first. GTK 4 repositions a popover once
 * it knows its size (B7). */
static void popup_reposition(struct tp_listener *l, void *data) {
	struct tp_popup *p = tp_container_of(l, p, reposition);
	popup_unconstrain(p->popup);
}

static void popup_destroy(struct tp_listener *l, void *data) {
	struct tp_popup *p = tp_container_of(l, p, destroy);
	tp_list_remove(&p->commit.link);
	tp_list_remove(&p->reposition.link);
	tp_list_remove(&p->destroy.link);
	if (p->tp_tree) {
		tp_scene_node_destroy(p->tp_tree);
		p->tp_tree = NULL;
	}
	free(p);
}

static void on_new_popup(struct tp_listener *l, void *data) {
	struct tp_hw_xdg_popup *popup = data;
	if (!popup->parent)
		return; /* layer-shell attaches its own popups in src/layer.c */
	struct tp_hw_xdg_surface *parent =
		wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	if (!parent || !parent->data)
		return;

	struct tp_popup *p = calloc(1, sizeof(*p));
	if (!p)
		return;
	p->popup = popup;
	struct tp_client *c = popup_client(popup);
	if (!c || !c->tp_popups) {
		free(p); /* layer-shell chains are handled in src/layer.c */
		return;
	}
	/* A nested popup goes under its parent popup's tree, since its
	 * geometry is relative to that popup (wlroots scene_xdg_surface). */
	struct tp_scene_node *parent_tree =
		parent->role == WLR_XDG_SURFACE_ROLE_POPUP
			? tp_scene_node_parent(parent->data)
			: c->tp_popups;
	struct tp_scene_node *tree =
		parent_tree ? tp_scene_tree_create(parent_tree) : NULL;
	struct tp_scene_node *surface = tree ? tp_scene_surface_create(tree) : NULL;
	if (!surface || !tp_scene_surface_bind_xdg(surface, popup->base)) {
		tp_scene_node_destroy(tree);
		free(p);
		return;
	}
	tp_scene_node_set_data(tree, c);
	tp_scene_node_set_data(surface, c);
	p->tp_tree = tree;
	popup->base->data = surface;
	p->commit.notify = popup_commit;
	tp_signal_add(&popup->base->surface->events.commit, &p->commit);
	p->reposition.notify = popup_reposition;
	tp_signal_add(&popup->events.reposition, &p->reposition);
	p->destroy.notify = popup_destroy;
	tp_signal_add(&popup->events.destroy, &p->destroy);
}

/* ---- toplevels ---- */

/* Give a floating window with no usable size half its monitor, at least
 * the minimum. Returns whether it changed the size. */
#endif
static void half_monitor_size(struct tp_client *c) {
	int32_t w = c->mon->usable.w / 2;
	int32_t h = c->mon->usable.h / 2;
	c->float_geom.w = w < TP_FLOAT_MIN_W ? TP_FLOAT_MIN_W : w;
	c->float_geom.h = h < TP_FLOAT_MIN_H ? TP_FLOAT_MIN_H : h;
}

static bool default_float_size(struct tp_client *c) {
	if (c->float_geom.w >= TP_FLOAT_MIN_W && c->float_geom.h >= TP_FLOAT_MIN_H)
		return false;
	half_monitor_size(c);
	return true;
}

static bool float_on_monitor(const struct tp_client *c) {
	struct tp_rect r = c->float_geom, u = c->mon->usable;
	return r.x < u.x + u.w && r.x + r.w > u.x && r.y < u.y + u.h &&
		   r.y + r.h > u.y;
}

/* Centre the floating place on the window's monitor. */
static void center_float(struct tp_client *c) {
	c->float_geom.x = c->mon->usable.x + (c->mon->usable.w - c->float_geom.w) / 2;
	c->float_geom.y = c->mon->usable.y + (c->mon->usable.h - c->float_geom.h) / 2;
}

/* Put the window in its layer and tell it whether its edges are tiled, so
 * it draws square corners and no shadows when tiled. */
static void apply_floating(struct tp_client *c) {
#ifndef TP_NATIVE_PRODUCTION
	const uint32_t all = TP_HW_EDGE_TOP | TP_HW_EDGE_BOTTOM | TP_HW_EDGE_LEFT |
						 TP_HW_EDGE_RIGHT;
#endif
	client_reparent_layer(c, client_layer(c));
#ifndef TP_NATIVE_PRODUCTION
	if (c->toplevel) {
		wlr_xdg_toplevel_set_tiled(c->toplevel, c->floating ? 0 : all);
		tp_decoration_update(c);
	}
#endif
}

/* Set the fullscreen flag, tell the client, and move the window to the
 * matching layer. The caller arranges. */
static void apply_fullscreen(struct tp_client *c, bool fullscreen) {
	c->fullscreen = fullscreen;
#ifndef TP_NATIVE_PRODUCTION
	if (c->toplevel)
		wlr_xdg_toplevel_set_fullscreen(c->toplevel, fullscreen);
	tp_foreign_toplevel_set_fullscreen(c, fullscreen);
#endif
	client_reparent_layer(c, client_layer(c));
}

void tp_client_apply_map(struct tp_client *c, struct tp_rect initial_geom,
						 bool default_floating, bool request_fullscreen) {
	struct tp_server *s = c->server;
	const char *app_id = tp_client_app_id(c);
	const char *title = tp_client_title(c);

	struct tp_rule_result rule = {0};
	if (s->lua)
		tp_lua_eval_rules(s->lua, app_id, title, &rule);

	c->mapped = true;
	struct tp_monitor *mon = s->selmon;
	if (rule.has_monitor) {
		struct tp_monitor *target = tp_monitor_by_name(s, rule.monitor);
		if (target)
			mon = target;
		else
			tam_log_warn(
				"window rule: monitor '%s' not found, using active monitor",
				rule.monitor);
	}
	tp_client_attach(c, mon, 0);

	if (c->mon && !tp_tagview_current(&c->mon->view) && !rule.has_tags) {
		struct tp_monitor *target = tp_desktop_output(s, 0);
		if (target)
			tp_client_attach(c, target, 0);
	}
	if (rule.has_tags)
		c->tags = rule.tags;
	else {
		tp_tags_t shown = c->mon ? tp_tagview_current(&c->mon->view) : 0;
		c->tags = shown ? shown : tp_tag_mask(1);
	}

	c->geom = c->float_geom = c->content_geom =
		(struct tp_rect){0, 0, initial_geom.w, initial_geom.h};
	c->floating = default_floating;
	if (rule.has_floating)
		c->floating = rule.floating;
	if (rule.has_scratchpad && rule.scratchpad) {
		c->scratchpad = true;
		c->scratchpad_visible = false;
		c->floating = true;
	}

	if (rule.has_size) {
		c->float_geom.w = rule.width;
		c->float_geom.h = rule.height;
	} else if (c->floating && c->mon) {
		default_float_size(c);
	} else if (c->mon) {
		/* Where Meta+V first floats a window that opened tiled: half its
		 * monitor, centred (B9, Fred's choice). */
		half_monitor_size(c);
	}

	if (c->mon) {
		if (rule.pos_mode == TP_RULE_POS_COORDS) {
			c->float_geom.x = c->mon->usable.x + rule.x;
			c->float_geom.y = c->mon->usable.y + rule.y;
		} else {
			center_float(c);
		}
	}
	apply_floating(c);
	/* A program may ask for fullscreen before it maps; on_unmap cleared
	 * the flag, so a remap follows the client's current request too. */
	if (request_fullscreen)
		apply_fullscreen(c, true);

	bool focus_now = tp_client_visible(c) && c->mon == s->selmon;
	tp_list_insert(&s->clients, &c->link);
	if (focus_now)
		tp_list_insert(&s->focus_stack, &c->flink);
	else
		tp_list_insert(s->focus_stack.prev, &c->flink);
	tp_arrange_all(c->server);
	tp_visuals_notify_client_open(s, c);
#ifndef TP_NATIVE_PRODUCTION
	tp_foreign_toplevel_map(c);
#endif
	tp_events_emit_window(s, TP_EVENT_WINDOW_OPEN, c, false);
	if (focus_now)
		tp_focus(s, c);
	tp_idle_update_inhibit(s);
	tam_log_debug("window mapped: %s (xdg), tags 0x%x, %s",
				  app_id ? app_id : "(no app id)", c->tags,
				  c->floating ? "floating" : "tiled");
	client_show_log(c, c->floating ? "mapped (floating)" : "mapped (tiled)");
}

void tp_client_apply_unmap(struct tp_client *c) {
	struct tp_server *s = c->server;
	bool had_focus = tp_focused(s) == c;

	tp_visuals_notify_client_close(s, c);
	c->mapped = false;
	c->await_configure = 0;
	c->shown_once = false;
	c->content_shown = false;
	tp_presentations_client_finish(c);
	tp_client_set_scene_enabled(c, false);
	c->fullscreen = false;
	c->wire_active = false;
	c->pinned = false;
	c->scratchpad = false;
	c->scratchpad_visible = false;
#ifndef TP_NATIVE_PRODUCTION
	tp_foreign_toplevel_unmap(c);
#endif
	if (had_focus)
		s->focused_client = NULL;
	tp_pointer_cancel_grab(s, c);
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
			if (m->focus[i] == c)
				m->focus[i] = NULL;
		}
		tp_monitor_forget(m, c);
	}
	tp_monitors_forget_parked(s, c);
	tp_list_remove(&c->link);
	tp_list_remove(&c->flink);
	tp_list_init(&c->link);
	tp_list_init(&c->flink);
	tp_arrange_all(c->server);
	tp_idle_update_inhibit(s);
	tp_events_emit_window(s, TP_EVENT_WINDOW_CLOSE, c, false);
	if (had_focus) {
		tp_focus_refresh(s);
		if (!s->focused_client)
			tp_events_emit_window(s, TP_EVENT_WINDOW_FOCUS, NULL, false);
	}
}

void tp_client_native_configured(struct tp_client *c, uint32_t serial) {
	if (c && c->mapped && !c->content_shown && c->await_configure == UINT32_MAX)
		c->await_configure = serial;
}

void tp_client_native_commit(struct tp_client *c) {
	const struct tp_wire_window_state *state = tp_wire_window_current(c->wire_window);
	if (c->await_configure && c->await_configure != UINT32_MAX &&
		(int32_t)(state->serial - c->await_configure) >= 0)
		c->await_configure = 0;
	if (tp_client_visible(c) && tp_client_scene_is_enabled(c) && !c->content_shown)
		tp_client_set_scene_enabled(c, true);
	if (client_content_pending(c) && c->mon && c->mon->output)
		tp_monitor_schedule_frame(c->mon);
}

#ifndef TP_NATIVE_PRODUCTION
static void on_commit(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, commit);
	/* The first commit asks for a configure; 0x0 lets the client choose
	 * until the layout places it. */
	if (c->toplevel->base->initial_commit) {
		wlr_xdg_toplevel_set_size(c->toplevel, 0, 0);
		tp_decoration_update(c);
		client_show_log(c, "initial-commit");
		client_hint_output_scale(c);
		return;
	}
	/* Clients may ack only the newest configure (a later activated or
	 * tiled configure supersedes the size one), so any serial at or after
	 * the awaited one clears the wait. */
	if (c->await_configure &&
		(int32_t)(c->toplevel->base->current.configure_serial -
				  c->await_configure) >= 0) {
		client_show_log(c, "configure-acked");
		c->await_configure = 0;
	}
	/* Chrome may already be up; promote content when the buffer fills the
	 * window (never show a small buffer in a large frame). */
	if (tp_client_visible(c) && tp_client_scene_is_enabled(c) &&
		!c->content_shown && client_content_ready(c))
		tp_client_set_scene_enabled(c, true);
	else if (tp_client_visible(c) && !tp_client_scene_is_enabled(c))
		tp_client_set_scene_enabled(c, true);
	/* Still deferred and asking for a frame: run one on its monitor so
	 * tp_client_frame_done_pending answers it. Idle clients ask for none. */
	struct tp_hw_surface *surf = c->toplevel->base->surface;
	if (client_content_pending(c) && c->mon && c->mon->output && surf &&
		!tp_list_empty(&surf->current.frame_callback_list))
		tp_monitor_schedule_frame(c->mon);
}

static void on_map(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, map);
	struct tp_rect g = {.x = c->toplevel->base->geometry.x,
		.y = c->toplevel->base->geometry.y,
		.w = c->toplevel->base->geometry.width,
		.h = c->toplevel->base->geometry.height};
	/* Dialogs and fixed-size windows float, as in every tiling manager. */
	bool def_float = c->toplevel->parent != NULL ||
					 (c->toplevel->current.min_width > 0 &&
					  c->toplevel->current.min_width ==
						  c->toplevel->current.max_width &&
					  c->toplevel->current.min_height ==
						  c->toplevel->current.max_height);
	tp_client_apply_map(c, (struct tp_rect){0, 0, g.w, g.h}, def_float,
						c->toplevel->requested.fullscreen);
}

static void on_unmap(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, unmap);
	tp_client_apply_unmap(c);
}

static void on_destroy(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, destroy);
	tp_client_destroy_scene(c);
	tp_decoration_detach_client(c);
	tp_foreign_toplevel_unmap(c);
	if (c->server->focused_client == c)
		c->server->focused_client = NULL;
	tp_list_remove(&c->map.link);
	tp_list_remove(&c->unmap.link);
	tp_list_remove(&c->commit.link);
	tp_list_remove(&c->destroy.link);
	tp_list_remove(&c->request_fullscreen.link);
	tp_list_remove(&c->request_maximize.link);
	tp_list_remove(&c->set_title.link);
	tp_list_remove(&c->set_app_id.link);
	free(c->home_output);
	free(c);
}

static void on_set_title(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, set_title);
	tp_foreign_toplevel_update_info(c);
}

static void on_set_app_id(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, set_app_id);
	tp_foreign_toplevel_update_info(c);
}

static void on_request_fullscreen(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, request_fullscreen);
	if (c->mapped)
		tp_client_set_fullscreen(c, c->toplevel->requested.fullscreen);
	else if (c->toplevel->base->initialized)
		wlr_xdg_surface_schedule_configure(c->toplevel->base);
}

static void on_request_maximize(struct tp_listener *l, void *data) {
	struct tp_client *c = tp_container_of(l, c, request_maximize);
	/* Tiled windows have no maximized state; the protocol still wants an
	 * answer. */
	if (c->toplevel->base->initialized)
		wlr_xdg_surface_schedule_configure(c->toplevel->base);
}

#endif
bool tp_client_create_scene(struct tp_client *c, struct tp_hw_surface *surface) {
	tp_list_init(&c->presentations);
	c->tp_tree = tp_scene_tree_anchor(c->server, TP_LAYER_TILE,
		TP_SCENE_ANCHOR_AFTER);
	if (!c->tp_tree)
		return false;
#ifndef TP_NATIVE_PRODUCTION
	c->tp_content = c->wire_window ? tp_scene_tree_create(c->tp_tree) :
		tp_scene_surface_create(c->tp_tree);
#else
	c->tp_content = tp_scene_tree_create(c->tp_tree);
#endif
	c->tp_popups = tp_scene_tree_create(c->tp_tree);
	if (!c->tp_content || !c->tp_popups) {
		tp_client_destroy_scene(c);
		return false;
	}
#ifndef TP_NATIVE_PRODUCTION
	bool ok = c->wire_window || (surface
		? tp_scene_surface_bind(c->tp_content, surface)
		: tp_scene_surface_bind_xdg(c->tp_content, c->toplevel->base));
	if (!ok) {
		tp_client_destroy_scene(c);
		return false;
	}
#endif
	tp_scene_node_set_data(c->tp_tree, c);
	tp_scene_node_set_data(c->tp_content, c);
	tp_scene_node_set_data(c->tp_popups, c);
	tp_scene_node_set_enabled(c->tp_tree, false);
	return true;
}

void tp_client_destroy_scene(struct tp_client *c) {
	if (c->tp_tree) {
		tp_presentations_client_finish(c);
		tp_scene_node_destroy(c->tp_tree);
	}
	c->tp_tree = c->tp_content = c->tp_popups = c->tp_fill = NULL;
	for (size_t i = 0; i < 4; i++)
		c->tp_border[i] = NULL;
}

struct tp_client *tp_client_create_native(struct tp_server *s, struct tp_wire_window *window) {
	struct tp_client *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->id = ++s->next_client_id;
	c->server = s;
	c->wire_window = window;
	tp_list_init(&c->link);
	tp_list_init(&c->flink);
	if (tp_client_create_scene(c, NULL))
		return c;
	free(c);
	return NULL;
}

void tp_client_destroy_native(struct tp_client *c) {
	if (c->mapped)
		tp_client_apply_unmap(c);
	tp_client_clear_home(c);
	tp_client_destroy_scene(c);
	free(c);
}

#ifndef TP_NATIVE_PRODUCTION
static void on_new_toplevel(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, new_toplevel);
	struct tp_hw_xdg_toplevel *toplevel = data;

	struct tp_client *c = calloc(1, sizeof(*c));
	if (!c) {
		tam_log_error("new window: out of memory");
		return;
	}
	c->id = ++s->next_client_id;
	c->server = s;
	c->toplevel = toplevel;
	if (!tp_client_create_scene(c, NULL)) {
		tam_log_error("new window: cannot create scene tree");
		free(c);
		return;
	}
	toplevel->base->data = c->tp_content;
	tp_list_init(&c->link);
	tp_list_init(&c->flink);

	struct tp_hw_surface *surface = toplevel->base->surface;
	c->map.notify = on_map;
	tp_signal_add(&surface->events.map, &c->map);
	c->unmap.notify = on_unmap;
	tp_signal_add(&surface->events.unmap, &c->unmap);
	c->commit.notify = on_commit;
	tp_signal_add(&surface->events.commit, &c->commit);
	c->destroy.notify = on_destroy;
	tp_signal_add(&toplevel->events.destroy, &c->destroy);
	c->request_fullscreen.notify = on_request_fullscreen;
	tp_signal_add(&toplevel->events.request_fullscreen, &c->request_fullscreen);
	c->request_maximize.notify = on_request_maximize;
	tp_signal_add(&toplevel->events.request_maximize, &c->request_maximize);
	c->set_title.notify = on_set_title;
	tp_signal_add(&toplevel->events.set_title, &c->set_title);
	c->set_app_id.notify = on_set_app_id;
	tp_signal_add(&toplevel->events.set_app_id, &c->set_app_id);
}

void tp_clients_init(struct tp_server *s) {
	s->new_toplevel.notify = on_new_toplevel;
	tp_signal_add(&s->xdg_shell->events.new_toplevel, &s->new_toplevel);
	s->new_popup.notify = on_new_popup;
	tp_signal_add(&s->xdg_shell->events.new_popup, &s->new_popup);
}

#endif
void tp_clients_finish(struct tp_server *s) {
#ifndef TP_NATIVE_PRODUCTION
	if (s->new_toplevel.notify)
		tp_list_remove(&s->new_toplevel.link);
	if (s->new_popup.notify)
		tp_list_remove(&s->new_popup.link);
	s->new_toplevel.notify = s->new_popup.notify = NULL;
#endif
	s->focused_client = NULL;
}

/* ---- operations ---- */

#ifndef TP_NATIVE_PRODUCTION
struct tp_hw_surface *tp_client_surface(const struct tp_client *c) {
	if (!c || !c->toplevel)
		return NULL;
	return c->toplevel->base->surface;
}
#endif

const char *tp_client_app_id(const struct tp_client *c) {
	if (c && c->wire_window)
		return tp_wire_window_current(c->wire_window)->app_id;
#ifndef TP_NATIVE_PRODUCTION
	return (c && c->toplevel) ? c->toplevel->app_id : NULL;
#else
	return NULL;
#endif
}

const char *tp_client_title(const struct tp_client *c) {
	if (c && c->wire_window)
		return tp_wire_window_current(c->wire_window)->title;
#ifndef TP_NATIVE_PRODUCTION
	return (c && c->toplevel) ? c->toplevel->title : NULL;
#else
	return NULL;
#endif
}

int tp_client_pid(const struct tp_client *c) {
	if (!c)
		return 0;
	if (c->wire_window)
		return tp_wire_window_pid(c->wire_window);
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_surface *surf = tp_client_surface(c);
	if (!surf || !surf->resource)
		return 0;
	struct tp_hw_client *cl = wl_resource_get_client(surf->resource);
	if (!cl)
		return 0;
	pid_t pid = 0;
	wl_client_get_credentials(cl, &pid, NULL, NULL);
	return (int)pid;
#else
	return 0;
#endif
}

static int32_t client_border_width(const struct tp_client *c) {
	int32_t width = c->server->settings.border_width;
	if (c->fullscreen || c->geom.w <= 2 * width || c->geom.h <= 2 * width)
		return 0;
	return width;
}

static void update_border(struct tp_client *c, bool active) {
	const float *col = active ? c->server->settings.border_color_focused
							  : c->server->settings.border_color_unfocused;
	int32_t b = client_border_width(c);
	bool show = tp_client_has_scene(c) && b > 0 && tp_client_visible(c) &&
				col[3] > 0.0f;
	struct tp_rect edges[4] = {
		{0, 0, c->geom.w, b}, {0, c->geom.h - b, c->geom.w, b},
		{0, b, b, c->geom.h - 2 * b},
		{c->geom.w - b, b, b, c->geom.h - 2 * b},
	};
	for (size_t i = 0; i < 4; i++) {
		struct tp_rect edge = edges[i];
		if (show && !c->tp_border[i]) {
			c->tp_border[i] =
				tp_scene_rect_create(c->tp_tree, edge.w, edge.h, col);
			if (c->tp_border[i])
				tp_scene_node_lower_to_bottom(c->tp_border[i]);
		}
		if (!c->tp_border[i])
			continue;
		if (show) {
			tp_scene_rect_set_color(c->tp_border[i], col);
			tp_scene_rect_set_size(c->tp_border[i], edge.w, edge.h);
			tp_scene_node_set_position(c->tp_border[i], edge.x, edge.y, NULL,
				NULL);
		}
		tp_scene_node_set_enabled(c->tp_border[i], show);
	}
}

void tp_client_set_activated(struct tp_client *c, bool activated) {
	if (!c)
		return;
	update_border(c, activated);
	if (c->wire_window && c->wire_active != activated) {
		c->wire_active = activated;
		configure_native(c);
	}
#ifndef TP_NATIVE_PRODUCTION
	if (c->toplevel)
		wlr_xdg_toplevel_set_activated(c->toplevel, activated);
#endif
}

bool tp_client_visible_on(const struct tp_client *c, const struct tp_monitor *m) {
	if (!c || !c->mapped || !m || m->desktop_index == UINT_MAX)
		return false;
	if (c->scratchpad)
		return c->mon == m && c->scratchpad_visible;
	if (c->floating && c->pinned)
		return c->mon == m;
	return tp_tags_visible(c->tags, &m->view);
}

bool tp_client_visible(const struct tp_client *c) {
	return c && tp_client_visible_on(c, c->mon);
}

void tp_client_present_on(struct tp_client *c, struct tp_monitor *m) {
	if (!tp_client_visible_on(c, m) || c->mon == m)
		return;
	struct tp_monitor *old = c->mon;
	if (old) {
		struct tp_rect presentation = tp_presentation_geometry(c, m);
		if (c->floating && !c->fullscreen && presentation.w > 0 && presentation.h > 0)
			c->float_geom = presentation;
		else
			tp_client_carry_float(c, old->usable, m->usable);
		tp_arrange(old);
	}
	c->mon = m;
#ifndef TP_NATIVE_PRODUCTION
	tp_foreign_toplevel_set_output(c, m->output);
#endif
	tp_arrange(m);
}

void tp_client_place(struct tp_client *c, struct tp_rect box) {
	struct tp_rect old_geom = c->geom;
	c->geom = box;
	int32_t border = client_border_width(c);
	struct tp_rect content = tp_rect_inset(box, border);
	bool resized = content.w != c->content_geom.w ||
				   content.h != c->content_geom.h;
	c->content_geom = content;
	if (c->tp_tree) {
		tp_scene_node_set_position(c->tp_tree, box.x, box.y, NULL, NULL);
		if (c->tp_content)
			tp_scene_node_set_position(c->tp_content, border, border, NULL,
				NULL);
		if (c->tp_popups)
			tp_scene_node_set_position(c->tp_popups, border, border, NULL,
				NULL);
		update_border(c, c->server->focused_client == c && !c->server->locked);
	}
	if (c->mapped && tp_client_visible(c))
		tp_visuals_notify_client_move(c->server, c, old_geom, box);
	if (c->wire_window) {
		const struct tp_wire_window_state *state = tp_wire_window_current(c->wire_window);
		if (!c->content_shown && resized &&
			(state->configured_width != content.w || state->configured_height != content.h))
			c->await_configure = UINT32_MAX;
		configure_native(c);
#ifndef TP_NATIVE_PRODUCTION
	} else if (resized && c->toplevel) {
		/* Each size request costs the client a configure and a redraw, so
		 * send one only when the size really changes. On first show, hide
		 * until ack so the pre-tile buffer is not painted in the corner;
		 * live resizes keep the current buffer visible. */
		uint32_t serial =
			wlr_xdg_toplevel_set_size(c->toplevel, content.w, content.h);
		if (serial && !c->content_shown) {
			c->await_configure = serial;
			client_show_log(c, "place-configure (await ack)");
		} else if (!c->shown_once) {
			client_show_log(c, "place");
		}
#endif
	} else if (!c->shown_once) {
		client_show_log(c, "place");
	}
#ifndef TP_NATIVE_PRODUCTION
	client_hint_output_scale(c);
#endif
	/* Resize invalidates a pending first content show until the new buffer
	 * matches; chrome stays up. */
	if (resized && c->content_shown && !client_buffer_matches_place(c)) {
		/* Live resize: keep prior content visible (compositor stretch) rather
		 * than flashing empty. content_shown stays set. */
	}
	tp_presentations_schedule(c->server);
}

void tp_client_close(struct tp_client *c) {
	if (!c)
		return;
	if (c->wire_window)
		tp_wire_window_close(c->wire_window);
#ifndef TP_NATIVE_PRODUCTION
	else if (c->toplevel)
		wlr_xdg_toplevel_send_close(c->toplevel);
#endif
}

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
	if (!c->scratchpad && tags == c->tags)
		return;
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
	if (!float_on_monitor(c)) {
		/* A window that mapped with no monitor has no floating place
		 * yet: treat it as a first float (B9). */
		half_monitor_size(c);
		center_float(c);
	} else if (default_float_size(c)) {
		center_float(c);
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
	apply_floating(c);
	tp_arrange_all(c->server);
}

void tp_client_set_fullscreen(struct tp_client *c, bool fullscreen) {
	tp_pointer_cancel_grab(c->server, c);
	apply_fullscreen(c, fullscreen);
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
	center_float(c);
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
		apply_fullscreen(c, false);
	if (!c->floating) {
		c->floating = true;
		ensure_float_geom(c);
		apply_floating(c);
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

	if (old)
		tp_client_carry_float(c, old->usable, m->usable);
	tp_client_attach(c, m, tp_tagview_current(&m->view));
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
#ifndef TP_NATIVE_PRODUCTION
	tp_foreign_toplevel_set_output(c, m ? m->output : NULL);
#endif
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
