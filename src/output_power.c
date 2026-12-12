/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/output_power.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/monitor.h"
#include "tam-pane/nested.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#else
#include "tam-pane/platform/native.h"
#endif

static bool set_power(struct tp_server *s, struct tp_hw_output *output,
					  bool enable, bool idle) {
	if (!s || !output || s->stopping)
		return false;

	if (!enable && tp_output_is_nested(output)) {
		/*
		 * On a nested Wayland backend, committing enabled=false unmaps and
		 * tears down the nested host window, leaving the nested session
		 * unreachable. Leave the nested output enabled so the locker's
		 * software black frame blanks the window instead.
		 */
		tam_log_info("output-power: ignoring OFF on nested Wayland output %s",
					 output->name ? output->name : "(unnamed)");
		return true;
	}
	/* B31: power is not layout. A monitor the user disabled stays off;
	 * lighting it would show a black screen outside the layout. */
	const struct tp_monitor *m = output->data;
	if (enable && m && m->output == output && m->disabled) {
		tam_log_info("output-power: ignoring ON for disabled output %s",
					 output->name ? output->name : "(unnamed)");
		return false;
	}
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, enable);
	bool ok = tp_hw_output_commit_state(output, &state);
	tp_hw_output_state_finish(&state);
	if (!ok) {
		tam_log_warn("output-power: cannot set output %s %s",
					 output->name ? output->name : "(unnamed)",
					 enable ? "on" : "off");
		return false;
	}
	tp_output_mgmt_update(s);
	if (output->name)
		tp_events_emit_output_power(s, output->name, enable, idle);
	return true;
}

bool tp_output_power_set(struct tp_server *s, struct tp_hw_output *output,
						 bool enable) {
	if (!set_power(s, output, enable, false))
		return false;
	struct tp_monitor *m = output->data;
	if (m)
		m->idle_powered_off = false;
	return true;
}

bool tp_output_power_set_idle(struct tp_server *s, struct tp_hw_output *output,
							  bool enable) {
	return !tp_output_is_nested(output) && set_power(s, output, enable, true);
}

#ifndef TP_NATIVE_PRODUCTION
static void on_set_mode(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, output_power_set_mode);
	struct wlr_output_power_v1_set_mode_event *ev = data;
	if (!ev || !ev->output || s->stopping)
		return;

	bool enable = ev->mode == ZWLR_OUTPUT_POWER_V1_MODE_ON;
	tp_output_power_set(s, ev->output, enable);
}

bool tp_output_power_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	s->output_power_mgr = wlr_output_power_manager_v1_create(s->display);
	if (!s->output_power_mgr) {
		tam_log_error("cannot create zwlr_output_power_manager_v1");
		return false;
	}
	s->output_power_set_mode.notify = on_set_mode;
	tp_signal_add(&s->output_power_mgr->events.set_mode,
				  &s->output_power_set_mode);
	return true;

#endif
}

void tp_output_power_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->output_power_set_mode.notify) {
		tp_list_remove(&s->output_power_set_mode.link);
		s->output_power_set_mode.notify = NULL;
	}
}
#endif
