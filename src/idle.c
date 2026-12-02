/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/idle.h"
#include "tam-pane/client.h"
#include "tam-pane/layer.h"
#include "tam-pane/monitor.h"
#include "tam-pane/output_power.h"
#include "tam-pane/spawn.h"
#include "tam-pane/server.h"
#include "tam-pane/xwayland.h"
#include <stdlib.h>
#include <tam.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xdg_shell.h>

struct tp_idle_inhibitor {
	struct wl_list link; /* tp_server.idle_inhibitors */
	struct tp_server *server;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	struct wl_listener destroy;
};

static bool surface_visible(struct tp_server *s, struct wlr_surface *surface) {
	if (!surface)
		return false;

	struct wlr_surface *root = surface;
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

	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(root);
	while (xs && xs->role == WLR_XDG_SURFACE_ROLE_POPUP && xs->popup &&
		   xs->popup->parent) {
		root = xs->popup->parent;
		xs = wlr_xdg_surface_try_from_wlr_surface(root);
	}
	if (xs && xs->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
		struct wlr_scene_tree *tree = xs->data;
		struct tp_client *c = tree ? tree->node.data : NULL;
		return c && tp_client_visible(c);
	}

	struct wlr_layer_surface_v1 *wlr_ls =
		wlr_layer_surface_v1_try_from_wlr_surface(root);
	if (wlr_ls) {
		struct tp_layer_surface *ls = wlr_ls->data;
		return ls && ls->mapped;
	}

	struct tp_client *xc = tp_xwayland_client_from_surface(root);
	if (xc)
		return tp_client_visible(xc);

	return root->mapped;
}

static bool seat_active(const struct tp_server *s) {
	return !s->session || s->session->active;
}

static void arm_idle_timers(struct tp_server *s) {
	if (!s->idle_blank_timer || s->stopping)
		return;
	bool can_idle = seat_active(s) && !s->idle_inhibited;
	wl_event_source_timer_update(s->idle_blank_timer,
		can_idle && !s->locked && !s->idle_blanked ?
			s->settings.idle_blank_after * 1000 : 0);
	wl_event_source_timer_update(s->idle_suspend_timer,
		can_idle && s->session && !s->idle_suspend_requested ?
			s->settings.idle_suspend_after * 1000 : 0);
}

void tp_idle_output_added(struct tp_monitor *m, bool was_dark) {
	struct tp_server *s = m->server;
	if (!s->idle_blanked || m->disabled || !m->output->enabled)
		return;
	if (tp_output_power_set_idle(s, m->output, false))
		m->idle_powered_off = !was_dark;
}

static int blank_outputs(void *data) {
	struct tp_server *s = data;
	if (!seat_active(s) || s->idle_inhibited || s->locked ||
		!s->settings.idle_blank_after)
		return 0;
	s->idle_blanked = true;
	struct tp_monitor *m;
	wl_list_for_each(m, &s->monitors, link)
		tp_idle_output_added(m, false);
	return 0;
}

static int wake_outputs(void *data) {
	struct tp_server *s = data;
	if (!s->idle_wake_pending || s->idle_blanked || !seat_active(s))
		return 0;
	bool retry = false;
	struct tp_monitor *m;
	wl_list_for_each(m, &s->monitors, link) {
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
		wl_event_source_timer_update(s->idle_wake_timer, 100);
	}
	return 0;
}

static void end_blank(struct tp_server *s) {
	if (s->idle_blanked) {
		s->idle_blanked = false;
		s->idle_wake_pending = true;
		struct tp_parked_monitor *p;
		wl_list_for_each(p, &s->parked_monitors, link)
			p->idle_was_dark = false;
	}
	if (s->idle_wake_timer)
		wl_event_source_timer_update(s->idle_wake_timer, 0);
	s->idle_wake_retries = 10;
	wake_outputs(s);
}

static int suspend_after_idle(void *data) {
	struct tp_server *s = data;
	if (!s->session || !s->session->active || s->idle_inhibited ||
		s->idle_suspend_requested || !s->settings.idle_suspend_after)
		return 0;
	s->idle_suspend_requested = true;
	const char *argv[] = {s->settings.idle_suspend_command, NULL};
	tp_spawn_argv(argv);
	return 0;
}

static void on_session_active(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_server *s = wl_container_of(listener, s, idle_session_active);
	arm_idle_timers(s);
	if (s->session->active && s->idle_wake_pending && !s->idle_blanked)
		wl_event_source_timer_update(s->idle_wake_timer, 1);
}

void tp_idle_reconfigure(struct tp_server *s) {
	end_blank(s);
	s->idle_suspend_requested = false;
	arm_idle_timers(s);
}

void tp_idle_lock_changed(struct tp_server *s) {
	if (s->idle_blank_timer)
		wl_event_source_timer_update(s->idle_blank_timer,
			!s->locked && seat_active(s) && !s->idle_inhibited &&
			!s->idle_blanked ? s->settings.idle_blank_after * 1000 : 0);
}

void tp_idle_update_inhibit(struct tp_server *s) {
	if (!s || !s->idle_notifier || !s->idle_inhibit_mgr)
		return;
	bool inhibited = false;
	struct tp_idle_inhibitor *item;
	wl_list_for_each(item, &s->idle_inhibitors, link) {
		if (surface_visible(s, item->inhibitor->surface)) {
			inhibited = true;
			break;
		}
	}
	wlr_idle_notifier_v1_set_inhibited(s->idle_notifier, inhibited);
	if (s->idle_inhibited != inhibited) {
		s->idle_inhibited = inhibited;
		arm_idle_timers(s);
	}
}

static void on_inhibitor_destroy(struct wl_listener *l, void *data) {
	struct tp_idle_inhibitor *item = wl_container_of(l, item, destroy);
	struct tp_server *s = item->server;
	wl_list_remove(&item->destroy.link);
	wl_list_remove(&item->link);
	free(item);
	if (!s->stopping)
		tp_idle_update_inhibit(s);
}

static void on_new_inhibitor(struct wl_listener *l, void *data) {
	struct tp_server *s = wl_container_of(l, s, new_idle_inhibitor);
	struct wlr_idle_inhibitor_v1 *inhibitor = data;
	struct tp_idle_inhibitor *item = calloc(1, sizeof(*item));
	if (!item)
		return;
	item->server = s;
	item->inhibitor = inhibitor;
	item->destroy.notify = on_inhibitor_destroy;
	wl_signal_add(&inhibitor->events.destroy, &item->destroy);
	wl_list_insert(&s->idle_inhibitors, &item->link);
	tp_idle_update_inhibit(s);
}

bool tp_idle_init(struct tp_server *s) {
	wl_list_init(&s->idle_inhibitors);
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
	s->idle_blank_timer = wl_event_loop_add_timer(s->loop, blank_outputs, s);
	s->idle_suspend_timer = wl_event_loop_add_timer(s->loop, suspend_after_idle, s);
	s->idle_wake_timer = wl_event_loop_add_timer(s->loop, wake_outputs, s);
	if (!s->idle_blank_timer || !s->idle_suspend_timer || !s->idle_wake_timer) {
		tam_log_error("cannot create idle power timers");
		return false;
	}
	if (s->session) {
		s->idle_session_active.notify = on_session_active;
		wl_signal_add(&s->session->events.active, &s->idle_session_active);
	}
	s->new_idle_inhibitor.notify = on_new_inhibitor;
	wl_signal_add(&s->idle_inhibit_mgr->events.new_inhibitor,
				  &s->new_idle_inhibitor);
	return true;
}

void tp_idle_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->idle_session_active.notify)
		wl_list_remove(&s->idle_session_active.link);
	if (s->idle_blank_timer)
		wl_event_source_remove(s->idle_blank_timer);
	if (s->idle_suspend_timer)
		wl_event_source_remove(s->idle_suspend_timer);
	if (s->idle_wake_timer)
		wl_event_source_remove(s->idle_wake_timer);
	if (s->new_idle_inhibitor.notify) {
		wl_list_remove(&s->new_idle_inhibitor.link);
		s->new_idle_inhibitor.notify = NULL;
	}
	if (!s->idle_inhibitors.next)
		return;
	struct tp_idle_inhibitor *item, *tmp;
	wl_list_for_each_safe(item, tmp, &s->idle_inhibitors, link) {
		wl_list_remove(&item->destroy.link);
		wl_list_remove(&item->link);
		free(item);
	}
}

void tp_idle_notify_activity(struct tp_server *s) {
	if (!s || !s->idle_notifier || !s->seat)
		return;
	wlr_idle_notifier_v1_notify_activity(s->idle_notifier, s->seat);
	/* Retain failed wake requests on their monitors until a commit succeeds. */
	if (s->idle_blanked || s->idle_wake_pending)
		end_blank(s);
	s->idle_suspend_requested = false;
	arm_idle_timers(s);
}
