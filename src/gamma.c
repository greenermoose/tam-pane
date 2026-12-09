/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Compositor-owned color temperature / gamma LUT control (0.2.16).
 */
#include "tam-pane/gamma.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include <stdlib.h>
#include <tam.h>
#include <wlr/render/color.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output.h>

static void schedule_all_outputs(struct tp_server *s) {
	if (!s || s->stopping)
		return;
	struct tp_monitor *m;
	wl_list_for_each(m, &s->monitors, link) {
		tp_scene_damage_output(m);
	}
}

void tp_gamma_init(struct tp_server *s) {
	if (!s)
		return;
	s->gamma_temp = TP_GAMMA_TEMP_IDENTITY;
	s->gamma_serial = 0;
	s->gamma_transform = NULL;
	s->gamma_fallback_warned = false;
}

void tp_gamma_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->gamma_transform) {
		wlr_color_transform_unref(s->gamma_transform);
		s->gamma_transform = NULL;
	}
	s->gamma_temp = TP_GAMMA_TEMP_IDENTITY;
	s->gamma_serial = 0;
	s->gamma_fallback_warned = false;
}

bool tp_gamma_set(struct tp_server *s, uint32_t kelvin) {
	if (!s || s->stopping)
		return false;
	if (kelvin < TP_GAMMA_TEMP_MIN || kelvin > TP_GAMMA_TEMP_MAX)
		return false;

	struct wlr_color_transform *next = NULL;
	if (kelvin != TP_GAMMA_TEMP_IDENTITY) {
		uint16_t r[TP_GAMMA_LUT_SIZE];
		uint16_t g[TP_GAMMA_LUT_SIZE];
		uint16_t b[TP_GAMMA_LUT_SIZE];
		tp_gamma_fill_lut(kelvin, TP_GAMMA_LUT_SIZE, r, g, b);
		next = wlr_color_transform_init_lut_3x1d(TP_GAMMA_LUT_SIZE, r, g, b);
		if (!next) {
			tam_log_error("gamma: cannot create color transform for %uK",
						  kelvin);
			return false;
		}
	}

	uint32_t prev = s->gamma_temp;
	if (s->gamma_transform)
		wlr_color_transform_unref(s->gamma_transform);
	s->gamma_transform = next;
	s->gamma_temp = kelvin;
	s->gamma_serial++;
	s->gamma_fallback_warned = false;

	schedule_all_outputs(s);
	if (prev != kelvin)
		tp_events_emit_gamma(s, kelvin, kelvin != TP_GAMMA_TEMP_IDENTITY);
	tam_log_info("gamma: set temperature to %uK%s", kelvin,
				 kelvin == TP_GAMMA_TEMP_IDENTITY ? " (identity)" : "");
	return true;
}

void tp_gamma_reset(struct tp_server *s) {
	tp_gamma_set(s, TP_GAMMA_TEMP_IDENTITY);
}

struct wlr_color_transform *tp_gamma_transform_for_output(
	struct tp_server *s, struct wlr_output *output) {
	if (!s || !s->gamma_transform || s->gamma_temp == TP_GAMMA_TEMP_IDENTITY)
		return NULL;
	size_t lut_size = output ? wlr_output_get_gamma_size(output) : 0;
	if (lut_size < 2 || lut_size == TP_GAMMA_LUT_SIZE || lut_size > 65536)
		return wlr_color_transform_ref(s->gamma_transform);
	uint16_t *r = malloc(lut_size * sizeof(uint16_t));
	uint16_t *g = malloc(lut_size * sizeof(uint16_t));
	uint16_t *b = malloc(lut_size * sizeof(uint16_t));
	if (!r || !g || !b) {
		free(r);
		free(g);
		free(b);
		return wlr_color_transform_ref(s->gamma_transform);
	}
	tp_gamma_fill_lut(s->gamma_temp, lut_size, r, g, b);
	struct wlr_color_transform *tr =
		wlr_color_transform_init_lut_3x1d(lut_size, r, g, b);
	free(r);
	free(g);
	free(b);
	return tr ? tr : wlr_color_transform_ref(s->gamma_transform);
}

bool tp_gamma_commit_output(struct tp_server *s, struct tp_monitor *m,
	struct wlr_output_state *state) {
	if (!s || !m || !m->output || !state)
		return false;
	struct wlr_output *output = m->output;
	struct wlr_gamma_control_v1 *client_gamma =
		s->gamma_mgr ? wlr_gamma_control_manager_v1_get_control(s->gamma_mgr,
			output) : NULL;
	bool applying_gamma = !client_gamma && m->gamma_serial != s->gamma_serial;
	struct wlr_color_transform *gamma_tr = NULL;
	if (client_gamma) {
		wlr_gamma_control_v1_apply(client_gamma, state);
	} else if (applying_gamma) {
		gamma_tr = tp_gamma_transform_for_output(s, output);
		wlr_output_state_set_color_transform(state, gamma_tr);
	}
	bool ok = wlr_output_commit_state(output, state);
	if (!ok && applying_gamma) {
		wlr_output_state_set_color_transform(state, NULL);
		state->committed &= ~WLR_OUTPUT_STATE_COLOR_TRANSFORM;
		ok = wlr_output_commit_state(output, state);
		if (!s->gamma_fallback_warned) {
			tam_log_warn("gamma: output %s rejected color transform; "
				"committed without night-light LUT",
				output->name ? output->name : "(unnamed)");
			s->gamma_fallback_warned = true;
		}
	}
	if (applying_gamma)
		m->gamma_serial = s->gamma_serial;
	if (gamma_tr)
		wlr_color_transform_unref(gamma_tr);
	return ok;
}
