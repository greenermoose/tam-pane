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
#include "tam-pane/screen.h"
#include "tam-pane/security.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/shortcuts_inhibit.h"
#include "tam-pane/spawn.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <tam.h>
#include <unistd.h>
#include "tam-pane/platform/native.h"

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
	tp_pointer_refocus_now(s);
	tp_idle_lock_changed(s);
	tp_events_emit_session_lock(s, false);
	tp_screen_notify_lock(s, false);
	tam_log_info("session unlocked");
}

static void enter_lock(struct tp_server *s) {
	s->locked = true;
	tp_keyboard_cancel_pending_releases(s);
	tp_capture_unfreeze(s);
	tp_pointer_cancel_grab(s, NULL);

	if (s->focused_client)
		tp_client_set_activated(s->focused_client, false);
	s->focused_layer = NULL;

	set_non_lock_layers_enabled(s, false);
	tp_native_lock_changed(s);
	rebuild_bg_covers(s);
}

static void notify_locked(struct tp_server *s) {
	tp_idle_update_inhibit(s);
	tp_idle_lock_changed(s);
	tp_events_emit_session_lock(s, true);
	tp_screen_notify_lock(s, true);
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

size_t tp_session_lock_mapped_surface_count(const struct tp_server *s) {
	if (!s)
		return 0;
	size_t n = 0;
	return n + tp_native_lock_surface_count(s);
}

bool tp_session_lock_init(struct tp_server *s) {
	(void)s;
	return true;
}

void tp_session_lock_finish(struct tp_server *s) {
	if (!s)
		return;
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
}

void tp_session_lock_arrange(struct tp_server *s) {
	if (!s || !s->locked || s->stopping)
		return;
	rebuild_bg_covers(s);
}


bool tp_session_lock_launch_argv(struct tp_server *s, const char *const argv[]) {
	if (!s || !s->native_scene || !argv || !argv[0] || !*argv[0])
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
	return false;
}

void tp_session_lock_launch(struct tp_server *s, const char *cmd) {
	if (!s || !cmd || !*cmd)
		return;
	const char *argv[] = {"/bin/sh", "-c", cmd, NULL};
	tp_session_lock_launch_argv(s, argv);
}
