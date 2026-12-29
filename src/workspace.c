/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/workspace.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/input.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/mirror.h"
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
#include "tam-pane/platform/native.h"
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

static const char *const mode_names[] = { "tuple\n", "mirror\n", "wend\n" };

void tp_desktop_init(struct tp_server *s) {
	s->desktop_mode = TP_DESKTOP_TUPLE;
	tp_tagview_init(&s->desktop_tuple, tp_tag_mask(1));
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

static unsigned int tuple_width(const struct tp_server *s) {
	return s->desktop_outputs < TP_TAG_COUNT ? s->desktop_outputs : TP_TAG_COUNT;
}

static bool in_tuple_mode(const struct tp_server *s) {
	return s->desktop_outputs > 1 && s->desktop_mode == TP_DESKTOP_TUPLE;
}

unsigned int tp_desktop_count(const struct tp_server *s) {
	return in_tuple_mode(s) ? TP_TAG_COUNT / tuple_width(s) : TP_TAG_COUNT;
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

static tp_tags_t tuple_tags(const struct tp_server *s, unsigned int index,
                          tp_tags_t sets) {
	unsigned int width = tuple_width(s);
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
	if (s->desktop_mode == TP_DESKTOP_TUPLE)
		return &s->desktop_tuple;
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
		if (in_tuple_mode(s)) {
			for (unsigned int i = 0; i < 2; i++)
				view.slot[i] = tuple_tags(s, m->desktop_index, view.slot[i]);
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
		if (s->desktop_mode == TP_DESKTOP_WEND) {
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
	if (in_tuple_mode(s)) {
		unsigned int count = tp_desktop_count(s);
		tp_tags_t valid_sets = (1u << count) - 1u;
		for (unsigned int i = 0; i < 2; i++) {
			s->desktop_tuple.slot[i] &= valid_sets;
			if (!s->desktop_tuple.slot[i])
				s->desktop_tuple.slot[i] = tp_tag_mask(count);
		}
	}
	if (old_count > 1 || s->desktop_outputs > 1)
		apply_views(s);
	if ((reordered || old_count != s->desktop_outputs) && s->selmon) {
		tp_tags_t tags = tp_tagview_current(&s->selmon->view);
		tp_events_emit_tag(s, s->selmon, tags, tags);
		struct tp_client *focused = tp_focused(s);
		if (focused && desktop_output_available(s->selmon)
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
		if (s->desktop_mode == TP_DESKTOP_WEND)
			m->independent_view = m->view;
		if (next == TP_DESKTOP_WEND) {
			tp_tags_t before = tp_tagview_current(&m->view);
			m->view = m->independent_view;
			publish_view(m, before);
		}
	}
	s->desktop_mode = next;
	tp_mirror_reset(s, NULL);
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

static void change_selection(struct tp_monitor *m, tp_tags_t before,
		struct tp_monitor *target) {
	struct tp_server *s = m->server;
	tp_pointer_cancel_grab(s, NULL);
	if (s->desktop_outputs < 2 || s->desktop_mode == TP_DESKTOP_WEND) {
		publish_view(m, before);
		if (s->desktop_outputs < 2)
			tp_arrange(m);
		else
			tp_arrange_all(s);
	} else {
		apply_views(s);
	}
	/* Refresh focus once, on the destination, after all views are ready. */
	if (target)
		tp_monitor_focus(s, target);
	else if (s->selmon == m || (s->desktop_outputs > 1 &&
		s->desktop_mode != TP_DESKTOP_WEND))
		tp_focus_refresh(s);
}

static bool select_number(struct tp_monitor *m, unsigned int number, bool toggle,
		struct tp_monitor *target) {
	if (!m || m->desktop_index == UINT_MAX || !number || number > tp_desktop_count(m->server))
		return false;
	tp_tags_t before = tp_tagview_current(&m->view);
	struct tp_tagview *view = selector(m);
	tp_tags_t mask = tp_tag_mask(number);
	bool changed = toggle ? tp_tagview_toggle(view, mask) : tp_tagview_show(view, mask);
	if (changed)
		change_selection(m, before, target);
	else if (target && target != m->server->selmon)
		tp_monitor_focus(m->server, target);
	return true;
}

bool tp_desktop_select(struct tp_monitor *m, unsigned int number, bool toggle) {
	return select_number(m, number, toggle, NULL);
}

void tp_desktop_back(struct tp_monitor *m) {
	if (!m || m->desktop_index == UINT_MAX)
		return;
	tp_tags_t before = tp_tagview_current(&m->view);
	struct tp_tagview *view = selector(m);
	tp_tags_t selection = tp_tagview_current(view);
	tp_tagview_back(view);
	if (selection != tp_tagview_current(view))
		change_selection(m, before, NULL);
}

static bool select_tag(struct tp_monitor *m, unsigned int tag, bool toggle, bool focus) {
	if (!m || !tag || tag > TP_TAG_COUNT)
		return false;
	struct tp_server *s = m->server;
	if (!in_tuple_mode(s))
		return tp_desktop_select(m, tag, toggle);
	unsigned int width = tuple_width(s);
	struct tp_monitor *target = focus ? tp_desktop_output(s, (tag - 1) % width) : NULL;
	return select_number(m, (tag - 1) / width + 1, toggle, target);
}

bool tp_desktop_tag(struct tp_monitor *m, unsigned int tag, bool toggle) {
	return select_tag(m, tag, toggle, false);
}

void tp_desktop_key(struct tp_server *s, unsigned int tag, bool toggle) {
	select_tag(s->selmon, tag, toggle, !toggle);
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
		if (in_tuple_mode(s))
			m = tp_desktop_output(s, (tag - 1) % tuple_width(s));
		if (tp_client_visible_on(c, m)) {
			s->selmon = m;
			return true;
		}
	}
	return false;
}

void tp_workspace_monitor_init(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
void tp_workspace_monitor_finish(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
void tp_workspace_sync_monitor(struct tp_monitor *m) {
	tp_native_tags_changed(m->server);
}
