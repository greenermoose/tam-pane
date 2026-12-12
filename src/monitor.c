/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/cursor.h"
#include "tam-pane/gamma.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/nested.h"
#include "tam-pane/scene.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/input.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/idle.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/session.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/visuals.h"
#include "tam-pane/visuals_math.h"
#include "tam-pane/workspace.h"
#include "tam-pane/presentation.h"
#include "tam-pane/tp_output.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <time.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif
#include "tam-pane/output_layout.h"

static void update_area(struct tp_monitor *m) {
	struct tp_rect box;
	tp_output_layout_get_box(m->server->output_layout, m->output, &box);
	m->area = (struct tp_rect){box.x, box.y, box.w, box.h};
	tp_layers_arrange(m);
	tp_native_outputs_changed(m->server);
}

/* Stall evidence (2026-12-06: windows stopped updating for ~10 s while the
 * pointer moved). Each check is a clock read on paths that already run, so
 * nothing wakes up to look; a line is logged only when a threshold is
 * crossed, and it carries the output name and the measured time. */
#define TP_SLOW_FRAME_MS 100.0   /* draw + commit inside one frame event */
#define TP_SLOW_PRESENT_MS 250.0 /* commit until the frame reached light */
#define TP_COMMIT_FAIL_LOG_MS 10000.0

static double now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static const char *monitor_name(const struct tp_monitor *m) {
	return m->output && m->output->name ? m->output->name : "(unnamed)";
}

static void scene_commit(struct tp_monitor *m) {
	if (tp_scene_commit_output(m))
		return;
	tp_native_frame_failed(m);
	m->commit_fail_count++;
	double t = now_ms();
	if (m->commit_fail_logged_ms == 0.0 ||
		t - m->commit_fail_logged_ms >= TP_COMMIT_FAIL_LOG_MS) {
		tam_log_warn("output %s: frame commit failed (%u since last report)",
					 monitor_name(m), m->commit_fail_count);
		m->commit_fail_logged_ms = t;
		m->commit_fail_count = 0;
	}
}

static void on_frame(struct tp_listener *l, void *data) {
	struct tp_monitor *m = tp_container_of(l, m, frame);
	struct tp_server *s = m->server;
	struct timespec now;
	bool committed = false;
	double started = now_ms();
	/* Paused session (VT inactive or suspended): the KMS backend
	 * correctly refuses every commit while paused (R5), so painting
	 * here only burns CPU and logs a misleading "frame commit
	 * failed" per output (B41). Skip paint, commit, and frame-done;
	 * damage stays in the rings and the resume modeset/restore
	 * repaints whole on return. NULL session (headless/nested test
	 * backends) counts as active inside tp_session_is_active. */
	if (s && !tp_session_is_active(s->session))
		return;
	if (s && !s->native_lock && tp_visuals_needs_render(s))
		committed = tp_visuals_commit_output(s, m);
	if (!committed) {
		/* Night-light gamma is applied inside tp_scene_commit_output via
		 * wlr_output_state_set_color_transform (output/CRTC path), not
		 * opts->color_transform. */
		scene_commit(m);
		tp_visuals_note_plain_frame(s);
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
#ifndef TP_NATIVE_PRODUCTION
	tp_scene_nodes_send_frame_done(m->output, &now);
	if (s)
		tp_cursor_send_frame_done(s->cursor, m->output, &now);
#endif
	tp_client_frame_done_pending(m, &now);
	tp_native_frame_done(m, (uint32_t)((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000));
	double took = now_ms() - started;
	if (took >= TP_SLOW_FRAME_MS)
		tam_log_warn("output %s: frame took %.0f ms to draw and commit",
					 monitor_name(m), took);
}

static void schedule_frame_idle(void *data) {
	struct tp_monitor *m = data;
	if (!m->server->stopping && !m->output->frame_pending)
		tp_hw_output_send_frame(m->output);
}

void tp_monitor_schedule_frame(struct tp_monitor *m) {
	if (!m || !m->output || m->server->stopping)
		return;
	struct tp_hw_output *output = m->output;
#ifndef TP_NATIVE_PRODUCTION
	if (!m->server->native_public) {
		wlr_output_schedule_frame(output);
		return;
	}
#endif
	/* A pending backend frame will satisfy this request. Otherwise
	 * coalesce requests in the compositor's deferred queue. */
	output->needs_frame = true;
	if (!output->frame_pending && output->enabled)
		tam_loop_defer(m->server->event_loop, schedule_frame_idle, m);
}

/* A committed frame that takes long to reach the screen holds back every
 * window on this output: clients wait for frame done and buffer release. */
static void on_output_present(struct tp_listener *l, void *data) {
	struct tp_monitor *m = tp_container_of(l, m, present);
	struct tp_hw_output_event_present *ev = data;
	tp_native_frame_presented(m, ev);
	if (m->frame_commit_ms == 0.0)
		return;
	double waited = now_ms() - m->frame_commit_ms;
	m->frame_commit_ms = 0.0;
	if (waited < TP_SLOW_PRESENT_MS)
		return; /* includes frames a mode change discards right away */
	tam_log_warn("output %s: frame %s %.0f ms after commit", monitor_name(m),
				 ev && !ev->presented ? "discarded" : "reached the screen",
				 waited);
}

/* One journal line per modeset, whoever asked for it (a new output, DPMS
 * on, a mode change, a monitor rule or output management): display
 * recovery scripts take this line as proof the link was retrained. */
static void log_modeset(struct tp_hw_output *o) {
	tam_log_info("output %s: modeset %dx%d@%.2fHz", o->name ? o->name : "",
				 o->width, o->height, o->refresh / 1000.0);
}

static void on_output_commit(struct tp_listener *l, void *data) {
	struct tp_monitor *m = tp_container_of(l, m, commit);
	struct tp_hw_output_event_commit *ev = data;
	tp_native_output_committed(m, ev);
	if (!m->output->enabled)
		m->frame_commit_ms = 0.0; /* no present will follow */
	if (!ev || !ev->state || !m->output->enabled)
		return;
	uint32_t c = ev->state->committed;
	if (c & (TP_HW_OUTPUT_STATE_MODE | TP_HW_OUTPUT_STATE_SCALE | TP_HW_OUTPUT_STATE_TRANSFORM))
		tp_native_outputs_changed(m->server);
	if ((c & TP_HW_OUTPUT_STATE_BUFFER) && m->frame_commit_ms == 0.0)
		m->frame_commit_ms = now_ms();
	if ((c & TP_HW_OUTPUT_STATE_MODE) ||
		((c & TP_HW_OUTPUT_STATE_ENABLED) && ev->state->enabled))
		log_modeset(m->output);
}

static void apply_nested_scale(struct tp_monitor *m, int32_t logical_w,
							   int32_t logical_h, int32_t refresh) {
	if (!tp_nested_output_has_host_viewport(m->output) ||
		m->host_scale <= 0.0f || logical_w <= 0 || logical_h <= 0)
		return;
	m->host_w = logical_w;
	m->host_h = logical_h;
	int32_t pw = (int32_t)lroundf((float)logical_w * m->host_scale);
	int32_t ph = (int32_t)lroundf((float)logical_h * m->host_scale);
	if (pw < 1)
		pw = 1;
	if (ph < 1)
		ph = 1;

	tp_nested_output_set_viewport_destination(m->output, logical_w,
		logical_h);
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_custom_mode(&state, pw, ph, refresh);
	tp_hw_output_state_set_scale(&state, m->host_scale);
	tp_hw_output_commit_state(m->output, &state);
	tp_hw_output_state_finish(&state);
}

static void on_preferred_scale(void *data, struct tp_hw_output *output,
	float scale) {
	(void)output;
	struct tp_monitor *m = data;
	if (!(scale >= 0.5f && scale <= 8.0f))
		return;
	m->host_scale = scale;
	int32_t lw = m->host_w > 0 ? m->host_w
							   : (int32_t)lroundf((float)m->output->width /
												  m->output->scale);
	int32_t lh = m->host_h > 0 ? m->host_h
							   : (int32_t)lroundf((float)m->output->height /
												  m->output->scale);
	tam_log_info("output %s: host fractional scale %.3f (%dx%d logical)",
				 m->output->name, scale, lw, lh);
	apply_nested_scale(m, lw, lh, 0);
}

static void setup_nested_scale(struct tp_monitor *m) {
	if (!tp_output_is_nested(m->output) || !tp_backend_is_nested(m->output->backend))
		return;
	/* The nested backend owns the wire objects and the registry
	 * discovery (0.7.55); the monitor only consumes the scale. A
	 * scale learned before this callback existed is adopted on the
	 * next nested dispatch. */
	tp_nested_output_set_host_scale_cb(m->output, on_preferred_scale, m);
	tp_nested_setup_host_scale(m->output);
}

static void finish_nested_scale(struct tp_monitor *m) {
	if (m->output)
		tp_nested_output_set_host_scale_cb(m->output, NULL, NULL);
	m->host_scale = 0.0f;
	m->host_w = 0;
	m->host_h = 0;
}

static void on_request_state(struct tp_listener *l, void *data) {
	struct tp_monitor *m = tp_container_of(l, m, request_state);
	const struct tp_hw_output_event_request_state *ev = data;
	if (tp_nested_output_has_host_viewport(m->output) &&
		(ev->state->committed & TP_HW_OUTPUT_STATE_MODE) &&
		ev->state->mode_type == TP_HW_OUTPUT_STATE_MODE_CUSTOM) {
		m->host_w = ev->state->custom_mode.width;
		m->host_h = ev->state->custom_mode.height;
		if (m->host_scale > 0.0f) {
			apply_nested_scale(m, m->host_w, m->host_h,
							   ev->state->custom_mode.refresh);
			tp_output_mgmt_update(m->server);
			return;
		}
	}
	tp_hw_output_commit_state(m->output, ev->state);
	tp_output_mgmt_update(m->server);
}

static void parked_free(struct tp_parked_monitor *p) {
	tp_list_remove(&p->link);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		tp_layout_clear(&p->layouts[i]);
	free(p->name);
	free(p);
}

struct tp_parked_monitor *tp_monitor_parked_find(struct tp_server *s,
												 const char *name) {
	if (!s || !name || !*name)
		return NULL;
	struct tp_parked_monitor *p;
	tp_list_for_each(p, &s->parked_monitors, link) {
		if (strcmp(p->name, name) == 0)
			return p;
	}
	return NULL;
}

void tp_monitors_forget_parked(struct tp_server *s, struct tp_client *c) {
	if (!s || !c)
		return;
	struct tp_parked_monitor *p;
	tp_list_for_each(p, &s->parked_monitors, link) {
		for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
			tp_layout_forget(&p->layouts[i], c);
	}
}

/* Keep m's tag view and layouts under its output name, leaving m with
 * empty layouts. False when there is nothing to keep them under. */
static bool park_monitor(struct tp_monitor *m, const char *name) {
	struct tp_server *s = m->server;
	if (s->stopping || !name || !*name)
		return false;
	struct tp_parked_monitor *old = tp_monitor_parked_find(s, name);
	if (old)
		parked_free(old);
	struct tp_parked_monitor *p = calloc(1, sizeof(*p));
	if (!p)
		return false;
	p->name = strdup(name);
	if (!p->name) {
		free(p);
		return false;
	}
	p->view = m->view;
	p->independent_view = s->desktop_mode == TP_DESKTOP_OMARCHY ?
		m->view : m->independent_view;
	p->idle_was_dark = s->idle_blanked && !m->output->enabled &&
					   !m->idle_powered_off;
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		p->layouts[i] = m->layouts[i];
		tp_layout_init(&m->layouts[i], &s->settings);
	}
	tp_list_insert(&s->parked_monitors, &p->link);
	while (tp_list_length(&s->parked_monitors) > TP_PARKED_MONITORS_MAX) {
		struct tp_parked_monitor *oldest =
			tp_container_of(s->parked_monitors.prev, oldest, link);
		parked_free(oldest);
	}
	return true;
}

/* Give m back what its output showed before it was removed. True when
 * there was something to restore. */
static bool unpark_monitor(struct tp_monitor *m, bool *was_dark) {
	struct tp_server *s = m->server;
	struct tp_parked_monitor *p =
		tp_monitor_parked_find(s, m->output ? m->output->name : NULL);
	if (!p)
		return false;
	m->view = p->view;
	m->independent_view = p->independent_view;
	if (s->desktop_mode == TP_DESKTOP_OMARCHY && s->desktop_outputs > 1)
		m->view = m->independent_view;
	*was_dark = p->idle_was_dark;
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		tp_layout_clear(&m->layouts[i]);
		m->layouts[i] = p->layouts[i];
		tp_layout_init(&p->layouts[i], NULL);
		tp_layout_apply_settings(&m->layouts[i], &s->settings);
	}
	parked_free(p);
	return true;
}

static struct tp_monitor *find_enabled_heir(struct tp_server *s,
											struct tp_monitor *exclude) {
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m != exclude && !m->disabled && m->output && m->output->enabled)
			return m;
	}
	return NULL;
}

static void displace_monitor_clients(struct tp_server *s, struct tp_monitor *m,
									 struct tp_monitor *heir, const char *name,
									 struct tp_rect area,
									 struct tp_rect usable) {
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (c->mon != m)
			continue;
		if (!c->home_output && name && *name) {
			c->home_output = strdup(name);
			c->home_float_geom = c->float_geom;
			c->home_float_geom.x -= area.x;
			c->home_float_geom.y -= area.y;
		}
		if (heir)
			tp_client_carry_float(c, usable, heir->usable);
		tp_client_attach(c, heir, 0);
		if (!heir)
			tp_client_set_scene_enabled(c, false);
	}
}

static bool reclaim_monitor_clients(struct tp_server *s, struct tp_monitor *m) {
	bool moved = false;
	const char *name = m->output ? m->output->name : NULL;
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		bool match = c->home_output && name &&
					 strcmp(c->home_output, name) == 0;
		if (!match && c->mon != NULL)
			continue;
		struct tp_monitor *old = c->mon;
		if (match) {
			/* Back where it floated before, kept on the output. */
			c->float_geom = c->home_float_geom;
			c->float_geom.x += m->area.x;
			c->float_geom.y += m->area.y;
			tp_client_carry_float(c, m->usable, m->usable);
		} else if (old && old != m) {
			tp_client_carry_float(c, old->usable, m->usable);
		}
		tp_client_attach(c, m, 0);
		if (match)
			tp_client_clear_home(c);
		moved = true;
	}
	return moved;
}

static void on_destroy(struct tp_listener *l, void *data) {
	struct tp_monitor *m = tp_container_of(l, m, destroy);
	struct tp_server *s = m->server;
	const char *name = m->output->name;
	char mon_name[64] = {0};
	if (name)
		snprintf(mon_name, sizeof(mon_name), "%s", name);
	struct tp_rect area = m->area;
	struct tp_rect usable = m->usable;
	float scale = m->output->scale;

	/* Take the output out of scene membership before anything below moves
	 * or shows a window (B12). While surfaces still list this output,
	 * arranging another monitor can send wl_surface.enter for it during its
	 * own destroy signal; the new listener then outlives the emit and
	 * wlr_output_finish aborts. Leave + drop listeners first, then remove
	 * from the layout so nothing can re-enter. */
	tp_native_output_removed(m);
	tp_scene_output_abandon(m);
	tp_output_layout_remove(s->output_layout, m->output);

	if (s->grab.client && s->grab.client->mon == m)
		tp_pointer_cancel_grab(s, NULL);
	if (s->frozen)
		tp_capture_unfreeze(s);
	tp_visuals_notify_monitor_destroy(s, m);
	tp_workspace_monitor_finish(m);
	tp_presentations_monitor_finish(m);
#ifndef TP_NATIVE_PRODUCTION
	tp_layers_monitor_destroy(m);
#endif
	tp_session_lock_monitor_destroy(s, m);

	finish_nested_scale(m);
	tam_loop_defer_cancel(s->event_loop, schedule_frame_idle, m);
	tp_list_remove(&m->frame.link);
	tp_list_remove(&m->request_state.link);
	tp_list_remove(&m->commit.link);
	tp_list_remove(&m->present.link);
	tp_list_remove(&m->destroy.link);
	tp_list_remove(&m->link);
	bool parked = park_monitor(m, mon_name);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		tp_layout_clear(&m->layouts[i]);

	/* Windows move to another monitor, keeping their tags and remembering
	 * their original output name so they return when it comes back. */
	struct tp_monitor *heir = find_enabled_heir(s, NULL);
	displace_monitor_clients(s, m, heir, name, area, usable);
	if (s->selmon == m)
		s->selmon = heir;
	tp_gamma_clear_native_client(m);
	free(m);

	if (s->stopping)
		return;
	tp_desktop_update(s);
	tam_log_info("output %s: removed%s", mon_name,
				 parked ? "; its tags and layouts are kept for its return" : "");
	if (heir)
		tp_arrange(heir);
	tp_session_lock_arrange(s);
	tp_output_mgmt_update(s);
	/* Losing the highest-scale output drops back to a smaller cursor. */
	tp_pointer_refresh_cursor(s);
	tp_events_emit_monitor(s, TP_EVENT_MONITOR_REMOVE, mon_name, area, scale);
	tp_focus_refresh(s);
}

static float requested_scale(void) {
	const char *env = getenv("TAM_PANE_SCALE");
	if (!env || !*env)
		return 0.0f;
	double scale = 0;
	if (tam_parse_f64(env, strlen(env), 0, &scale) != 0 ||
		!(scale >= 0.5 && scale <= 8.0))
		return 0.0f;
	return (float)scale;
}

/* Mode match over a tp_output snapshot (P6 0.7.56): the walk happens
 * once into the fixed array; selection semantics are unchanged. */
static struct tp_hw_output_mode *
find_matching_mode(struct tp_hw_output *output, int32_t w, int32_t h,
				   int32_t refresh_mhz) {
	struct tp_output snap;
	tp_output_snapshot(output, &snap);
	const struct tp_mode *m = tp_output_find_mode(&snap, w, h, refresh_mhz);
	return m ? m->wlr : NULL;
}

static struct tp_hw_output_mode *
preferred_mode_of(struct tp_hw_output *output) {
	struct tp_output snap;
	tp_output_snapshot(output, &snap);
	const struct tp_mode *m = tp_output_preferred_mode(&snap);
	return m ? m->wlr : NULL;
}

static bool apply_monitor_rule_to_output(struct tp_server *s,
										 struct tp_hw_output *output,
										 const struct tp_monitor_config *rule) {
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	bool enabled = (!rule || !rule->has_enabled) ? true : rule->enabled;
	tp_hw_output_state_set_enabled(&state, enabled);
	if (enabled) {
		if (rule && rule->has_mode && !rule->mode_preferred) {
			struct tp_hw_output_mode *m = find_matching_mode(
				output, rule->mode_w, rule->mode_h, rule->mode_refresh_mhz);
			if (m)
				tp_hw_output_state_set_mode(&state, m);
			else
				tp_hw_output_state_set_custom_mode(&state, rule->mode_w,
												 rule->mode_h,
												 rule->mode_refresh_mhz);
		} else {
			struct tp_hw_output_mode *mode = preferred_mode_of(output);
			if (mode)
				tp_hw_output_state_set_mode(&state, mode);
		}
		if (rule && rule->has_scale) {
			tp_hw_output_state_set_scale(&state, rule->scale);
		} else {
			float env_scale = requested_scale();
			if (env_scale > 0.0f)
				tp_hw_output_state_set_scale(&state, env_scale);
		}
		if (rule && rule->has_transform) {
			tp_hw_output_state_set_transform(
				&state, (enum tp_hw_output_transform)rule->transform);
		}
	}
	bool ok = tp_hw_output_commit_state(output, &state);
	tp_hw_output_state_finish(&state);
	return ok;
}

/* Registry new-output callback (P6 0.7.56): data is the server. */
static void on_new_output(void *data, struct tp_hw_output *output) {
	struct tp_server *s = data;

	if (!tp_hw_output_init_render(output, s->allocator, s->renderer)) {
		tam_log_error("output %s: cannot start rendering", output->name);
		return;
	}

	struct tp_monitor_config rule = {0};
	bool has_rule =
		s->lua && tp_lua_monitor_rule(s->lua, output->name, &rule);
	bool ok = apply_monitor_rule_to_output(s, output, has_rule ? &rule : NULL);
	if (!ok && has_rule) {
		tam_log_warn("output %s: configured mode/state rejected; using default",
					 output->name);
		ok = apply_monitor_rule_to_output(s, output, NULL);
	}
	if (!ok) {
		tam_log_error("output %s: cannot enable", output->name);
		return;
	}

	struct tp_monitor *m = calloc(1, sizeof(*m));
	if (!m) {
		tam_log_error("output %s: out of memory", output->name);
		return;
	}
	m->server = s;
	m->output = output;
	output->data = m;
	tp_list_init(&m->layers);
	tp_tagview_init(&m->view, tp_tag_mask(1));
	m->independent_view = m->view;
	m->desktop_index = UINT_MAX;
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		tp_layout_init(&m->layouts[i], &s->settings);
	bool was_dark = false;
	bool restored = unpark_monitor(m, &was_dark);

	m->frame.notify = on_frame;
	tp_signal_add(&output->events.frame, &m->frame);
	m->request_state.notify = on_request_state;
	tp_signal_add(&output->events.request_state, &m->request_state);
	m->commit.notify = on_output_commit;
	tp_signal_add(&output->events.commit, &m->commit);
	m->present.notify = on_output_present;
	tp_signal_add(&output->events.present, &m->present);
	m->destroy.notify = on_destroy;
	tp_signal_add(&output->events.destroy, &m->destroy);
	tp_list_insert(s->monitors.prev, &m->link);

	if (output->enabled) {
		if (has_rule && rule.has_pos && !rule.pos_auto) {
			tp_output_layout_add(s->output_layout, output, rule.pos_x,
									   rule.pos_y);
		} else {
			tp_output_layout_add_auto(s->output_layout, output);
		}
		update_area(m);
		setup_nested_scale(m);
		tp_workspace_monitor_init(m);
		if (!s->selmon || s->selmon->disabled)
			s->selmon = m;
	} else {
		m->disabled = true;
		tp_workspace_monitor_init(m);
	}
	tp_session_lock_arrange(s);
	tp_output_mgmt_update(s);

	/* Reclaim windows displaced when this output was unplugged, and adopt
	 * any orphaned windows that had no monitor left. */
	bool moved = !m->disabled && reclaim_monitor_clients(s, m);
	/* A restored layout may still name windows that went elsewhere for
	 * good while this output was away; only this output's windows stay. */
	if (restored) {
		struct tp_client *c;
		tp_list_for_each(c, &s->clients, link) {
			if (c->mon != m)
				tp_monitor_forget(m, c);
		}
	}
	if (moved || restored) {
		tp_arrange_all(s);
		if (!tp_focused(s))
			tp_focus_refresh(s);
	}
	tp_desktop_update(s);
	tp_idle_output_added(m, was_dark);
	log_modeset(output);
	tam_log_info("output %s: %dx%d at %d,%d scale %.2f", output->name,
				 m->area.w, m->area.h, m->area.x, m->area.y, output->scale);
	tp_events_emit_monitor(s, TP_EVENT_MONITOR_ADD, output->name, m->area,
						   output->scale);
	tp_monitor_schedule_frame(m);
	/* A new output can raise the maximum scale the cursor is sized for. */
	tp_pointer_refresh_cursor(s);
}

static void on_layout_change(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, layout_change);
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) update_area(m);
	if (!s->output_mgmt_applying)
		tp_desktop_update(s);
	tp_arrange_all(s);
	tp_session_lock_arrange(s);
	tp_output_mgmt_update(s);
}

void tp_monitors_init(struct tp_server *s) {
	tp_backend_registry_set_new_output_callback(&s->backends, on_new_output, s);
	s->layout_change.notify = on_layout_change;
	tp_signal_add(&s->output_layout->events.change, &s->layout_change);
}

void tp_monitors_finish(struct tp_server *s) {
	if (s->layout_change.notify)
		tp_list_remove(&s->layout_change.link);
	s->layout_change.notify = NULL;
	while (!tp_list_empty(&s->parked_monitors)) {
		struct tp_parked_monitor *p =
			tp_container_of(s->parked_monitors.next, p, link);
		parked_free(p);
	}
}

struct tp_monitor *tp_monitor_at(struct tp_server *s, double x, double y) {
	struct tp_hw_output *o = tp_output_layout_output_at(s->output_layout, x, y);
	return o ? o->data : NULL;
}

struct tp_monitor *tp_monitor_by_name(struct tp_server *s, const char *name) {
	if (!s || !name || !*name)
		return NULL;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->output && m->output->name &&
			strcmp(m->output->name, name) == 0)
			return m;
	}
	return NULL;
}

struct tp_monitor *tp_monitor_cycle(struct tp_server *s, int dir) {
	if (!s->selmon || tp_list_length(&s->monitors) < 2)
		return NULL;
	struct tp_list *pos = &s->selmon->link;
	for (;;) {
		pos = dir >= 0 ? pos->next : pos->prev;
		if (pos == &s->monitors)
			pos = dir >= 0 ? s->monitors.next : s->monitors.prev;
		if (pos == &s->selmon->link)
			return NULL;
		struct tp_monitor *m = NULL;
		m = tp_container_of(pos, m, link);
		if (!m->disabled)
			return m;
	}
}

struct tp_monitor *tp_monitor_in_dir(struct tp_server *s, struct tp_monitor *m,
									 enum tp_dir dir) {
	if (!m)
		return NULL;
	switch (dir) {
	case TP_DIR_LEFT:
	case TP_DIR_RIGHT:
	case TP_DIR_UP:
	case TP_DIR_DOWN:
		break;
	default:
		return NULL;
	}
	double cx = m->area.x + m->area.w / 2.0;
	double cy = m->area.y + m->area.h / 2.0;
	struct tp_hw_output *o = tp_output_layout_adjacent_output(
		s->output_layout, dir, m->output, cx, cy);
	return o ? o->data : NULL;
}

void tp_monitor_focus(struct tp_server *s, struct tp_monitor *m) {
	if (!m)
		return;
	bool changed = (s->selmon != m);
	s->selmon = m;
	if (s->cursor && tp_monitor_at(s, s->cursor->x, s->cursor->y) != m) {
		double x = m->usable.x + m->usable.w / 2.0;
		double y = m->usable.y + m->usable.h / 2.0;
		tp_cursor_warp(s->cursor, NULL, x, y);
	}
	tp_focus_refresh(s);
	if (changed && m->output && m->output->name)
		tp_events_emit_monitor_focus(s, m->output->name);
}

struct tp_layout *tp_monitor_layout(struct tp_monitor *m) {
	return &m->layouts[tp_tags_slot(tp_tagview_current(&m->view))];
}

void tp_monitor_forget(struct tp_monitor *m, struct tp_client *c) {
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		tp_layout_forget(&m->layouts[i], c);
}

void tp_monitors_apply_settings(struct tp_server *s) {
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
			tp_layout_apply_settings(&m->layouts[i], &s->settings);
	}
}

void tp_monitors_apply_config(struct tp_server *s) {
	if (!s || !s->lua)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (!m->output || !m->output->name)
			continue;
		struct tp_monitor_config rule = {0};
		if (!tp_lua_monitor_rule(s->lua, m->output->name, &rule))
			continue;
		if (rule.has_enabled && !rule.enabled) {
			tp_monitor_set_enabled(s, m->output->name, false, NULL, 0);
			continue;
		}
		if (m->disabled) {
			tp_monitor_set_enabled(s, m->output->name, true, NULL, 0);
			continue;
		}
		if (!apply_monitor_rule_to_output(s, m->output, &rule)) {
			tam_log_warn("reload: output %s rejected configured mode/state",
						 m->output->name);
			continue;
		}
		if (rule.has_pos && !rule.pos_auto) {
			tp_output_layout_add(s->output_layout, m->output, rule.pos_x,
				rule.pos_y);
		}
		update_area(m);
	}
	tp_output_mgmt_update(s);
}

static void set_err(char *err, size_t err_size, const char *msg) {
	if (err && err_size > 0)
		snprintf(err, err_size, "%s", msg);
}

bool tp_monitor_set_mode(struct tp_server *s, const char *name, int32_t w,
						 int32_t h, int32_t refresh_mhz, char *err,
						 size_t err_size) {
	if (!s || w < 1 || h < 1 || refresh_mhz < 0) {
		set_err(err, err_size, "invalid mode");
		return false;
	}
	struct tp_monitor *m = (!name || !*name || strcmp(name, "focused") == 0)
							   ? s->selmon
							   : tp_monitor_by_name(s, name);
	if (!m || !m->output) {
		set_err(err, err_size, "unknown monitor");
		return false;
	}
	/* A mode committed to an output that is off changes nothing on the
	 * link, so refuse instead of reporting a modeset that never happened. */
	if (!m->output->enabled) {
		set_err(err, err_size, "monitor is off (dpms on first)");
		return false;
	}
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	struct tp_output snap;
	tp_output_snapshot(m->output, &snap);
	if (snap.modes_len == 0) {
		tp_hw_output_state_set_custom_mode(&state, w, h, refresh_mhz);
	} else {
		const struct tp_mode *found =
			tp_output_find_mode(&snap, w, h, refresh_mhz);
		struct tp_hw_output_mode *mode = found ? found->wlr : NULL;
		int32_t diff = mode ? mode->refresh - refresh_mhz : 0;
		if (diff < 0)
			diff = -diff;
		if (!mode || (refresh_mhz > 0 && diff > 10)) {
			tp_hw_output_state_finish(&state);
			set_err(err, err_size, "the monitor has no such mode");
			return false;
		}
		tp_hw_output_state_set_mode(&state, mode);
	}
	bool ok = tp_hw_output_commit_state(m->output, &state);
	tp_hw_output_state_finish(&state);
	if (!ok) {
		set_err(err, err_size, "mode commit failed");
		return false;
	}
	update_area(m);
	tp_arrange_all(s);
	tp_output_mgmt_update(s);
	return true;
}

bool tp_monitor_set_scale(struct tp_server *s, const char *name, float scale) {
	if (!s || !(scale >= 0.5f && scale <= 8.0f))
		return false;
	struct tp_monitor *m = NULL;
	if (!name || !*name || strcmp(name, "focused") == 0)
		m = s->selmon;
	else
		m = tp_monitor_by_name(s, name);
	if (!m || !m->output)
		return false;
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_scale(&state, scale);
	bool ok = tp_hw_output_commit_state(m->output, &state);
	tp_hw_output_state_finish(&state);
	if (!ok)
		return false;
	update_area(m);
	tp_arrange_all(s);
	tp_output_mgmt_update(s);
	/* A scale change re-sizes the cursor image. */
	tp_pointer_refresh_cursor(s);
	return true;
}

static struct tp_monitor *deactivate_disabled_monitor(struct tp_server *s,
	struct tp_monitor *m) {
	if (s->grab.client && s->grab.client->mon == m)
		tp_pointer_cancel_grab(s, NULL);
	if (s->frozen)
		tp_capture_unfreeze(s);
	tp_visuals_notify_monitor_destroy(s, m);
	tp_presentations_monitor_finish(m);
	struct tp_rect area = m->area, usable = m->usable;
	m->disabled = true;
	tp_native_outputs_changed(s);
	m->idle_powered_off = false;
	m->area = (struct tp_rect){0};
	m->usable = (struct tp_rect){0};
	struct tp_monitor *heir = find_enabled_heir(s, m);
	displace_monitor_clients(s, m, heir, m->output->name, area, usable);
	if (s->selmon == m)
		s->selmon = heir;
	tp_layers_arrange(m);
	if (s->focused_layer && s->focused_layer->mon == m) {
		s->focused_layer = NULL;
		tp_focus_refresh(s);
	}
	return heir;
}

void tp_monitor_output_management_state(struct tp_server *s,
										struct tp_monitor *m, bool enabled) {
	if (!s || !m || !m->output || m->disabled == !enabled)
		return;
	if (!enabled) {
		(void)deactivate_disabled_monitor(s, m);
	} else {
		m->disabled = false;
		update_area(m);
		if (!s->selmon || s->selmon->disabled)
			s->selmon = m;
		reclaim_monitor_clients(s, m);
	}
}

bool tp_monitor_set_enabled(struct tp_server *s, const char *name, bool enabled,
							char *err, size_t err_size) {
	if (!s) {
		set_err(err, err_size, "compositor unavailable");
		return false;
	}
	struct tp_monitor *m = (!name || !*name || strcmp(name, "focused") == 0)
							   ? s->selmon
							   : tp_monitor_by_name(s, name);
	if (!m || !m->output) {
		set_err(err, err_size, "unknown monitor");
		return false;
	}

	if (!enabled) {
		if (m->disabled)
			return true;
		if (tp_output_is_nested(m->output)) {
			set_err(err, err_size, "cannot disable nested Wayland output");
			return false;
		}
		if (s->grab.client && s->grab.client->mon == m)
			tp_pointer_cancel_grab(s, NULL);
		if (s->frozen)
			tp_capture_unfreeze(s);

		struct tp_hw_output_state state;
		tp_hw_output_state_init(&state);
		tp_hw_output_state_set_enabled(&state, false);
		bool ok = tp_hw_output_commit_state(m->output, &state);
		tp_hw_output_state_finish(&state);
		if (!ok) {
			set_err(err, err_size, "monitor disable failed");
			return false;
		}

		struct tp_monitor *heir = deactivate_disabled_monitor(s, m);
		tp_output_layout_remove(s->output_layout, m->output);
		if (heir)
			tp_arrange(heir);
		tp_session_lock_arrange(s);
		tp_output_mgmt_update(s);
		tp_pointer_refresh_cursor(s);
		tp_focus_refresh(s);
		tam_log_info("output %s: disabled", m->output->name);
		return true;
	}

	if (!m->disabled && m->output->enabled)
		return true;

	struct tp_monitor_config rule = {0};
	bool has_rule =
		s->lua && tp_lua_monitor_rule(s->lua, m->output->name, &rule);
	if (has_rule) {
		rule.has_enabled = true;
		rule.enabled = true;
	}
	bool ok = apply_monitor_rule_to_output(s, m->output, has_rule ? &rule : NULL);
	if (!ok && has_rule)
		ok = apply_monitor_rule_to_output(s, m->output, NULL);
	if (!ok) {
		set_err(err, err_size, "monitor enable failed");
		return false;
	}

	m->disabled = false;
	if (has_rule && rule.has_pos && !rule.pos_auto) {
		tp_output_layout_add(s->output_layout, m->output, rule.pos_x,
								   rule.pos_y);
	} else {
		tp_output_layout_add_auto(s->output_layout, m->output);
	}
	update_area(m);
	if (!s->selmon || s->selmon->disabled)
		s->selmon = m;
	reclaim_monitor_clients(s, m);
	tp_desktop_update(s);
	tp_arrange_all(s);
	tp_session_lock_arrange(s);
	tp_output_mgmt_update(s);
	tp_focus_refresh(s);
	tam_log_info("output %s: enabled", m->output->name);
	return true;
}
