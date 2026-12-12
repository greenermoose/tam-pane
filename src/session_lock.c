/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/session_lock.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/wire/server.h"
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/layer.h"
#include "tam-pane/monitor.h"
#include "tam-pane/security.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/shortcuts_inhibit.h"
#include "tam-pane/spawn.h"
#include "tam-pane/text_input.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <tam.h>
#include <unistd.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_lock_surface {
	struct tp_list link; /* tp_server.lock_surfaces */
	struct tp_server *server;
	struct tp_monitor *mon;
	struct tp_hw_session_lock_surface_v1 *lock_surface;
	struct tp_scene_node *tp_tree;
	struct tp_scene_node *tp_content;
	struct tp_listener map;
	struct tp_listener destroy;
};

static void set_non_lock_layers_enabled(struct tp_server *s, bool enabled) {
	for (int i = 0; i < TP_LAYER_LOCK; i++)
		s->layer_enabled[i] = enabled;
}

static void rebuild_bg_covers(struct tp_server *s) {
	if (!s)
		return;
	if (s->lock_bg_tree) {
		tp_scene_node_destroy(s->lock_bg_tree);
		s->lock_bg_tree = NULL;
	}
	if (!s->locked)
		return;

	s->lock_bg_tree = tp_scene_tree_anchor(s, TP_LAYER_LOCK,
		TP_SCENE_ANCHOR_BEFORE);
	if (!s->lock_bg_tree)
		return;
	tp_scene_node_lower_to_bottom(s->lock_bg_tree);

	static const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->area.w <= 0 || m->area.h <= 0)
			continue;
		struct tp_scene_node *rect = tp_scene_rect_create(s->lock_bg_tree,
			m->area.w, m->area.h, black);
		if (rect)
			tp_scene_node_set_position(rect, m->area.x, m->area.y, NULL, NULL);
	}
}

#ifndef TP_NATIVE_PRODUCTION
static void focus_any_lock_surface(struct tp_server *s) {
	struct tp_lock_surface *ls;
	tp_list_for_each(ls, &s->lock_surfaces, link) {
		if (ls->lock_surface && ls->lock_surface->surface->mapped &&
			ls->mon == s->selmon) {
			tp_keyboard_enter(s, ls->lock_surface->surface);
			return;
		}
	}
	tp_list_for_each(ls, &s->lock_surfaces, link) {
		if (ls->lock_surface && ls->lock_surface->surface->mapped) {
			tp_keyboard_enter(s, ls->lock_surface->surface);
			return;
		}
	}
	if (s->seat)
		wlr_seat_keyboard_notify_clear_focus(s->seat);
}

static void detach_active_lock_listeners(struct tp_server *s) {
	if (s->lock_new_surface.notify) {
		tp_list_remove(&s->lock_new_surface.link);
		s->lock_new_surface.notify = NULL;
	}
	if (s->lock_unlock.notify) {
		tp_list_remove(&s->lock_unlock.link);
		s->lock_unlock.notify = NULL;
	}
	if (s->lock_destroy.notify) {
		tp_list_remove(&s->lock_destroy.link);
		s->lock_destroy.notify = NULL;
	}
}

static void on_lock_surface_map(struct tp_listener *l, void *data) {
	struct tp_lock_surface *ls = tp_container_of(l, ls, map);
	struct tp_server *s = ls->server;
	if (!s->locked || s->stopping)
		return;
	if (!s->seat->keyboard_state.focused_surface || ls->mon == s->selmon)
		tp_keyboard_enter(s, ls->lock_surface->surface);
	tp_idle_update_inhibit(s);
}

static void on_lock_surface_destroy(struct tp_listener *l, void *data) {
	struct tp_lock_surface *ls = tp_container_of(l, ls, destroy);
	struct tp_server *s = ls->server;
	struct tp_hw_surface *surf = ls->lock_surface->surface;

	tp_list_remove(&ls->map.link);
	tp_list_remove(&ls->destroy.link);
	tp_list_remove(&ls->link);
	if (ls->tp_tree)
		tp_scene_node_destroy(ls->tp_tree);
	free(ls);

	if (s->stopping)
		return;
	if (s->seat && s->seat->keyboard_state.focused_surface == surf)
		focus_any_lock_surface(s);
	tp_idle_update_inhibit(s);
}

static void on_lock_new_surface(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, lock_new_surface);
	struct tp_hw_session_lock_surface_v1 *lsurf = data;
	struct tp_monitor *m = lsurf->output ? lsurf->output->data : NULL;
	if (!m)
		return;

	struct tp_lock_surface *ls = calloc(1, sizeof(*ls));
	if (!ls) {
		tam_log_error("session-lock: out of memory");
		return;
	}
	ls->server = s;
	ls->mon = m;
	ls->lock_surface = lsurf;
	ls->tp_tree = tp_scene_tree_anchor(s, TP_LAYER_LOCK,
		TP_SCENE_ANCHOR_AFTER);
	ls->tp_content =
		ls->tp_tree ? tp_scene_surface_create(ls->tp_tree) : NULL;
	if (!ls->tp_content ||
		!tp_scene_surface_bind(ls->tp_content, lsurf->surface)) {
		tp_scene_node_destroy(ls->tp_tree);
		free(ls);
		return;
	}
	tp_scene_node_set_position(ls->tp_tree, m->area.x, m->area.y, NULL, NULL);
	wlr_session_lock_surface_v1_configure(lsurf, (uint32_t)m->area.w,
										  (uint32_t)m->area.h);
	tp_list_insert(&s->lock_surfaces, &ls->link);

	ls->map.notify = on_lock_surface_map;
	tp_signal_add(&lsurf->surface->events.map, &ls->map);
	ls->destroy.notify = on_lock_surface_destroy;
	tp_signal_add(&lsurf->events.destroy, &ls->destroy);
}

#endif
static void leave_lock(struct tp_server *s) {
	s->locked = false;
	tp_keyboard_cancel_pending_releases(s);

	if (s->stopping)
		return;
	rebuild_bg_covers(s);
	set_non_lock_layers_enabled(s, true);
	tp_native_lock_changed(s);
	tp_idle_update_inhibit(s);
	tp_focus_refresh(s);
#ifndef TP_NATIVE_PRODUCTION
	tp_shortcuts_inhibit_update(s);
#endif
	tp_pointer_refocus_now(s);
	tp_idle_lock_changed(s);
	tp_events_emit_session_lock(s, false);
	tam_log_info("session unlocked");
}

#ifndef TP_NATIVE_PRODUCTION
static void on_lock_unlock(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, lock_unlock);
	detach_active_lock_listeners(s);
	s->active_lock = NULL;
	leave_lock(s);
}

static void on_lock_destroy(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, lock_destroy);
	detach_active_lock_listeners(s);
	s->active_lock = NULL;
	if (s->stopping)
		return;
	if (s->locked) {
		/* Fail-locked per ext-session-lock-v1: a crashing locker must never
		 * unlock the session. Black covers stay up and bindings stay gated
		 * until a newly launched locker takes over and unlocks. */
		tam_log_warn("session locker exited without unlocking; session stays locked");
		if (s->seat) {
			wlr_seat_keyboard_notify_clear_focus(s->seat);
			wlr_seat_pointer_clear_focus(s->seat);
		}
		rebuild_bg_covers(s);
		tp_idle_update_inhibit(s);
	}
}

#endif
static void enter_lock(struct tp_server *s) {
	s->locked = true;
#ifndef TP_NATIVE_PRODUCTION
	tp_layer_popup_cancel(s);
#endif
	tp_keyboard_cancel_pending_releases(s);
	tp_capture_unfreeze(s);
	tp_pointer_cancel_grab(s, NULL);
#ifndef TP_NATIVE_PRODUCTION
	tp_shortcuts_inhibit_update(s);
	tp_text_input_set_focus(s, NULL);
#endif

	if (s->focused_client)
		tp_client_set_activated(s->focused_client, false);
	s->focused_layer = NULL;
#ifndef TP_NATIVE_PRODUCTION
	if (s->seat) {
		if (s->seat->drag)
			wlr_seat_pointer_end_grab(s->seat);
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		wlr_seat_pointer_clear_focus(s->seat);
	}
#endif

	set_non_lock_layers_enabled(s, false);
	tp_native_lock_changed(s);
	rebuild_bg_covers(s);
}

static void notify_locked(struct tp_server *s) {
	tp_idle_update_inhibit(s);
	tp_idle_lock_changed(s);
	tp_events_emit_session_lock(s, true);
	tam_log_info("session locked");
}

void tp_session_lock_set_native(struct tp_server *s, bool locked) {
	if (s->stopping)
		return;
	s->native_lock = locked;
	if (locked) {
		enter_lock(s);
		notify_locked(s);
	} else {
		leave_lock(s);
	}
}

#ifndef TP_NATIVE_PRODUCTION
static void on_new_lock(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, new_session_lock);
	struct wlr_session_lock_v1 *lock = data;

	if (s->active_lock || s->native_lock) {
		tam_log_warn("session already locked by an active locker; refusing second lock");
		wlr_session_lock_v1_destroy(lock);
		return;
	}

	s->active_lock = lock;
	enter_lock(s);

	s->lock_new_surface.notify = on_lock_new_surface;
	tp_signal_add(&lock->events.new_surface, &s->lock_new_surface);
	s->lock_unlock.notify = on_lock_unlock;
	tp_signal_add(&lock->events.unlock, &s->lock_unlock);
	s->lock_destroy.notify = on_lock_destroy;
	tp_signal_add(&lock->events.destroy, &s->lock_destroy);

	wlr_session_lock_v1_send_locked(lock);
	notify_locked(s);
}

#endif
size_t tp_session_lock_mapped_surface_count(const struct tp_server *s) {
	if (!s)
		return 0;
	size_t n = 0;
#ifndef TP_NATIVE_PRODUCTION
	const struct tp_lock_surface *ls;
	tp_list_for_each(ls, &s->lock_surfaces, link) {
		if (ls->lock_surface && ls->lock_surface->surface &&
			ls->lock_surface->surface->mapped)
			n++;
	}
#endif
	return n + tp_native_lock_surface_count(s);
}

bool tp_session_lock_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	tp_list_init(&s->lock_surfaces);
	s->session_lock_mgr = wlr_session_lock_manager_v1_create(s->display);
	if (!s->session_lock_mgr) {
		tam_log_error("cannot create ext_session_lock_manager_v1");
		return false;
	}
	s->new_session_lock.notify = on_new_lock;
	tp_signal_add(&s->session_lock_mgr->events.new_lock, &s->new_session_lock);
	return true;

#endif
}

void tp_session_lock_finish(struct tp_server *s) {
	if (!s)
		return;
#ifndef TP_NATIVE_PRODUCTION
	if (s->new_session_lock.notify) {
		tp_list_remove(&s->new_session_lock.link);
		s->new_session_lock.notify = NULL;
	}
	detach_active_lock_listeners(s);
	s->active_lock = NULL;
#endif
	s->native_lock = false;
	s->locked = false;
	if (s->lock_bg_tree) {
		tp_scene_node_destroy(s->lock_bg_tree);
		s->lock_bg_tree = NULL;
	}
}

void tp_session_lock_monitor_destroy(struct tp_server *s, struct tp_monitor *m) {
	if (!s || !m)
		return;
#ifndef TP_NATIVE_PRODUCTION
	struct tp_lock_surface *ls;
	tp_list_for_each(ls, &s->lock_surfaces, link) {
		if (ls->mon == m)
			ls->mon = NULL;
	}
#endif
}

void tp_session_lock_arrange(struct tp_server *s) {
	if (!s || !s->locked || s->stopping)
		return;
	rebuild_bg_covers(s);
#ifndef TP_NATIVE_PRODUCTION
	struct tp_lock_surface *ls;
	tp_list_for_each(ls, &s->lock_surfaces, link) {
		if (!ls->mon || !ls->lock_surface)
			continue;
		/* A disabled monitor has no area: hide, do not move to (0,0). */
		if (ls->tp_tree)
			tp_scene_node_set_enabled(ls->tp_tree, !ls->mon->disabled);
		if (ls->mon->disabled)
			continue;
		if (ls->tp_tree)
			tp_scene_node_set_position(ls->tp_tree, ls->mon->area.x,
				ls->mon->area.y, NULL, NULL);
		if (ls->mon->area.w > 0 && ls->mon->area.h > 0)
			wlr_session_lock_surface_v1_configure(
				ls->lock_surface, (uint32_t)ls->mon->area.w,
				(uint32_t)ls->mon->area.h);
	}
#endif
}

#ifndef TP_NATIVE_PRODUCTION
void tp_session_lock_focus_surface(struct tp_server *s,
								   struct tp_hw_surface *surface) {
	if (!s || !s->locked || !surface)
		return;
	if (!wlr_session_lock_surface_v1_try_from_wlr_surface(surface))
		return;
	tp_keyboard_enter(s, surface);
}
#endif

bool tp_session_lock_launch_argv(struct tp_server *s, const char *const argv[]) {
#ifndef TP_NATIVE_PRODUCTION
	if (!s || !s->display || s->locker_client || !argv || !argv[0] || !*argv[0])
#else
	if (!s || !s->native_scene || !argv || !argv[0] || !*argv[0])
#endif
		return false;
	int sv[2] = {-1, -1};
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0) {
		tam_log_error("session-lock: socketpair failed: %s", strerror(errno));
		return false;
	}
	if (s->native_public) {
		if (tp_native_locker_running(s)) {
			close(sv[0]);
			close(sv[1]);
			return false;
		}
		if (!tp_server_adopt_native_peer(s, sv[0], TP_WIRE_ROLE_LOCKER)) {
			close(sv[1]);
			return false;
		}
		if (tp_spawn_with_fd_argv(argv, sv[1]))
			return true;
		tp_native_drop_locker(s);
		return false;
	}
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_client *cl = wl_client_create(s->display, sv[0]);
	if (!cl) {
		tam_log_error("session-lock: wl_client_create failed");
		close(sv[0]);
		close(sv[1]);
		return false;
	}
	tp_security_set_locker_client(s, cl);
	if (!tp_spawn_with_fd_argv(argv, sv[1])) {
		wl_client_destroy(cl);
		return false;
	}
	return true;
#else
	return false;
#endif
}

void tp_session_lock_launch(struct tp_server *s, const char *cmd) {
	if (!s || !cmd || !*cmd)
		return;
	const char *argv[] = {"/bin/sh", "-c", cmd, NULL};
	tp_session_lock_launch_argv(s, argv);
}
