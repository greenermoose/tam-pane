/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Cursor motion, buttons, scrolling, and keyboard focus on pointer input. */
#include "tam-pane/bindings.h"
#include "tam-pane/client.h"
#include "tam-pane/cursor.h"
#include "tam-pane/focus.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/scene.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/nested.h"
#include "tam-pane/presentation.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/xcursor.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/spawn.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <time.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif
#include "tam-pane/output_layout.h"
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_seat.h>
#include <wlr/util/edges.h>
#endif

/* P6 0.7.13: cursor images come from tam-pane's own Xcursor loader,
 * sized for the maximum scale across enabled outputs. A failed load
 * keeps the current image (like wlroots on a missing entry); only a
 * bogus TAM_PANE_XCURSOR value fails the call. */
static float max_output_scale(struct tp_server *s) {
	float best = 1.0f;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->disabled || !m->output)
			continue;
		if (m->output->scale > best)
			best = m->output->scale;
	}
	return tp_xcursor_clamp_scale(best);
}

static bool set_cursor_named(struct tp_server *s, const char *name) {
	if (!tp_xcursor_env_valid(NULL))
		return false;
	if (!name)
		name = "default";
	float scale = max_output_scale(s);
	/* P6 0.7.45: empty-desktop motion used to reload+upload every
	 * event. Skip when this named image is already on the cursor. */
	if (s->cursor_named_live && s->cursor_named_live_name &&
		strcmp(s->cursor_named_live_name, name) == 0 &&
		s->cursor_named_live_scale == scale)
		return true;
	if (tp_xcursor_set_named_with_scale(s->allocator, s->cursor,
			tp_settings_cursor_theme(&s->settings),
			s->settings.cursor_size, name, scale) != 0) {
		tam_log_warn("tam xcursor: cannot load '%s'; "
			"keeping current cursor", name);
		return true;
	}
	s->cursor_named_live = true;
	s->cursor_named_live_name = name;
	s->cursor_named_live_scale = scale;
	return true;
}

/* Re-load the current cursor image at the current maximum output scale.
 * Called when outputs arrive, leave, or change scale; a no-op during a
 * pointer grab so the grab cursor survives the reload. */
void tp_pointer_refresh_cursor(struct tp_server *s) {
	if (!s || !s->cursor)
		return;
	if (s->grab.mode != TP_GRAB_NONE || tp_native_has_client_cursor(s))
		return;
	const char *name = s->cursor_shape_name ?
		s->cursor_shape_name : "default";
	(void)set_cursor_named(s, name);
}

void tp_pointer_set_shape(struct tp_server *s, uint32_t shape) {
	const char *name = shape ? tp_hw_cursor_shape_v1_name(shape) : "default";
	if (name) {
		s->cursor_shape_name = name;
		(void)set_cursor_named(s, name);
	}
}

void tp_pointer_invalidate_named_cursor(struct tp_server *s) {
	if (!s)
		return;
	s->cursor_named_live = false;
	s->cursor_named_live_name = NULL;
	s->cursor_named_live_scale = 0.0f;
}

static const char *resize_cursor_name(uint32_t edges) {
	if ((edges & TP_HW_EDGE_TOP) && (edges & TP_HW_EDGE_LEFT))
		return "nw-resize";
	if ((edges & TP_HW_EDGE_TOP) && (edges & TP_HW_EDGE_RIGHT))
		return "ne-resize";
	if ((edges & TP_HW_EDGE_BOTTOM) && (edges & TP_HW_EDGE_LEFT))
		return "sw-resize";
	return "se-resize";
}

void tp_pointer_refocus_now(struct tp_server *s) {
	tp_pointer_refocus(s, (uint32_t)tam_monotonic_ms());
}

void tp_pointer_refocus(struct tp_server *s, uint32_t time_msec) {
	if (tp_native_pointer_motion(s, time_msec) || s->grab.mode != TP_GRAB_NONE)
		return;
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_surface *surface = NULL;
	double sx = 0, sy = 0;
	tp_client_at(s, s->cursor->x, s->cursor->y, &surface, &sx, &sy);
	if (!surface) {
		if (s->seat->drag) {
			wlr_seat_pointer_notify_clear_focus(s->seat);
			return;
		}
		s->cursor_shape_name = "default";
		(void)set_cursor_named(s, "default");
		wlr_seat_pointer_clear_focus(s->seat);
		return;
	}
	wlr_seat_pointer_notify_enter(s->seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(s->seat, time_msec, sx, sy);
#else
	s->cursor_shape_name = "default";
	(void)set_cursor_named(s, "default");
#endif
}

static void update_drop_preview(struct tp_server *s);

void tp_pointer_cancel_grab(struct tp_server *s, struct tp_client *c) {
	if (s->grab.mode == TP_GRAB_NONE)
		return;
	if (c && s->grab.client != c)
		return;
	if (s->grab.move_outline)
		tp_scene_node_destroy(s->grab.move_outline);
	if (s->grab.drop_preview)
		tp_scene_node_destroy(s->grab.drop_preview);
	s->grab = (struct tp_pointer_grab){0};
	if (s->cursor) {
		s->cursor_shape_name = "default";
		(void)set_cursor_named(s, "default");
	}
#ifndef TP_NATIVE_PRODUCTION
	if (s->stopping || !s->cursor || !s->seat)
#else
	if (s->stopping || !s->cursor)
#endif
		return;
	tp_pointer_refocus_now(s);
}

static void update_grab(struct tp_server *s) {
	struct tp_pointer_grab *g = &s->grab;
	struct tp_client *c = g->client;
	if (!c || !c->mapped) {
		tp_pointer_cancel_grab(s, NULL);
		return;
	}

	double dx = s->cursor->x - g->start_x;
	double dy = s->cursor->y - g->start_y;

	if (g->mode == TP_GRAB_MOVE) {
		if (g->tiled) {
			if (g->move_outline)
				tp_scene_node_set_position(g->move_outline,
					g->start_geom.x + (int32_t)dx,
					g->start_geom.y + (int32_t)dy, NULL, NULL);
			update_drop_preview(s);
			return;
		}
		c->float_geom.x = g->start_geom.x + (int32_t)dx;
		c->float_geom.y = g->start_geom.y + (int32_t)dy;
		struct tp_monitor *m = tp_monitor_at(s, s->cursor->x, s->cursor->y);
		if (m && m != c->mon) {
			/* The window follows the pointer, so its place is not carried
			 * over; it takes the new monitor's view and focus slot. */
			struct tp_monitor *old = c->mon;
			tp_client_attach(c, m, tp_tagview_current(&m->view));
			tp_client_clear_home(c);
			m->focus[tp_tags_slot(tp_tagview_current(&m->view))] = c;
			tp_client_place(c, c->float_geom);
			if (old)
				tp_arrange(old);
			tp_arrange(m);
			return;
		}
		tp_client_place(c, c->float_geom);
		return;
	}

	if (g->tiled) {
		if (!c->mon) {
			tp_pointer_cancel_grab(s, NULL);
			return;
		}
		struct tp_layout *layout = tp_monitor_layout(c->mon);
		if (!tp_layout_drag_valid(&g->drag, layout)) {
			/* The layout changed or freed a node since the drag began, so
			 * restart from here against the layout as it is now. */
			if (c->mon->arrange_dirty)
				tp_arrange_flush(s);
			if (!tp_layout_drag_begin(layout, c, s->cursor->x, s->cursor->y,
									  &g->drag)) {
				tp_pointer_cancel_grab(s, NULL);
				return;
			}
			g->start_x = s->cursor->x;
			g->start_y = s->cursor->y;
			return;
		}
		if (tp_layout_drag_update(&g->drag, dx, dy))
			tp_arrange(c->mon);
		return;
	}

	struct tp_rect r = g->start_geom;
	int32_t ix = (int32_t)dx, iy = (int32_t)dy;
	if (g->edges & TP_HW_EDGE_LEFT) {
		int32_t right = r.x + r.w;
		r.w -= ix;
		if (r.w < TP_FLOAT_MIN_W)
			r.w = TP_FLOAT_MIN_W;
		r.x = right - r.w;
	} else if (g->edges & TP_HW_EDGE_RIGHT) {
		r.w += ix;
		if (r.w < TP_FLOAT_MIN_W)
			r.w = TP_FLOAT_MIN_W;
	}
	if (g->edges & TP_HW_EDGE_TOP) {
		int32_t bottom = r.y + r.h;
		r.h -= iy;
		if (r.h < TP_FLOAT_MIN_H)
			r.h = TP_FLOAT_MIN_H;
		r.y = bottom - r.h;
	} else if (g->edges & TP_HW_EDGE_BOTTOM) {
		r.h += iy;
		if (r.h < TP_FLOAT_MIN_H)
			r.h = TP_FLOAT_MIN_H;
	}
	c->float_geom = r;
	tp_client_place(c, c->float_geom);
}

static void after_motion(struct tp_server *s, uint32_t time_msec) {
	struct tp_monitor *m = tp_monitor_at(s, s->cursor->x, s->cursor->y);
	if (m)
		s->selmon = m;
	if (s->grab.mode != TP_GRAB_NONE) {
		update_grab(s);
		return;
	}
	if (s->settings.focus_follows_mouse && !s->locked && !tp_native_drag_active(s) &&
#ifndef TP_NATIVE_PRODUCTION
		!wlr_seat_pointer_has_grab(s->seat) && s->seat->pointer_state.button_count == 0) {
#else
		!tp_native_pointer_busy(s)) {
#endif
		struct tp_client *c = tp_client_at(s, s->cursor->x, s->cursor->y,
										   NULL, NULL, NULL);
		if (c && !tp_client_visible(c))
			c = NULL;
		if (c != tp_focused(s))
			tp_focus(s, c);
	}
	tp_pointer_refocus(s, time_msec);
}

static void on_motion(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, cursor_motion);
	struct tp_hw_pointer_motion_event *ev = data;
	tp_idle_notify_activity(s);
	tp_cursor_move(s->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	after_motion(s, ev->time_msec);
}

static void on_motion_absolute(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, cursor_motion_absolute);
	struct tp_hw_pointer_motion_absolute_event *ev = data;
	tp_idle_notify_activity(s);
	struct tp_hw_input_device *device = &ev->pointer->base;
	double x = ev->x, y = ev->y;
	if (tp_input_device_is_nested(device)) {
		struct tp_monitor *m = tp_monitor_by_name(s, ev->pointer->output_name);
		if (!m || !tp_output_layout_get(s->output_layout, m->output))
			return;

		tp_cursor_map_input_to_output(s->cursor, device, m->output);
		/* Nested backends divide host-surface coordinates by the buffer size.
		 * With a host viewport, normalize by its logical destination. */
		if (tp_nested_output_has_host_viewport(m->output) &&
				m->host_scale > 0 &&
				m->host_w > 0 && m->host_h > 0) {
			x = x * m->output->width / m->host_w;
			y = y * m->output->height / m->host_h;
		}
	}
	tp_cursor_warp_absolute(s->cursor, device, x, y);
	after_motion(s, ev->time_msec);
}

/* A 2-pixel green outline of box on the overlay layer, over an optional
 * fill: the tiled-move outline and the drop preview. */
static struct tp_scene_node *outline_tree(struct tp_server *s,
	struct tp_rect box, const float *fill) {
	static const float edge_color[4] = {0.25f, 0.85f, 0.42f, 0.90f};
	const int32_t b = 2;
	struct tp_scene_node *tree = tp_scene_tree_anchor(s, TP_LAYER_OVERLAY,
		TP_SCENE_ANCHOR_AFTER);
	if (!tree)
		return NULL;
	if (fill && box.w > 0 && box.h > 0)
		tp_scene_rect_create(tree, box.w, box.h, fill);
	if (box.w >= b && box.h >= b) {
		const struct tp_rect edges[] = {
			{0, 0, box.w, b}, {0, box.h - b, box.w, b},
			{0, 0, b, box.h}, {box.w - b, 0, b, box.h},
		};
		for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
			struct tp_scene_node *rect = tp_scene_rect_create(tree,
				edges[i].w, edges[i].h, edge_color);
			if (rect)
				tp_scene_node_set_position(rect, edges[i].x, edges[i].y,
					NULL, NULL);
		}
	}
	tp_scene_node_set_position(tree, box.x, box.y, NULL, NULL);
	return tree;
}

/* The tiled window other than `skip` whose tile on m holds the point. Tiles
 * never overlap, and a tile counts where its client draws less than the
 * whole tile (size increments, slow resizes), so this goes by geometry. */
static struct tp_client *tiled_client_at(struct tp_server *s,
										 struct tp_monitor *m,
										 struct tp_client *skip, double x,
										 double y) {
	struct tp_layout *layout = tp_monitor_layout(m);
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (c == skip || !tp_client_visible_on(c, m) ||
			c->floating || c->fullscreen || c->scratchpad)
			continue;
		if (tp_rect_contains(tp_presentation_geometry(c, m), x, y) &&
			tp_layout_contains(layout, c))
			return c;
	}
	return NULL;
}

static void clear_drop_preview(struct tp_pointer_grab *g) {
	if (g->drop_preview) {
		tp_scene_node_destroy(g->drop_preview);
		g->drop_preview = NULL;
	}
	g->drop_preview_box = (struct tp_rect){0};
}

static void update_drop_preview(struct tp_server *s) {
	struct tp_pointer_grab *g = &s->grab;
	struct tp_client *c = g->client;
	double x = s->cursor->x, y = s->cursor->y;
	struct tp_monitor *dest = tp_monitor_at(s, x, y);
	if (!c || !c->mapped || !dest) {
		clear_drop_preview(g);
		return;
	}
	if (dest->arrange_dirty)
		tp_arrange_flush(s);
	struct tp_client *target = tiled_client_at(s, dest, c, x, y);
	if (!target) {
		clear_drop_preview(g);
		return;
	}
	struct tp_layout_insert_ctx ctx = {
		.fallback_box = dest->usable,
		.cursor_x = x,
		.cursor_y = y,
		.smart_split = s->settings.smart_split,
		.split_ratio = s->settings.split_ratio,
	};
	struct tp_rect preview = {0};
	if (!tp_layout_drop_preview(tp_monitor_layout(dest), c, target, &ctx,
								s->settings.gap_inner, &preview)) {
		clear_drop_preview(g);
		return;
	}
	if (g->drop_preview && preview.x == g->drop_preview_box.x &&
		preview.y == g->drop_preview_box.y &&
		preview.w == g->drop_preview_box.w &&
		preview.h == g->drop_preview_box.h)
		return;
	clear_drop_preview(g);
	static const float preview_fill[4] = {0.07f, 0.24f, 0.12f, 0.25f};
	g->drop_preview = outline_tree(s, preview, preview_fill);
	if (g->drop_preview) {
		if (g->move_outline)
			tp_scene_node_place_below(g->drop_preview, g->move_outline);
		g->drop_preview_box = preview;
	}
}

/* End a tiled move where the pointer was released: on another monitor the
 * window moves there, and over another tiled window it splits that window's
 * tile, as a new window opened at the pointer would. */
static void drop_tiled(struct tp_server *s, struct tp_client *c) {
	double x = s->cursor->x, y = s->cursor->y;
	struct tp_monitor *dest = tp_monitor_at(s, x, y);
	if (!c || !c->mapped || !dest)
		return;
	if (dest->arrange_dirty)
		tp_arrange_flush(s);
	struct tp_client *target = tiled_client_at(s, dest, c, x, y);
	if (dest != c->mon)
		tp_client_set_monitor(c, dest, true);
	if (!target || c->mon != dest || c->floating)
		return;
	struct tp_layout_insert_ctx ctx = {
		.fallback_box = dest->usable,
		.cursor_x = x,
		.cursor_y = y,
		.smart_split = s->settings.smart_split,
		.split_ratio = s->settings.split_ratio,
	};
	if (tp_layout_drop(tp_monitor_layout(dest), c, target, &ctx))
		tp_arrange(dest);
}

static bool try_begin_grab(struct tp_server *s, struct tp_client *c,
						   uint32_t button, enum tp_action_kind kind) {
	if (!c || c->fullscreen)
		return false;
	if (!tp_xcursor_env_valid(NULL))
		return false;

	if (c->mon && c->mon->arrange_dirty)
		tp_arrange_flush(s);

	if (kind == TP_ACT_MOUSE_MOVE) {
		if (!set_cursor_named(s, "grabbing"))
			return false;
		s->grab = (struct tp_pointer_grab){
			.mode = TP_GRAB_MOVE,
			.client = c,
			.button = button,
			.start_x = s->cursor->x,
			.start_y = s->cursor->y,
			.start_geom = c->floating ? c->float_geom : c->geom,
			.tiled = !c->floating,
			.move_outline = c->floating ? NULL : outline_tree(s, c->geom, NULL),
		};
#ifndef TP_NATIVE_PRODUCTION
		wlr_seat_pointer_clear_focus(s->seat);
#endif
		return true;
	}

	if (kind == TP_ACT_MOUSE_RESIZE && c->floating) {
		double cx = c->float_geom.x + c->float_geom.w / 2.0;
		double cy = c->float_geom.y + c->float_geom.h / 2.0;
		uint32_t edges = (s->cursor->x < cx ? TP_HW_EDGE_LEFT : TP_HW_EDGE_RIGHT) |
						 (s->cursor->y < cy ? TP_HW_EDGE_TOP : TP_HW_EDGE_BOTTOM);
		if (!set_cursor_named(s, resize_cursor_name(edges)))
			return false;
		s->grab = (struct tp_pointer_grab){
			.mode = TP_GRAB_RESIZE,
			.client = c,
			.button = button,
			.start_x = s->cursor->x,
			.start_y = s->cursor->y,
			.start_geom = c->float_geom,
			.edges = edges,
			.tiled = false,
		};
#ifndef TP_NATIVE_PRODUCTION
		wlr_seat_pointer_clear_focus(s->seat);
#endif
		return true;
	}

	if (kind == TP_ACT_MOUSE_RESIZE && !c->floating && c->mon) {
		if (c->mon->arrange_dirty)
			tp_arrange_flush(s);
		struct tp_layout_drag drag;
		if (!tp_layout_drag_begin(tp_monitor_layout(c->mon), c, s->cursor->x,
								  s->cursor->y, &drag))
			return false;
		if (!set_cursor_named(s, "grabbing"))
			return false;
		s->grab = (struct tp_pointer_grab){
			.mode = TP_GRAB_RESIZE,
			.client = c,
			.button = button,
			.start_x = s->cursor->x,
			.start_y = s->cursor->y,
			.tiled = true,
			.drag = drag,
		};
#ifndef TP_NATIVE_PRODUCTION
		wlr_seat_pointer_clear_focus(s->seat);
#endif
		return true;
	}

	return false;
}

static void emit_desktop_click(struct tp_server *s, struct tp_hw_surface *surface) {
	if (s->native_public && !tp_native_desktop_at(s))
		return;
#ifndef TP_NATIVE_PRODUCTION
	if (surface) {
		struct tp_layer_surface *layer =
			tp_layer_from_surface(wlr_surface_get_root_surface(surface));
		if (!layer || layer->layer_surface->current.layer !=
				ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND)
			return;
	}
#endif
	struct tp_monitor *m = tp_monitor_at(s, s->cursor->x, s->cursor->y);
	if (!m)
		return;
	struct tp_event ev = {.kind = TP_EVENT_DESKTOP_CLICK};
	snprintf(ev.desktop_click.monitor, sizeof(ev.desktop_click.monitor), "%s",
			 m->output->name);
	ev.desktop_click.x = (int)(s->cursor->x - m->area.x);
	ev.desktop_click.y = (int)(s->cursor->y - m->area.y);
	tp_events_emit(s, &ev);
}

static void on_button(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, cursor_button);
	struct tp_hw_pointer_button_event *ev = data;
	tp_idle_notify_activity(s);

	if (s->locked) {
		if (s->native_lock) {
			tp_native_pointer_button(s, ev->time_msec, ev->button,
				ev->state == WL_POINTER_BUTTON_STATE_PRESSED);
			return;
		}
		if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED)
			tp_native_pointer_button(s, ev->time_msec, ev->button, false);
#ifndef TP_NATIVE_PRODUCTION
		if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			struct tp_hw_surface *surface = NULL;
			tp_client_at(s, s->cursor->x, s->cursor->y, &surface, NULL, NULL);
			if (surface)
				tp_session_lock_focus_surface(s, surface);
		}
		wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button,
									   ev->state);
#endif
		return;
	}

	if (tp_native_drag_active(s)) {
		tp_native_pointer_button(s, ev->time_msec, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}

#ifndef TP_NATIVE_PRODUCTION
	if (s->layer_popup || s->seat->drag) {
		wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button,
			ev->state);
		return;
	}
#endif

	if (s->grab.mode != TP_GRAB_NONE) {
		if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED &&
			ev->button == s->grab.button) {
			struct tp_pointer_grab grab = s->grab;
			tp_pointer_cancel_grab(s, NULL);
			if (grab.mode == TP_GRAB_MOVE && grab.tiled) {
				drop_tiled(s, grab.client);
				tp_pointer_refocus_now(s);
			}
		}
		return;
	}

#ifndef TP_NATIVE_PRODUCTION
	if (!s->native_public && ev->state == WL_POINTER_BUTTON_STATE_PRESSED &&
		tp_native_pointer_motion(s, ev->time_msec)) {
		struct tp_hw_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		struct tp_action action = {0};
		uint32_t mods = kb ? tp_wlr_mods_to_tp(tp_hw_keyboard_get_modifiers(kb)) : 0;
		if (mods && tp_bindings_handle_mouse(s, mods, ev->button, &action))
			return;
	}
	if (!s->native_public && tp_native_pointer_button(s, ev->time_msec, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED))
		return;
#endif

	if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED) {
		struct tp_hw_surface *surface = NULL;
		struct tp_client *c =
			tp_client_at(s, s->cursor->x, s->cursor->y, &surface, NULL, NULL);
		if (c) {
			if (c != tp_focused(s) || c->mon != s->selmon)
				tp_focus(s, c);
#ifndef TP_NATIVE_PRODUCTION
		} else if (surface) {
			struct tp_layer_surface *ls = tp_layer_from_surface(surface);
			if (ls && ls->layer_surface->current.keyboard_interactive ==
						  ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND)
				tp_focus_layer(s, ls);
#endif
		}

#ifndef TP_NATIVE_PRODUCTION
		struct tp_hw_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		uint32_t tp_mods = s->native_public ?
			tp_wlr_mods_to_tp(tam_keymap_state_effective_mods(&s->tam_kb_state)) :
			(kb ? tp_wlr_mods_to_tp(tp_hw_keyboard_get_modifiers(kb)) : 0);
		if (tp_mods == 0 && ev->button == BTN_LEFT && !c &&
			!wlr_seat_pointer_has_grab(s->seat) &&
			s->seat->pointer_state.button_count == 0)
#else
		uint32_t tp_mods = tp_wlr_mods_to_tp(tam_keymap_state_effective_mods(&s->tam_kb_state));
		if (!tp_mods && ev->button == BTN_LEFT && !c && !tp_native_pointer_busy(s))
#endif
			emit_desktop_click(s, surface);
		if (tp_mods != 0) {
			struct tp_action grab = {0};
			if (tp_bindings_handle_mouse(s, tp_mods, ev->button, &grab)) {
				if (grab.kind == TP_ACT_MOUSE_MOVE ||
					grab.kind == TP_ACT_MOUSE_RESIZE) {
					if (try_begin_grab(s, c, ev->button, grab.kind))
						return;
					if (grab.kind == TP_ACT_MOUSE_MOVE && !c && grab.cmd[0]) {
#ifndef TP_NATIVE_PRODUCTION
						struct tp_layer_surface *layer =
							surface ? tp_layer_from_surface(surface) : NULL;
						if (!surface || (layer && layer->layer_surface->current.layer ==
							ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND)) {
#else
					if (tp_native_desktop_at(s)) {
#endif
							tp_spawn(grab.cmd);
							return;
						}
					}
				} else {
					return;
				}
			}
		}
	}
	if (s->native_public && tp_native_pointer_button(s, ev->time_msec, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED))
		return;
#ifndef TP_NATIVE_PRODUCTION
	wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button,
								   ev->state);
#endif
}

static void on_axis(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, cursor_axis);
	struct tp_hw_pointer_axis_event *ev = data;
	tp_idle_notify_activity(s);
	if (!s->locked && ev->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL &&
		ev->delta != 0.0) {
#ifndef TP_NATIVE_PRODUCTION
		struct tp_hw_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		uint32_t tp_mods = s->native_public ?
			tp_wlr_mods_to_tp(tam_keymap_state_effective_mods(&s->tam_kb_state)) :
			(kb ? tp_wlr_mods_to_tp(tp_hw_keyboard_get_modifiers(kb)) : 0);
#else
		uint32_t tp_mods = tp_wlr_mods_to_tp(tam_keymap_state_effective_mods(&s->tam_kb_state));
#endif
		if (tp_mods != 0) {
			uint32_t btn =
				ev->delta < 0.0 ? TP_MOUSE_WHEEL_UP : TP_MOUSE_WHEEL_DOWN;
			struct tp_action grab = {0};
			if (tp_bindings_handle_mouse(s, tp_mods, btn, &grab))
				return;
		}
	}
	/* B32: delta_discrete is value120, which wheel clients (GTK 4, Qt 6,
	 * Firefox) use instead of delta, so scale both. Natural scroll flips
	 * the values, so the physical direction hint flips too. */
	double factor = (double)s->settings.scroll_factor;
	double delta = ev->delta * factor;
	int32_t discrete = (int32_t)lround((double)ev->delta_discrete * factor);
	enum tp_hw_pointer_axis_relative_direction dir = ev->relative_direction;
	if (s->settings.natural_scroll) {
		delta = -delta;
		discrete = -discrete;
		dir = dir == WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL
			? WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED
			: WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
	}
	if (s->native_scene) {
		double value = delta * 256.0;
		int32_t distance = value >= INT32_MAX ? INT32_MAX :
			value <= INT32_MIN ? INT32_MIN : (int32_t)llround(value);
		struct tp_wire_scroll scroll = {
			.time = ev->time_msec, .axis = ev->orientation, .source = ev->source,
			.relative_direction = dir, .distance = distance, .value120 = discrete,
			.stop = ev->delta == 0.0 && ev->delta_discrete == 0,
		};
		if (tp_native_pointer_scroll(s, &scroll))
			return;
	}
#ifndef TP_NATIVE_PRODUCTION
	wlr_seat_pointer_notify_axis(s->seat, ev->time_msec, ev->orientation,
								 delta, discrete, ev->source, dir);
#endif
}

static void on_frame(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, cursor_frame);
	tp_native_pointer_frame(s);
#ifndef TP_NATIVE_PRODUCTION
	wlr_seat_pointer_notify_frame(s->seat);
#endif
}

#ifndef TP_NATIVE_PRODUCTION
static void on_request_cursor_shape(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, request_cursor_shape);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *ev = data;
	if (ev->device_type != WLR_CURSOR_SHAPE_MANAGER_V1_DEVICE_TYPE_POINTER)
		return;
	if (s->grab.mode != TP_GRAB_NONE)
		return;
	if (ev->seat_client != s->seat->pointer_state.focused_client)
		return;
	const char *name = tp_hw_cursor_shape_v1_name(ev->shape);
	if (name) {
		s->cursor_shape_name = name;
		(void)set_cursor_named(s, name);
	}
}
#endif

bool tp_pointer_init(struct tp_server *s) {
	if (!tp_xcursor_env_valid(NULL))
		return false;
	if (!tp_cursor_env_valid(NULL))
		return false;
	s->cursor = tp_cursor_create(tp_scene_damage_cursor_box);
	if (!s->cursor) {
		tam_log_error("cannot create the cursor");
		return false;
	}
	/* A missing theme only warns; the default image appears once the
	 * theme is installed. */
	(void)set_cursor_named(s, "default");
	tp_cursor_attach_output_layout(s->cursor, s->output_layout);

	#ifndef TP_NATIVE_PRODUCTION
	if (!s->native_public) {
		s->cursor_shape_mgr = wlr_cursor_shape_manager_v1_create(s->display, 1);
		if (!s->cursor_shape_mgr) {
			tam_log_error("cannot create wp_cursor_shape_manager_v1");
			return false;
		}
		s->request_cursor_shape.notify = on_request_cursor_shape;
		tp_signal_add(&s->cursor_shape_mgr->events.request_set_shape,
					  &s->request_cursor_shape);
	}
#endif

	s->cursor_motion.notify = on_motion;
	tp_signal_add(&s->cursor->events.motion, &s->cursor_motion);
	s->cursor_motion_absolute.notify = on_motion_absolute;
	tp_signal_add(&s->cursor->events.motion_absolute,
				  &s->cursor_motion_absolute);
	s->cursor_button.notify = on_button;
	tp_signal_add(&s->cursor->events.button, &s->cursor_button);
	s->cursor_axis.notify = on_axis;
	tp_signal_add(&s->cursor->events.axis, &s->cursor_axis);
	s->cursor_frame.notify = on_frame;
	tp_signal_add(&s->cursor->events.frame, &s->cursor_frame);
	return true;
}

void tp_pointer_add(struct tp_server *s, struct tp_hw_input_device *dev) {
	tp_cursor_attach_input_device(s->cursor, dev);
}

void tp_pointer_apply_settings(struct tp_server *s) {
	if (!s || !s->cursor)
		return;
	if (!tp_xcursor_env_valid(NULL)) {
		tam_log_warn("reload: bogus TAM_PANE_XCURSOR; keeping current cursor");
		return;
	}
	tp_pointer_invalidate_named_cursor(s);
	if (s->grab.mode == TP_GRAB_NONE) {
		const char *name = s->cursor_shape_name ?
			s->cursor_shape_name : "default";
		(void)set_cursor_named(s, name);
	}
}

void tp_pointer_finish(struct tp_server *s) {
	struct tp_listener *ls[] = {
#ifndef TP_NATIVE_PRODUCTION
		&s->request_cursor_shape,
#endif
		&s->cursor_motion,
								&s->cursor_motion_absolute, &s->cursor_button,
								&s->cursor_axis, &s->cursor_frame};
	for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++) {
		if (ls[i]->notify)
			tp_list_remove(&ls[i]->link);
		ls[i]->notify = NULL;
	}
	if (s->cursor)
		tp_cursor_destroy(s->cursor);
	s->cursor = NULL;
}
