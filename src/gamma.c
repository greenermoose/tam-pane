/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Compositor-owned color temperature / gamma LUT control (0.2.16).
 * P6 0.7.54: own tp_color_transform replaces wlr_color_transform;
 * the pending LUT reaches the KMS backend through
 * tp_backend_set_pending_gamma instead of wlr_output_state.
 */
#include "tam-pane/backend.h"
#include "tam-pane/color_transform.h"
#include "tam-pane/gamma.h"
#include "tam-pane/nested.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include <stdlib.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif

static void schedule_all_outputs(struct tp_server *s) {
	if (!s || s->stopping)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		tp_scene_damage_output(m);
	}
}

/* Build a transform straight from Kelvin at the given LUT size: one
 * allocation, ramps filled in place (no temporary ramp buffers). */
static struct tp_color_transform *transform_from_kelvin(uint32_t kelvin,
		size_t size) {
	struct tp_color_transform *tr = tp_color_transform_alloc(size);
	if (!tr)
		return NULL;
	tp_gamma_fill_lut(kelvin, size,
		tp_color_transform_lut(tr, 0),
		tp_color_transform_lut(tr, 1),
		tp_color_transform_lut(tr, 2));
	return tr;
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
	tp_color_transform_unref(s->gamma_transform);
	s->gamma_transform = NULL;
	s->gamma_temp = TP_GAMMA_TEMP_IDENTITY;
	s->gamma_serial = 0;
	s->gamma_fallback_warned = false;
}

bool tp_gamma_set(struct tp_server *s, uint32_t kelvin) {
	if (!s || s->stopping)
		return false;
	if (kelvin < TP_GAMMA_TEMP_MIN || kelvin > TP_GAMMA_TEMP_MAX)
		return false;

	struct tp_color_transform *next = NULL;
	if (kelvin != TP_GAMMA_TEMP_IDENTITY) {
		next = transform_from_kelvin(kelvin, TP_GAMMA_LUT_SIZE);
		if (!next) {
			tam_log_error("gamma: cannot create color transform for %uK",
						  kelvin);
			return false;
		}
	}

	uint32_t prev = s->gamma_temp;
	tp_color_transform_unref(s->gamma_transform);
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

struct tp_color_transform *tp_gamma_transform_for_output(
	struct tp_server *s, struct tp_hw_output *output) {
	if (!s || !s->gamma_transform || s->gamma_temp == TP_GAMMA_TEMP_IDENTITY)
		return NULL;
	size_t lut_size = output ? tp_hw_output_get_gamma_size(output) : 0;
	if (lut_size < 2 || lut_size == TP_GAMMA_LUT_SIZE || lut_size > 65536)
		return tp_color_transform_ref(s->gamma_transform);
	/* Rebuild at the output's native size from Kelvin (more accurate
	 * than resampling the 256-entry ramp); one allocation. */
	struct tp_color_transform *tr =
		transform_from_kelvin(s->gamma_temp, lut_size);
	return tr ? tr : tp_color_transform_ref(s->gamma_transform);
}

/* Client gamma ramps live in the public wlr_gamma_control_v1 table
 * (3 * ramp_size entries). NULL when the client set no ramp yet. */
#ifndef TP_NATIVE_PRODUCTION
static struct tp_color_transform *transform_from_client(
	struct wlr_gamma_control_v1 *control) {
	if (!control || !control->table || control->ramp_size < 2)
		return NULL;
	const uint16_t *r = control->table;
	const uint16_t *g = r + control->ramp_size;
	const uint16_t *b = g + control->ramp_size;
	return tp_color_transform_new(control->ramp_size, r, g, b);
}
#endif

bool tp_gamma_set_native_client(struct tp_monitor *m, const uint16_t *table,
	uint32_t size) {
	if (!m)
		return false;
	if (!table) {
		tp_gamma_clear_native_client(m);
		return true;
	}
	if (size < 2 || size > 65536)
		return false;
	struct tp_color_transform *tr = tp_color_transform_new(size, table,
		table + size, table + 2 * size);
	if (!tr)
		return false;
	tp_color_transform_unref(m->native_client_gamma);
	m->native_client_gamma = tr;
	m->gamma_dirty = true;
	tp_scene_damage_output(m);
	return true;
}

void tp_gamma_clear_native_client(struct tp_monitor *m) {
	if (!m || !m->native_client_gamma)
		return;
	tp_color_transform_unref(m->native_client_gamma);
	m->native_client_gamma = NULL;
	m->gamma_dirty = true;
	tp_scene_damage_output(m);
}

bool tp_gamma_commit_output(struct tp_server *s, struct tp_monitor *m,
	struct tp_hw_output_state *state, const struct tp_region *damage) {
	if (!s || !m || !m->output || !state)
		return false;
	struct tp_hw_output *output = m->output;
#ifndef TP_NATIVE_PRODUCTION
	struct wlr_gamma_control_v1 *client_gamma =
		s->gamma_mgr ? wlr_gamma_control_manager_v1_get_control(s->gamma_mgr,
			output) : NULL;
#else
	bool client_gamma = false;
#endif
	bool native_client = m->native_client_gamma != NULL;
	bool applying_gamma = !native_client && !client_gamma &&
		(m->gamma_dirty || m->gamma_serial != s->gamma_serial);
	struct tp_color_transform *gamma_tr = NULL;
	bool gamma_pushed = false;
	if (native_client && m->gamma_dirty) {
		gamma_tr = tp_color_transform_ref(m->native_client_gamma);
		gamma_pushed = tp_backend_set_pending_gamma(output, gamma_tr);
#ifndef TP_NATIVE_PRODUCTION
	} else if (client_gamma) {
		gamma_tr = transform_from_client(client_gamma);
		/* NULL clears the LUT, as wlr_gamma_control_v1_apply did. */
		gamma_pushed = tp_backend_set_pending_gamma(output, gamma_tr);
#endif
	} else if (applying_gamma) {
		gamma_tr = tp_gamma_transform_for_output(s, output);
		gamma_pushed = tp_backend_set_pending_gamma(output, gamma_tr);
	}
	bool ok = tp_output_commit_with_damage(output, state, damage);
	bool applied = ok && gamma_pushed;
	if (!ok && applying_gamma) {
		tp_backend_clear_pending_gamma(output);
		ok = tp_output_commit_with_damage(output, state, damage);
		if (!s->gamma_fallback_warned) {
			tam_log_warn("gamma: output %s rejected color transform; "
				"committed without night-light LUT",
				output->name ? output->name : "(unnamed)");
			s->gamma_fallback_warned = true;
		}
	}
	if (applied) {
		m->gamma_dirty = false;
		if (applying_gamma)
			m->gamma_serial = s->gamma_serial;
	}
	if (gamma_pushed)
		tp_backend_clear_pending_gamma(output);
	tp_color_transform_unref(gamma_tr);
	return ok;
}
