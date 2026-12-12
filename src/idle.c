/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/idle.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/client.h"
#include "tam-pane/layer.h"
#include "tam-pane/monitor.h"
#include "tam-pane/output_power.h"
#include "tam-pane/spawn.h"
#include "tam-pane/server.h"
#include <stdlib.h>
#include <tam.h>
#include "tam-pane/session.h"
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_shell.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_idle_inhibitor {
	struct tp_list link; /* tp_server.idle_inhibitors */
	struct tp_server *server;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	struct tp_listener destroy;
};

#ifndef TP_NATIVE_PRODUCTION
static bool surface_visible(struct tp_server *s, struct tp_hw_surface *surface) {
	if (!surface)
		return false;

	struct tp_hw_surface *root = surface;
	for (;;) {
		struct wlr_subsurface *sub = wlr_subsurface_try_from_wlr_surface(root);
		if (!sub || !sub->parent)
			break;
		root = sub->parent;
	}

	if (s->locked) {
		return wlr_session_lock_surface_v1_try_from_wlr_surface(root) != NULL &&
			   root->mapped;
	}

	struct tp_hw_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(root);
	while (xs && xs->role == WLR_XDG_SURFACE_ROLE_POPUP && xs->popup &&
		   xs->popup->parent) {
		root = xs->popup->parent;
		xs = wlr_xdg_surface_try_from_wlr_surface(root);
	}
	if (xs && xs->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
		struct tp_client *c = tp_client_from_xdg_surface(xs);
		return c && tp_client_visible(c);
	}

	struct tp_hw_layer_surface_v1 *wlr_ls =
		wlr_layer_surface_v1_try_from_wlr_surface(root);
	if (wlr_ls) {
		struct tp_layer_surface *ls = wlr_ls->data;
		return ls && ls->mapped;
	}

	return root->mapped;
}

#endif
static bool seat_active(const struct tp_server *s) {
	return !s->session || s->session->active;
}

static bool blank_outputs(void *data);
static bool wake_outputs(void *data);
static bool suspend_after_idle(void *data);

static void arm_timer(struct tp_server *s, int *id, uint64_t delay_ms,
					  tam_loop_timer_fn callback) {
	tam_loop_timer_cancel(s->event_loop, *id);
	*id = delay_ms ? tam_loop_timer(s->event_loop, delay_ms, callback, s) : 0;
	if (*id < 0)
		tam_log_error("cannot schedule idle power timer");
}

static void arm_idle_timers(struct tp_server *s) {
	if (s->stopping)
		return;
	bool can_idle = seat_active(s) && !s->idle_inhibited;
	arm_timer(s, &s->idle_blank_timer,
		can_idle && !s->locked && !s->idle_blanked ?
			(uint64_t)s->settings.idle_blank_after * 1000 : 0, blank_outputs);
	arm_timer(s, &s->idle_suspend_timer,
		can_idle && s->session && !s->idle_suspend_requested ?
			(uint64_t)s->settings.idle_suspend_after * 1000 : 0, suspend_after_idle);
}

void tp_idle_output_added(struct tp_monitor *m, bool was_dark) {
	struct tp_server *s = m->server;
	if (!s->idle_blanked || m->disabled || !m->output->enabled)
		return;
	if (tp_output_power_set_idle(s, m->output, false))
		m->idle_powered_off = !was_dark;
}

static bool blank_outputs(void *data) {
	struct tp_server *s = data;
	s->idle_blank_timer = 0;
	if (!seat_active(s) || s->idle_inhibited || s->locked ||
		!s->settings.idle_blank_after)
		return false;
	s->idle_blanked = true;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link)
		tp_idle_output_added(m, false);
	return false;
}

static bool wake_outputs(void *data) {
	struct tp_server *s = data;
	s->idle_wake_timer = 0;
	if (!s->idle_wake_pending || s->idle_blanked || !seat_active(s))
		return false;
	bool retry = false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (!m->idle_powered_off)
			continue;
		if (m->disabled || m->output->enabled ||
			tp_output_power_set_idle(s, m->output, true))
			m->idle_powered_off = false;
		else
			retry = true;
	}
	s->idle_wake_pending = retry;
	if (retry && s->idle_wake_retries > 0) {
		s->idle_wake_retries--;
		arm_timer(s, &s->idle_wake_timer, 100, wake_outputs);
	}
	return false;
}

static void end_blank(struct tp_server *s) {
	if (s->idle_blanked) {
		s->idle_blanked = false;
		s->idle_wake_pending = true;
		struct tp_parked_monitor *p;
		tp_list_for_each(p, &s->parked_monitors, link)
			p->idle_was_dark = false;
	}
	tam_loop_timer_cancel(s->event_loop, s->idle_wake_timer);
	s->idle_wake_retries = 10;
	wake_outputs(s);
}

static bool suspend_after_idle(void *data) {
	struct tp_server *s = data;
	s->idle_suspend_timer = 0;
	if (!s->session || !s->session->active || s->idle_inhibited ||
		s->idle_suspend_requested || !s->settings.idle_suspend_after)
		return false;
	s->idle_suspend_requested = true;
	const char *argv[] = {s->settings.idle_suspend_command, NULL};
	tp_spawn_argv(argv);
	return false;
}

static void on_session_active(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_server *s = tp_container_of(listener, s, idle_session_active);
	arm_idle_timers(s);
	if (s->session->active && s->idle_wake_pending && !s->idle_blanked)
		arm_timer(s, &s->idle_wake_timer, 1, wake_outputs);
}

void tp_idle_reconfigure(struct tp_server *s) {
	end_blank(s);
	s->idle_suspend_requested = false;
	arm_idle_timers(s);
}

void tp_idle_lock_changed(struct tp_server *s) {
	if (!s->stopping)
		arm_timer(s, &s->idle_blank_timer,
			!s->locked && seat_active(s) && !s->idle_inhibited &&
			!s->idle_blanked ? (uint64_t)s->settings.idle_blank_after * 1000 : 0, blank_outputs);
}

void tp_idle_update_inhibit(struct tp_server *s) {
	if (!s)
		return;
#ifndef TP_NATIVE_PRODUCTION
	if (!s->idle_inhibitors.next)
		return;
#endif
	bool inhibited = false;
#ifndef TP_NATIVE_PRODUCTION
	struct tp_idle_inhibitor *item;
	tp_list_for_each(item, &s->idle_inhibitors, link) {
		if (surface_visible(s, item->inhibitor->surface)) {
			inhibited = true;
			break;
		}
	}
#endif
	tp_native_idle_external(s, inhibited);
	inhibited = inhibited || s->native_idle_inhibited;
#ifndef TP_NATIVE_PRODUCTION
	if (s->idle_notifier)
		wlr_idle_notifier_v1_set_inhibited(s->idle_notifier, inhibited);
#endif
	if (s->idle_inhibited != inhibited) {
		s->idle_inhibited = inhibited;
		arm_idle_timers(s);
	}
}

#ifndef TP_NATIVE_PRODUCTION
static void on_inhibitor_destroy(struct tp_listener *l, void *data) {
	struct tp_idle_inhibitor *item = tp_container_of(l, item, destroy);
	struct tp_server *s = item->server;
	tp_list_remove(&item->destroy.link);
	tp_list_remove(&item->link);
	free(item);
	if (!s->stopping)
		tp_idle_update_inhibit(s);
}

static void on_new_inhibitor(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, new_idle_inhibitor);
	struct wlr_idle_inhibitor_v1 *inhibitor = data;
	struct tp_idle_inhibitor *item = calloc(1, sizeof(*item));
	if (!item)
		return;
	item->server = s;
	item->inhibitor = inhibitor;
	item->destroy.notify = on_inhibitor_destroy;
	tp_signal_add(&inhibitor->events.destroy, &item->destroy);
	tp_list_insert(&s->idle_inhibitors, &item->link);
	tp_idle_update_inhibit(s);
}

#endif
bool tp_idle_init(struct tp_server *s) {
#ifndef TP_NATIVE_PRODUCTION
	tp_list_init(&s->idle_inhibitors);
#endif
	if (s->session) {
		s->idle_session_active.notify = on_session_active;
		tp_signal_add(&s->session->events.active, &s->idle_session_active);
	}
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	if (s->native_public)
		return true;
	s->idle_notifier = wlr_idle_notifier_v1_create(s->display);
	if (!s->idle_notifier) {
		tam_log_error("cannot create ext_idle_notifier_v1");
		return false;
	}
	s->idle_inhibit_mgr = wlr_idle_inhibit_v1_create(s->display);
	if (!s->idle_inhibit_mgr) {
		tam_log_error("cannot create zwp_idle_inhibit_manager_v1");
		return false;
	}
	s->new_idle_inhibitor.notify = on_new_inhibitor;
	tp_signal_add(&s->idle_inhibit_mgr->events.new_inhibitor,
				  &s->new_idle_inhibitor);
	return true;
#endif
}

void tp_idle_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->idle_session_active.notify)
		tp_list_remove(&s->idle_session_active.link);
	tam_loop_timer_cancel(s->event_loop, s->idle_blank_timer);
	tam_loop_timer_cancel(s->event_loop, s->idle_suspend_timer);
	tam_loop_timer_cancel(s->event_loop, s->idle_wake_timer);
	s->idle_blank_timer = s->idle_suspend_timer = s->idle_wake_timer = 0;
#ifndef TP_NATIVE_PRODUCTION
	if (s->new_idle_inhibitor.notify) {
		tp_list_remove(&s->new_idle_inhibitor.link);
		s->new_idle_inhibitor.notify = NULL;
	}
	if (!s->idle_inhibitors.next)
		return;
	struct tp_idle_inhibitor *item, *tmp;
	tp_list_for_each_safe(item, tmp, &s->idle_inhibitors, link) {
		tp_list_remove(&item->destroy.link);
		tp_list_remove(&item->link);
		free(item);
	}
#endif
}

void tp_idle_notify_activity(struct tp_server *s) {
	if (!s || s->stopping)
		return;
	tp_native_idle_activity(s);
#ifndef TP_NATIVE_PRODUCTION
	if (s->idle_notifier && s->seat)
		wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
#endif
	/* Retain failed wake requests on their monitors until a commit succeeds. */
	if (s->idle_blanked || s->idle_wake_pending)
		end_blank(s);
	s->idle_suspend_requested = false;
	arm_idle_timers(s);
}
