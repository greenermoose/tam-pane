/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/workspace.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/input.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/visuals.h"
#include "tam-pane/tags.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_ext_workspace_v1.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif
#include "tam-pane/output_layout.h"

struct tp_workspace_entry {
	struct tp_monitor *mon;
	unsigned int tag;
	struct wlr_ext_workspace_handle_v1 *handle;
};

struct tp_monitor_workspaces {
	struct wlr_ext_workspace_group_handle_v1 *group;
	struct tp_workspace_entry entries[TP_TAG_COUNT];
};

static const char *const mode_names[] = { "set\n", "mirror\n", "omarchy\n" };

void tp_desktop_init(struct tp_server *s) {
	s->desktop_mode = TP_DESKTOP_SET;
	tp_tagview_init(&s->desktop_set, tp_tag_mask(1));
	tp_tagview_init(&s->desktop_mirror, tp_tag_mask(1));
	char *path = tam_xdg_path(TAM_XDG_STATE, "tam-pane", "desktop-mode", false);
	size_t len = 0;
	char *saved = path ? tam_fs_read(path, 16, &len) : NULL;
	for (unsigned int i = 0; saved && i < 3; i++) {
		if (len == strlen(mode_names[i]) && memcmp(saved, mode_names[i], len) == 0)
			s->desktop_mode = (enum tp_desktop_mode)i;
	}
	free(saved);
	free(path);
}

static unsigned int set_width(const struct tp_server *s) {
	return s->desktop_outputs < TP_TAG_COUNT ? s->desktop_outputs : TP_TAG_COUNT;
}

static bool in_set_mode(const struct tp_server *s) {
	return s->desktop_outputs > 1 && s->desktop_mode == TP_DESKTOP_SET;
}

unsigned int tp_desktop_count(const struct tp_server *s) {
	return in_set_mode(s) ? TP_TAG_COUNT / set_width(s) : TP_TAG_COUNT;
}

static int output_order(const struct tp_monitor *a, const struct tp_monitor *b) {
	if (a->area.x != b->area.x)
		return a->area.x < b->area.x ? -1 : 1;
	if (a->area.y != b->area.y)
		return a->area.y < b->area.y ? -1 : 1;
	return strcmp(a->output->name, b->output->name);
}

struct tp_monitor *tp_desktop_output(struct tp_server *s, unsigned int index) {
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->desktop_index == index)
			return m;
	}
	return NULL;
}

static tp_tags_t set_tags(const struct tp_server *s, unsigned int index,
                          tp_tags_t sets) {
	unsigned int width = set_width(s);
	if (index >= width)
		return 0;
	tp_tags_t tags = 0;
	for (unsigned int n = 1; n <= tp_desktop_count(s); n++) {
		if (sets & tp_tag_mask(n))
			tags |= tp_tag_mask((n - 1) * width + index + 1);
	}
	return tags;
}

static struct tp_tagview *selector(struct tp_monitor *m) {
	struct tp_server *s = m->server;
	if (s->desktop_outputs < 2)
		return &m->view;
	if (s->desktop_mode == TP_DESKTOP_SET)
		return &s->desktop_set;
	if (s->desktop_mode == TP_DESKTOP_MIRROR)
		return &s->desktop_mirror;
	return &m->view;
}

tp_tags_t tp_desktop_selection(struct tp_monitor *m) {
	return tp_tagview_current(selector(m));
}

static void publish_view(struct tp_monitor *m, tp_tags_t before) {
	struct tp_server *s = m->server;
	tp_tags_t after = tp_tagview_current(&m->view);
	if (before == after)
		return;
	tp_visuals_notify_tag_change(s, m, before, after);
	tp_events_emit_tag(s, m, before, after);
	tp_workspace_sync_monitor(m);
}

static void apply_views(struct tp_server *s) {
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->desktop_index == UINT_MAX)
			continue;
		tp_tags_t before = tp_tagview_current(&m->view);
		struct tp_tagview view = *selector(m);
		if (in_set_mode(s)) {
			for (unsigned int i = 0; i < 2; i++)
				view.slot[i] = set_tags(s, m->desktop_index, view.slot[i]);
		}
		m->view = view;
		publish_view(m, before);
	}
	tp_arrange_all(s);
}

static bool desktop_output_available(const struct tp_monitor *m) {
	return !m->disabled && tp_output_layout_get(m->server->output_layout, m->output);
}

void tp_desktop_update(struct tp_server *s) {
	if (s->stopping)
		return;
	unsigned int old_count = s->desktop_outputs;
	s->desktop_outputs = 0;
	bool reordered = false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (desktop_output_available(m))
			s->desktop_outputs++;
	}
	tp_list_for_each(m, &s->monitors, link) {
		unsigned int old_index = m->desktop_index;
		m->desktop_index = UINT_MAX;
		if (!desktop_output_available(m)) {
			reordered |= old_index != UINT_MAX;
			continue;
		}
		m->desktop_index = 0;
		struct tp_monitor *other;
		tp_list_for_each(other, &s->monitors, link) {
			if (desktop_output_available(other) && output_order(other, m) < 0)
				m->desktop_index++;
		}
		reordered |= m->desktop_index != old_index;
		if (s->desktop_mode == TP_DESKTOP_OMARCHY) {
			if (old_count > 1 && s->desktop_outputs < 2)
				m->independent_view = m->view;
			if (old_count < 2 && s->desktop_outputs > 1)
				m->view = m->independent_view;
		}
		if (old_count > 1 && s->desktop_outputs == 1) {
			for (unsigned int i = 0; i < 2; i++) {
				if (!m->view.slot[i])
					m->view.slot[i] = tp_tag_mask(1);
			}
		}
	}
	if (in_set_mode(s)) {
		unsigned int count = tp_desktop_count(s);
		tp_tags_t valid_sets = (1u << count) - 1u;
		for (unsigned int i = 0; i < 2; i++) {
			s->desktop_set.slot[i] &= valid_sets;
			if (!s->desktop_set.slot[i])
				s->desktop_set.slot[i] = tp_tag_mask(count);
		}
	}
	if (old_count > 1 || s->desktop_outputs > 1)
		apply_views(s);
	if ((reordered || old_count != s->desktop_outputs) && s->selmon) {
		tp_tags_t tags = tp_tagview_current(&s->selmon->view);
		tp_events_emit_tag(s, s->selmon, tags, tags);
		struct tp_client *focused = tp_focused(s);
		if (focused && desktop_output_available(s->selmon)
#ifndef TP_NATIVE_PRODUCTION
				&& !s->layer_popup
#endif
				) {
			bool visible = false;
			tp_list_for_each(m, &s->monitors, link)
				visible |= tp_client_visible_on(focused, m);
			if (!visible)
				tp_focus_refresh(s);
		}
	}
}

bool tp_desktop_cycle(struct tp_server *s) {
	if (s->desktop_outputs < 2)
		return false;
	enum tp_desktop_mode next = (s->desktop_mode + 1) % 3;
	char *path = tam_xdg_path(TAM_XDG_STATE, "tam-pane", "desktop-mode", true);
	bool saved = path && tam_fs_write_atomic(path, mode_names[next],
		strlen(mode_names[next]), TAM_FS_REPLACE_LINK, 0600) >= 0;
	free(path);
	if (!saved)
		tam_log_warn("desktop: could not save mode");
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->desktop_index == UINT_MAX)
			continue;
		if (s->desktop_mode == TP_DESKTOP_OMARCHY)
			m->independent_view = m->view;
		if (next == TP_DESKTOP_OMARCHY) {
			tp_tags_t before = tp_tagview_current(&m->view);
			m->view = m->independent_view;
			publish_view(m, before);
		}
	}
	s->desktop_mode = next;
	tp_pointer_cancel_grab(s, NULL);
	tp_desktop_update(s);
	tp_focus_refresh(s);
	/* Refresh clients even when each output already showed the chosen tags. */
	if (s->selmon) {
		tp_tags_t tags = tp_tagview_current(&s->selmon->view);
		tp_events_emit_tag(s, s->selmon, tags, tags);
	}
	return true;
}

static void change_selection(struct tp_monitor *m, tp_tags_t before) {
	struct tp_server *s = m->server;
	tp_pointer_cancel_grab(s, NULL);
	if (s->desktop_outputs < 2 || s->desktop_mode == TP_DESKTOP_OMARCHY) {
		publish_view(m, before);
		if (s->desktop_outputs < 2)
			tp_arrange(m);
		else
			tp_arrange_all(s);
	} else {
		apply_views(s);
	}
	if (s->selmon == m || (s->desktop_outputs > 1 &&
		s->desktop_mode != TP_DESKTOP_OMARCHY))
		tp_focus_refresh(s);
}

bool tp_desktop_select(struct tp_monitor *m, unsigned int number, bool toggle) {
	if (!m || m->desktop_index == UINT_MAX || !number || number > tp_desktop_count(m->server))
		return false;
	tp_tags_t before = tp_tagview_current(&m->view);
	struct tp_tagview *view = selector(m);
	tp_tags_t mask = tp_tag_mask(number);
	bool changed = toggle ? tp_tagview_toggle(view, mask) : tp_tagview_show(view, mask);
	if (changed)
		change_selection(m, before);
	return true;
}

void tp_desktop_back(struct tp_monitor *m) {
	if (!m || m->desktop_index == UINT_MAX)
		return;
	tp_tags_t before = tp_tagview_current(&m->view);
	struct tp_tagview *view = selector(m);
	tp_tags_t selection = tp_tagview_current(view);
	tp_tagview_back(view);
	if (selection != tp_tagview_current(view))
		change_selection(m, before);
}

/* External workspace handles address a real tag even in Set Mode. */
bool tp_desktop_tag(struct tp_monitor *m, unsigned int tag, bool toggle) {
	if (!m || !tag || tag > TP_TAG_COUNT)
		return false;
	if (in_set_mode(m->server))
		tag = (tag - 1) / set_width(m->server) + 1;
	return tp_desktop_select(m, tag, toggle);
}

bool tp_desktop_reveal(struct tp_client *c) {
	struct tp_server *s = c->server;
	struct tp_monitor *m = s->selmon;
	if (tp_client_visible_on(c, m))
		return true;
	if (tp_client_visible_on(c, c->mon)) {
		s->selmon = c->mon;
		return true;
	}
	if (!c->mon || c->scratchpad)
		return false;
	for (unsigned int tag = 1; tag <= TP_TAG_COUNT; tag++) {
		if (!(c->tags & tp_tag_mask(tag)) || !tp_desktop_tag(c->mon, tag, false))
			continue;
		m = c->mon;
		if (in_set_mode(s))
			m = tp_desktop_output(s, (tag - 1) % set_width(s));
		if (tp_client_visible_on(c, m)) {
			s->selmon = m;
			return true;
		}
	}
	return false;
}

#ifndef TP_NATIVE_PRODUCTION
static void on_commit(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, workspace_commit);
	struct wlr_ext_workspace_v1_commit_event *ev = data;
	if (s->locked || s->stopping || !ev || !ev->requests)
		return;

	struct wlr_ext_workspace_v1_request *req;
	tp_list_for_each(req, ev->requests, link) {
		struct wlr_ext_workspace_handle_v1 *ws = NULL;
		bool activate = false;
		if (req->type == WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE) {
			ws = req->activate.workspace;
			activate = true;
		} else if (req->type == WLR_EXT_WORKSPACE_V1_REQUEST_DEACTIVATE) {
			ws = req->deactivate.workspace;
			activate = false;
		} else {
			continue;
		}
		if (!ws || !ws->data)
			continue;

		struct tp_workspace_entry *e = ws->data;
		if (!activate) {
			uint32_t cur = tp_tagview_current(&e->mon->view);
			if ((cur & tp_tag_mask(e->tag)) == 0)
				continue;
		}
		tp_desktop_tag(e->mon, e->tag, !activate);
	}
}

bool tp_workspace_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	s->workspace_mgr = wlr_ext_workspace_manager_v1_create(s->display, 1);
	if (!s->workspace_mgr) {
		tam_log_error("cannot create ext_workspace_manager_v1");
		return false;
	}
	s->workspace_commit.notify = on_commit;
	tp_signal_add(&s->workspace_mgr->events.commit, &s->workspace_commit);
	return true;

#endif
}

void tp_workspace_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->workspace_commit.notify)
		tp_list_remove(&s->workspace_commit.link);
	s->workspace_commit.notify = NULL;
}

void tp_workspace_monitor_init(struct tp_monitor *m) {
#ifdef TP_NATIVE_PRODUCTION
	(void)m;
	return;
#else
	if (!m || !m->server || !m->server->workspace_mgr || m->workspaces)
		return;
	struct tp_server *s = m->server;

	struct tp_monitor_workspaces *mw = calloc(1, sizeof(*mw));
	if (!mw)
		return;
	mw->group = wlr_ext_workspace_group_handle_v1_create(s->workspace_mgr, 0);
	if (!mw->group) {
		free(mw);
		return;
	}
	wlr_ext_workspace_group_handle_v1_output_enter(mw->group, m->output);

	const char *out_name =
		(m->output && m->output->name) ? m->output->name : "output";
	uint32_t caps = EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE |
					EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_DEACTIVATE;

	for (unsigned int i = 0; i < TP_TAG_COUNT; i++) {
		unsigned int tag = i + 1;
		char id[96], name[16];
		snprintf(id, sizeof(id), "%s:%u", out_name, tag);
		snprintf(name, sizeof(name), "%u", tag);

		struct wlr_ext_workspace_handle_v1 *ws =
			wlr_ext_workspace_handle_v1_create(s->workspace_mgr, id, caps);
		if (!ws)
			continue;
		uint32_t coord = i;
		wlr_ext_workspace_handle_v1_set_name(ws, name);
		wlr_ext_workspace_handle_v1_set_coordinates(ws, &coord, 1);
		wlr_ext_workspace_handle_v1_set_group(ws, mw->group);
		mw->entries[i].mon = m;
		mw->entries[i].tag = tag;
		mw->entries[i].handle = ws;
		ws->data = &mw->entries[i];
	}

	m->workspaces = mw;
	tp_workspace_sync_monitor(m);

#endif
}

void tp_workspace_monitor_finish(struct tp_monitor *m) {
	if (!m || !m->workspaces)
		return;
	struct tp_monitor_workspaces *mw = m->workspaces;
	m->workspaces = NULL;
	for (unsigned int i = 0; i < TP_TAG_COUNT; i++) {
		if (mw->entries[i].handle) {
			mw->entries[i].handle->data = NULL;
			wlr_ext_workspace_handle_v1_destroy(mw->entries[i].handle);
		}
	}
	if (mw->group)
		wlr_ext_workspace_group_handle_v1_destroy(mw->group);
	free(mw);
}

void tp_workspace_sync_monitor(struct tp_monitor *m) {
	if (!m || !m->workspaces)
		return;
	tp_tags_t cur = tp_tagview_current(&m->view);
	for (unsigned int i = 0; i < TP_TAG_COUNT; i++) {
		struct wlr_ext_workspace_handle_v1 *ws =
			m->workspaces->entries[i].handle;
		if (!ws)
			continue;
		bool active = (cur & tp_tag_mask(i + 1)) != 0;
		wlr_ext_workspace_handle_v1_set_active(ws, active);
	}
	tp_native_tags_changed(m->server);
}
#else
void tp_workspace_monitor_init(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
void tp_workspace_monitor_finish(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
void tp_workspace_sync_monitor(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
#endif
