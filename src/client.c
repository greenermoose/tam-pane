/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "client_private.h"
#include "tam-pane/swallow.h"

/* ---- popups: menus and tooltips ride on their parent's scene tree ---- */

struct tp_popup {
	struct tp_hw_xdg_popup *popup;
	struct tp_scene_node *tp_tree;
	struct tp_listener commit;
	struct tp_listener reposition;
	struct tp_listener destroy;
};


static enum tp_layer client_layer(const struct tp_client *c) {
	if (c->fullscreen)
		return TP_LAYER_FULLSCREEN;
	if (c->floating)
		return TP_LAYER_FLOAT;
	return TP_LAYER_TILE;
}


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
	if (w) *w = 0;
	if (h) *h = 0;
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
	if (!c->tp_fill) {
		tp_launch_message(c, show);
		return;
	}
	if (show) {
		tp_scene_rect_set_color(c->tp_fill, col);
		tp_scene_rect_set_size(c->tp_fill, w, h);
		tp_scene_node_set_position(c->tp_fill, border, border, NULL, NULL);
	}
	tp_scene_node_set_enabled(c->tp_fill, show);
	tp_launch_message(c, show);
}

/* Chrome (tree + border + empty fill) may show before the size configure is
 * acked. App content waits for that ack so we do not paint a pre-tile buffer
 * in the corner; after ack, a matching buffer is preferred. */
static bool client_content_ready(const struct tp_client *c) {
	if (!c)
		return false;
	if (c->content_shown)
		return true;
	if (c->await_configure)
		return false;
	struct tp_wire_surface *wire = tp_client_wire_surface(c);
	if (wire)
		return tp_wire_surface_current(wire)->buffer != NULL;
	return false;
}

/* Chrome is up but the app surface is still off the scene. Neither scene
 * path sends frame callbacks to a surface that is not on screen, and
 * Chromium and Electron wait for one before drawing the acked size: without
 * this they never ack and only the empty fill ever shows. */
static bool client_content_pending(const struct tp_client *c) {
	return c && c->mapped && !c->content_shown &&
		   tp_client_scene_is_enabled(c);
}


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
		tp_launch_painted(c);
	}
}

/* Enter + preferred scale for the window's monitor even while the scene is
 * still hidden waiting for a configure ack. */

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
void tp_client_half_monitor_size(struct tp_client *c) {
	int32_t w = c->mon->usable.w / 2;
	int32_t h = c->mon->usable.h / 2;
	c->float_geom.w = w < TP_FLOAT_MIN_W ? TP_FLOAT_MIN_W : w;
	c->float_geom.h = h < TP_FLOAT_MIN_H ? TP_FLOAT_MIN_H : h;
}

bool tp_client_default_float_size(struct tp_client *c) {
	if (c->float_geom.w >= TP_FLOAT_MIN_W && c->float_geom.h >= TP_FLOAT_MIN_H)
		return false;
	tp_client_half_monitor_size(c);
	return true;
}

bool tp_client_float_on_monitor(const struct tp_client *c) {
	struct tp_rect r = c->float_geom, u = c->mon->usable;
	return r.x < u.x + u.w && r.x + r.w > u.x && r.y < u.y + u.h &&
		   r.y + r.h > u.y;
}

/* Centre the floating place on the window's monitor. */
void tp_client_center_float(struct tp_client *c) {
	c->float_geom.x = c->mon->usable.x + (c->mon->usable.w - c->float_geom.w) / 2;
	c->float_geom.y = c->mon->usable.y + (c->mon->usable.h - c->float_geom.h) / 2;
}

/* Put the window in its layer and tell it whether its edges are tiled, so
 * it draws square corners and no shadows when tiled. */
void tp_client_apply_floating(struct tp_client *c) {
	client_reparent_layer(c, client_layer(c));
}

/* Set the fullscreen flag, tell the client, and move the window to the
 * matching layer. The caller arranges. */
void tp_client_apply_fullscreen(struct tp_client *c, bool fullscreen) {
	c->fullscreen = fullscreen;
	client_reparent_layer(c, client_layer(c));
}

/* Where a new window goes: the window rules, else the active monitor and its
 * tags. A frame's window stays where the frame is unless a rule says more. */
static void place_new(struct tp_client *c, struct tp_rect initial_geom,
					  bool default_floating, bool stay,
					  struct tp_rule_result *rule_out) {
	struct tp_server *s = c->server;
	const char *app_id = tp_client_app_id(c);
	const char *title = tp_client_title(c);

	struct tp_rule_result rule = {0};
	if (s->lua)
		tp_lua_eval_rules(s->lua, app_id, title, &rule);
	if (rule_out)
		*rule_out = rule;

	c->mapped = true;
	stay = stay && c->mon;
	uint8_t launch_tag = tp_launch_tag(c);
	struct tp_monitor *mon = stay ? c->mon : s->selmon;
	if (rule.has_monitor) {
		struct tp_monitor *target = tp_monitor_by_name(s, rule.monitor);
		if (target)
			mon = target;
		else
			tam_log_warn(
				"window rule: monitor '%s' not found, using active monitor",
				rule.monitor);
	} else if (!stay && launch_tag > 0 && s->desktop_outputs > 1 &&
			   s->desktop_mode == TP_DESKTOP_TUPLE) {
		unsigned int width =
			s->desktop_outputs < TP_TAG_COUNT ? s->desktop_outputs : TP_TAG_COUNT;
		struct tp_monitor *target =
			tp_desktop_output(s, (launch_tag - 1u) % width);
		if (target)
			mon = target;
	}
	if (!stay || mon != c->mon)
		tp_client_attach(c, mon, 0);

	if (!stay && c->mon && !tp_tagview_current(&c->mon->view) && !rule.has_tags &&
		launch_tag == 0) {
		struct tp_monitor *target = tp_desktop_output(s, 0);
		if (target)
			tp_client_attach(c, target, 0);
	}
	if (launch_tag > 0)
		c->tags = tp_tag_mask(launch_tag);
	else if (rule.has_tags)
		c->tags = rule.tags;
	else if (!stay) {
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
		tp_client_default_float_size(c);
	} else if (c->mon) {
		/* Where Meta+V first floats a window that opened tiled: half its
		 * monitor, centred (B9, Fred's choice). */
		tp_client_half_monitor_size(c);
	}

	if (c->mon) {
		if (rule.pos_mode == TP_RULE_POS_COORDS) {
			c->float_geom.x = c->mon->usable.x + rule.x;
			c->float_geom.y = c->mon->usable.y + rule.y;
		} else {
			tp_client_center_float(c);
		}
	}
	tp_client_apply_floating(c);
}

/* Tell everyone about a window that has just mapped. */
static void announce_map(struct tp_client *c) {
	const char *app_id = tp_client_app_id(c);
	c->announced = true;
	tp_events_emit_window(c->server, TP_EVENT_WINDOW_OPEN, c, false);
	tam_log_debug("window mapped: %s (xdg), tags 0x%x, %s",
				  app_id ? app_id : "(no app id)", c->tags,
				  c->floating ? "floating" : "tiled");
	client_show_log(c, c->floating ? "mapped (floating)" : "mapped (tiled)");
}

void tp_client_map_frame(struct tp_client *c) {
	struct tp_server *s = c->server;
	place_new(c, (struct tp_rect){0}, false, false, NULL);
	tp_list_insert(&s->clients, &c->link);
	tp_list_insert(s->focus_stack.prev, &c->flink);
	tp_arrange_all(s);
	tp_visuals_notify_client_open(s, c);
	client_show_log(c, "frame");
}

void tp_client_take_window(struct tp_client *c, struct tp_wire_window *window) {
	c->wire_window = window;
	c->wire_active = false;
	c->await_configure = UINT32_MAX;
	if (c->floating) {
		/* A floating window chooses its own size, as without a frame. */
		struct tp_monitor *m = c->mon;
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.bounds_width = m ? m->usable.w : 0,
			.bounds_height = m ? m->usable.h : 0,
			.floating = true,
		});
	} else {
		tp_arrange_flush(c->server);
		configure_native(c);
	}
}

void tp_client_drop_window(struct tp_client *c) {
	c->wire_window = NULL;
	c->wire_buffer = NULL;
	c->wire_active = false;
	c->await_configure = 0;
	tp_launch_window_lost(c);
}

void tp_client_map_taken(struct tp_client *c, struct tp_rect initial_geom,
						 bool default_floating, bool request_fullscreen) {
	struct tp_server *s = c->server;
	const char *app_id = tp_client_app_id(c), *guess = tp_launch_app_id(c);
	bool known = app_id && guess && !strcmp(app_id, guess);
	struct tp_rule_result rule = {0};
	/* The rules ran for the frame if its app ID was right; what the user did
	 * to the frame since then stands. */
	if (!known || default_floating || c->floating) {
		tp_pointer_cancel_grab(s, c);
		place_new(c, initial_geom, default_floating || c->floating, true,
				  &rule);
	} else if (s->lua) {
		tp_lua_eval_rules(s->lua, app_id, tp_client_title(c), &rule);
	}
	tp_swallow_try(c, &rule);
	bool focus_now = tp_client_visible(c) && tp_launch_may_focus(c);
	tp_launch_mapped(c);
	if (request_fullscreen)
		tp_client_apply_fullscreen(c, true);
	tp_arrange_all(s);
	announce_map(c);
	if (focus_now)
		tp_focus(s, c);
	else if (c->swallowed && s->focused_client == c->swallowed)
		tp_focus_refresh(s);
	tp_idle_update_inhibit(s);
}

void tp_client_apply_map(struct tp_client *c, struct tp_rect initial_geom,
						 bool default_floating, bool request_fullscreen) {
	struct tp_server *s = c->server;
	struct tp_rule_result rule = {0};
	place_new(c, initial_geom, default_floating, false, &rule);
	tp_swallow_try(c, &rule);
	/* A program may ask for fullscreen before it maps; on_unmap cleared
	 * the flag, so a remap follows the client's current request too. */
	if (request_fullscreen)
		tp_client_apply_fullscreen(c, true);

	bool focus_now = tp_client_visible(c) && c->mon == s->selmon;
	tp_list_insert(&s->clients, &c->link);
	if (focus_now)
		tp_list_insert(&s->focus_stack, &c->flink);
	else
		tp_list_insert(s->focus_stack.prev, &c->flink);
	tp_arrange_all(c->server);
	tp_visuals_notify_client_open(s, c);
	announce_map(c);
	if (focus_now)
		tp_focus(s, c);
	else if (c->swallowed && s->focused_client == c->swallowed)
		tp_focus_refresh(s);
	tp_idle_update_inhibit(s);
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
	if (had_focus)
		s->focused_client = NULL;
	tp_pointer_cancel_grab(s, c);
	if (c->swallowed_by)
		tp_swallow_cancel(c);
	if (c->swallowed)
		tp_swallow_release(c, had_focus);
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
	if (c->announced)
		tp_events_emit_window(s, TP_EVENT_WINDOW_CLOSE, c, false);
	c->announced = false;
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
	if (!c->wire_window)
		return;
	const struct tp_wire_window_state *state = tp_wire_window_current(c->wire_window);
	if (c->await_configure && c->await_configure != UINT32_MAX &&
		(int32_t)(state->serial - c->await_configure) >= 0)
		c->await_configure = 0;
	if (tp_client_visible(c) && tp_client_scene_is_enabled(c) && !c->content_shown)
		tp_client_set_scene_enabled(c, true);
	if (client_content_pending(c) && c->mon && c->mon->output)
		tp_monitor_schedule_frame(c->mon);
}

bool tp_client_create_scene(struct tp_client *c, struct tp_hw_surface *surface) {
	tp_list_init(&c->presentations);
	c->tp_tree = tp_scene_tree_anchor(c->server, TP_LAYER_TILE,
		TP_SCENE_ANCHOR_AFTER);
	if (!c->tp_tree)
		return false;
	c->tp_content = tp_scene_tree_create(c->tp_tree);
	c->tp_popups = tp_scene_tree_create(c->tp_tree);
	if (!c->tp_content || !c->tp_popups) {
		tp_client_destroy_scene(c);
		return false;
	}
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
	tp_launch_client_gone(c);
	if (c->mapped)
		tp_client_apply_unmap(c);
	tp_client_clear_home(c);
	tp_client_destroy_scene(c);
	free(c);
}

void tp_clients_finish(struct tp_server *s) {
	s->focused_client = NULL;
}

/* ---- operations ---- */


const char *tp_client_app_id(const struct tp_client *c) {
	if (c && c->wire_window)
		return tp_wire_window_current(c->wire_window)->app_id;
	return c ? tp_launch_app_id(c) : NULL;
}

const char *tp_client_title(const struct tp_client *c) {
	if (c && c->wire_window)
		return tp_wire_window_current(c->wire_window)->title;
	return c ? tp_launch_title(c) : NULL;
}

int tp_client_pid(const struct tp_client *c) {
	if (!c)
		return 0;
	if (c->wire_window)
		return tp_wire_window_pid(c->wire_window);
	return tp_launch_pid(c);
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
	} else if (!c->shown_once) {
		client_show_log(c, "place");
	}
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
	else
		tp_launch_dismiss(c);
}
