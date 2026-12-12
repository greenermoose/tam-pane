/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/native_scene.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/monitor.h"
#include "tam-pane/focus.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/scene.h"
#include "tam-pane/server.h"
#include "tam-pane/session_lock.h"
#include <stdlib.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif
#include "tam-pane/output_layout.h"
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_output_management_v1.h>
#endif
#include "tam-pane/xdg_output.h"

#ifndef TP_NATIVE_PRODUCTION
void tp_output_mgmt_update(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return;
#else
	if (!s || !s->output_mgr || s->stopping || s->output_mgmt_applying)
		return;

	struct wlr_output_configuration_v1 *cfg =
		wlr_output_configuration_v1_create();
	if (!cfg)
		return;

	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (!m->output)
			continue;
		struct wlr_output_configuration_head_v1 *head =
			wlr_output_configuration_head_v1_create(cfg, m->output);
		if (!head)
			continue;
		struct tp_rect box;
		tp_output_layout_get_box(s->output_layout, m->output, &box);
		head->state.enabled = m->output->enabled;
		if (!tp_rect_empty(&box)) {
			head->state.x = box.x;
			head->state.y = box.y;
		}
	}

	wlr_output_manager_v1_set_configuration(s->output_mgr, cfg);

#endif
}

static void apply_or_test(struct tp_server *s,
						  struct wlr_output_configuration_v1 *config,
						  bool test_only) {
	if (!s || !config || s->stopping) {
		if (config) {
			wlr_output_configuration_v1_send_failed(config);
			wlr_output_configuration_v1_destroy(config);
		}
		return;
	}

	size_t states_len = 0;
	struct tp_hw_backend_output_state *states =
		wlr_output_configuration_v1_build_state(config, &states_len);
	if (!states) {
		wlr_output_configuration_v1_send_failed(config);
		wlr_output_configuration_v1_destroy(config);
		return;
	}

	bool ok = tp_backend_registry_test_or_commit(&s->backends, states,
		states_len, !test_only);

	if (ok && !test_only) {
		s->output_mgmt_applying = true;
		struct wlr_output_configuration_head_v1 *head;
		/* Establish new enabled outputs before displacing any windows. */
		for (int pass = 0; pass < 2; pass++) {
		tp_list_for_each(head, &config->heads, link) {
			if ((pass == 0) != head->state.enabled)
				continue;
			struct tp_hw_output *out = head->state.output;
			if (!out)
				continue;
			struct tp_monitor *m = out->data;
			if (head->state.enabled) {
				tp_output_layout_add(s->output_layout, out, head->state.x,
					head->state.y);
				if (m)
					tp_monitor_output_management_state(s, m, true);
			} else {
				if (m)
					tp_monitor_output_management_state(s, m, false);
				tp_output_layout_remove(s->output_layout, out);
			}
		}
		}
		s->output_mgmt_applying = false;
		tp_desktop_update(s);
		tp_arrange_all(s);
		tp_session_lock_arrange(s);
		tp_focus_refresh(s);
		tp_output_mgmt_update(s);
	}

	for (size_t i = 0; i < states_len; i++)
		tp_hw_output_state_finish(&states[i].base);
	free(states);

	if (ok)
		wlr_output_configuration_v1_send_succeeded(config);
	else
		wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);
}

static void on_apply(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, output_mgr_apply);
	apply_or_test(s, data, false);
}

static void on_test(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, output_mgr_test);
	apply_or_test(s, data, true);
}

static void on_set_gamma(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, gamma_set);
	struct wlr_gamma_control_manager_v1_set_gamma_event *event = data;
	struct tp_monitor *m = event && event->output ? event->output->data : NULL;
	if (m)
		tp_scene_damage_output(m);
}

bool tp_output_mgmt_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	s->xdg_output_mgr =
		tp_xdg_output_manager_create(s->display, s->output_layout);
	if (!s->xdg_output_mgr) {
		tam_log_error("cannot create zxdg_output_manager_v1");
		return false;
	}

	s->output_mgr = wlr_output_manager_v1_create(s->display);
	if (!s->output_mgr) {
		tam_log_error("cannot create zwlr_output_manager_v1");
		return false;
	}
	s->output_mgr_apply.notify = on_apply;
	tp_signal_add(&s->output_mgr->events.apply, &s->output_mgr_apply);
	s->output_mgr_test.notify = on_test;
	tp_signal_add(&s->output_mgr->events.test, &s->output_mgr_test);

	s->gamma_mgr = wlr_gamma_control_manager_v1_create(s->display);
	if (!s->gamma_mgr) {
		tam_log_error("cannot create zwlr_gamma_control_manager_v1");
		return false;
	}
	s->gamma_set.notify = on_set_gamma;
	tp_signal_add(&s->gamma_mgr->events.set_gamma, &s->gamma_set);
	return true;

#endif
}

void tp_output_mgmt_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->output_mgr_apply.notify) {
		tp_list_remove(&s->output_mgr_apply.link);
		s->output_mgr_apply.notify = NULL;
	}
	if (s->output_mgr_test.notify) {
		tp_list_remove(&s->output_mgr_test.link);
		s->output_mgr_test.notify = NULL;
	}
	if (s->gamma_set.notify) {
		tp_list_remove(&s->gamma_set.link);
		s->gamma_set.notify = NULL;
	}
}
#else
void tp_output_mgmt_update(struct tp_server *s) {
	if (s && !s->stopping)
		tp_native_outputs_changed(s);
}
#endif
