/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/swallow.h"
#include "tam-pane/client.h"
#include "tam-pane/events.h"
#include "tam-pane/launch_proc.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/mirror.h"
#include "tam-pane/monitor.h"
#include "tam-pane/rules.h"
#include "tam-pane/server.h"
#include <string.h>
#include <tam.h>

enum {
	SWALLOW_MAX_ANCESTORS = 16,
};

static bool is_terminal(const struct tp_client *c) {
	const char *app_id = tp_client_app_id(c);
	return app_id && strcmp(app_id, "tam-last") == 0;
}

static bool env_opted_out(pid_t pid) {
	char val[32];
	if (!tp_proc_env(pid, "TAM_NO_SWALLOW", val, sizeof(val)))
		return false;
	return val[0] != '\0' && strcmp(val, "0") != 0;
}

/* Search in focus_stack order so that when multiple tam-last windows share a
 * PID (tam-last --server), the most recently focused eligible window wins. */
static struct tp_client *find_terminal_by_pid(struct tp_server *s,
											  const struct tp_client *child,
											  pid_t pid) {
	struct tp_client *c;
	tp_list_for_each(c, &s->focus_stack, flink) {
		if (c == child || !c->mapped || c->floating || c->scratchpad ||
			c->swallowed_by || !c->tags || !c->mon)
			continue;
		if (!is_terminal(c))
			continue;
		if (tp_client_pid(c) == pid)
			return c;
	}
	return NULL;
}

static struct tp_client *find_ancestor_terminal(struct tp_client *child) {
	pid_t pid = tp_client_pid(child);
	if (pid <= 1)
		return NULL;
	pid_t at = tp_proc_parent(pid);
	for (int depth = 0; at > 1 && depth < SWALLOW_MAX_ANCESTORS;
		 depth++, at = tp_proc_parent(at)) {
		struct tp_client *term = find_terminal_by_pid(child->server, child, at);
		if (term)
			return term;
	}
	return NULL;
}

static bool replace_on_monitor(struct tp_monitor *m, struct tp_client *old_c,
							   struct tp_client *new_c) {
	if (!m || !old_c || !new_c || old_c == new_c)
		return false;
	struct tp_monitor *lead = tp_mirror_lead(m);
	bool replaced = false;
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		if (tp_layout_replace(&lead->layouts[i], old_c, new_c))
			replaced = true;
		if (m->focus[i] == old_c)
			m->focus[i] = new_c;
		if (lead != m && lead->focus[i] == old_c)
			lead->focus[i] = new_c;
	}
	return replaced;
}

bool tp_swallow_try(struct tp_client *child, const struct tp_rule_result *rule) {
	if (!child || !child->server || child->swallowed)
		return false;
	struct tp_server *s = child->server;
	if (!s->settings.swallow)
		return false;
	if (rule && rule->has_swallow && !rule->swallow)
		return false;
	if (rule && (rule->has_tags || rule->has_monitor))
		return false;
	if (child->floating || child->scratchpad || is_terminal(child))
		return false;
	pid_t pid = tp_client_pid(child);
	if (pid <= 1 || env_opted_out(pid))
		return false;

	struct tp_client *term = find_ancestor_terminal(child);
	if (!term)
		return false;

	/* Make sure term is in its monitor's layout before we replace its slot. */
	tp_arrange_flush(s);

	/* Drop child from any prior slot (e.g. a launch frame it took over). */
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
			if (m->focus[i] == child)
				m->focus[i] = NULL;
		}
		tp_monitor_forget(m, child);
	}

	struct tp_monitor *mon = term->mon;
	tp_tags_t tags = term->tags;
	child->mon = mon;
	child->tags = tags;

	replace_on_monitor(mon, term, child);

	/* Hide tam-last by giving it tag 0 (visible on no monitor). */
	term->tags = 0;
	tp_client_set_scene_enabled(term, false);
	tp_list_for_each(m, &s->monitors, link) {
		for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
			if (m->focus[i] == term)
				m->focus[i] = NULL;
		}
	}

	child->swallowed = term;
	term->swallowed_by = child;

	tp_events_emit_window(s, TP_EVENT_WINDOW_CHANGE, term, false);
	tam_log_debug("swallow: window 0x%llx replaced tam-last 0x%llx (tags 0x%x)",
				  (unsigned long long)child->id, (unsigned long long)term->id,
				  tags);
	return true;
}

void tp_swallow_release(struct tp_client *child, bool had_focus) {
	if (!child || !child->swallowed)
		return;
	struct tp_server *s = child->server;
	struct tp_client *term = child->swallowed;
	child->swallowed = NULL;
	term->swallowed_by = NULL;

	if (!term->mapped)
		return;

	struct tp_monitor *target_mon = child->mon ? child->mon : term->mon;
	tp_tags_t target_tags = child->tags ? child->tags : tp_tag_mask(1);

	if (target_mon)
		replace_on_monitor(target_mon, child, term);

	term->mon = target_mon;
	term->tags = target_tags;

	if (had_focus) {
		tp_list_remove(&term->flink);
		tp_list_insert(&s->focus_stack, &term->flink);
	}

	tp_events_emit_window(s, TP_EVENT_WINDOW_CHANGE, term, false);
	tam_log_debug("swallow: restored tam-last 0x%llx on tags 0x%x",
				  (unsigned long long)term->id, target_tags);
}

void tp_swallow_cancel(struct tp_client *term) {
	if (!term || !term->swallowed_by)
		return;
	term->swallowed_by->swallowed = NULL;
	term->swallowed_by = NULL;
}
