/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>

/* DRM_MODE_TYPE_PREFERRED = (1 << 3) in <drm_mode.h>. */
#define TP_DRM_MODE_TYPE_PREFERRED (1u << 3)

struct tp_kms_output *tp_kms_output_from_wlr(struct tp_hw_output *wlr) {
	if (!wlr || wlr->impl != &tp_kms_output_impl)
		return NULL;
	struct tp_kms_output *out = tp_container_of(wlr, out, wlr);
	return out;
}

bool tp_backend_set_pending_gamma(struct tp_hw_output *output,
		struct tp_color_transform *tr) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(output);
	if (!out)
		return false;
	tp_color_transform_unref(out->pending_gamma);
	out->pending_gamma = tp_color_transform_ref(tr);
	out->pending_gamma_active = true;
	return true;
}

/* The commit that made gamma_blob succeeded: remember what it came from. */
void tp_kms_output_keep_gamma(struct tp_kms_output *out) {
	struct tp_color_transform *tr =
		out->pending_gamma_active ? out->pending_gamma : NULL;
	if (tr)
		tp_color_transform_ref(tr);
	tp_color_transform_unref(out->gamma_shown);
	out->gamma_shown = tr;
}

void tp_backend_clear_pending_gamma(struct tp_hw_output *output) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(output);
	if (!out)
		return;
	tp_color_transform_unref(out->pending_gamma);
	out->pending_gamma = NULL;
	out->pending_gamma_active = false;
}

struct tp_kms_output *tp_kms_find_output(struct tp_kms_backend *b,
	uint32_t connector_id) {
	struct tp_kms_output *out;
	tp_list_for_each(out, &b->outputs, link) {
		if (out->connector_id == connector_id)
			return out;
	}
	return NULL;
}

static int32_t calc_refresh_mhz(const struct tam_kms_mode *m) {
	if (m->htotal == 0 || m->vtotal == 0)
		return (int32_t)(m->vrefresh * 1000u);
	uint64_t num = (uint64_t)m->clock * 1000000ull;
	uint64_t den = (uint64_t)m->htotal * (uint64_t)m->vtotal;
	if (m->vscan > 1)
		den *= m->vscan;
	if (den == 0)
		return (int32_t)(m->vrefresh * 1000u);
	return (int32_t)((num + den / 2) / den);
}

static void clear_modes(struct tp_kms_output *out) {
	struct tp_hw_output_mode *m, *tmp;
	tp_list_for_each_safe(m, tmp, &out->wlr.modes, link) {
		tp_list_remove(&m->link);
		struct tp_kms_mode *km = tp_container_of(m, km, wlr);
		free(km);
	}
	out->wlr.current_mode = NULL;
}

static bool mode_already_present(struct tp_kms_output *out,
	const struct tam_kms_mode *m) {
	struct tp_hw_output_mode *existing;
	tp_list_for_each(existing, &out->wlr.modes, link) {
		struct tp_kms_mode *km = tp_container_of(existing, km, wlr);
		if (km->kms.clock == m->clock &&
			km->kms.hdisplay == m->hdisplay &&
			km->kms.vdisplay == m->vdisplay &&
			km->kms.htotal == m->htotal &&
			km->kms.vtotal == m->vtotal &&
			km->kms.flags == m->flags)
			return true;
	}
	return false;
}

static void populate_modes(struct tp_kms_output *out,
	const struct tam_kms_connector *conn) {
	/* Never free existing wlr_output_mode entries while wlr_output is alive:
	 * current_mode, wlr_output_management_v1, and states hold pointers to them. */
	for (size_t i = 0; i < conn->mode_count; ++i) {
		if (mode_already_present(out, &conn->modes[i]))
			continue;
		struct tp_kms_mode *km = calloc(1, sizeof(*km));
		if (!km)
			break;
		km->kms = conn->modes[i];
		km->wlr.width = conn->modes[i].hdisplay;
		km->wlr.height = conn->modes[i].vdisplay;
		km->wlr.refresh = calc_refresh_mhz(&conn->modes[i]);
		km->wlr.preferred = (conn->modes[i].type & TP_DRM_MODE_TYPE_PREFERRED) != 0;
		tp_list_insert(out->wlr.modes.prev, &km->wlr.link);
	}
}

static void populate_formats_and_gamma(struct tp_kms_output *out,
	const struct tam_kms_connector *conn) {
	struct tp_kms_backend *b = out->backend;
	tp_hw_drm_format_set_finish(&out->primary_formats);
	out->primary_formats = (struct tp_hw_drm_format_set){0};
	out->gamma_size = 0;
	if (!b->snap)
		return;

	/* Gamma LUT size from current or first possible CRTC. */
	for (size_t c = 0; c < b->snap->crtc_count; ++c) {
		if ((conn->possible_crtcs & (1u << c)) == 0)
			continue;
		if (b->snap->crtcs[c].gamma_lut_size > 0) {
			out->gamma_size = b->snap->crtcs[c].gamma_lut_size;
			if (b->snap->crtcs[c].id == conn->crtc_id)
				break;
		}
	}

	/* Primary plane IN_FORMATS union across compatible primary planes. */
	for (size_t p = 0; p < b->snap->plane_count; ++p) {
		const struct tam_kms_plane *pl = &b->snap->planes[p];
		if (pl->type != TAM_KMS_PLANE_PRIMARY)
			continue;
		if ((pl->possible_crtcs & conn->possible_crtcs) == 0)
			continue;
		for (size_t f = 0; f < pl->format_count; ++f) {
			const struct tam_kms_format *fmt = &pl->formats[f];
			if (fmt->modifier_count == 0) {
				/* Implicit modifier fallback (DRM_FORMAT_MOD_INVALID). */
				tp_hw_drm_format_set_add(&out->primary_formats, fmt->fourcc,
					UINT64_C(0x00ffffffffffffff));
			} else {
				for (size_t m = 0; m < fmt->modifier_count; ++m) {
					tp_hw_drm_format_set_add(&out->primary_formats,
						fmt->fourcc, fmt->modifiers[m]);
				}
			}
		}
	}
}

void tp_kms_output_update_from_snapshot(struct tp_kms_output *out,
	const struct tam_kms_connector *conn) {
	out->wlr.phys_width = (int32_t)conn->mm_width;
	out->wlr.phys_height = (int32_t)conn->mm_height;
	out->wlr.non_desktop = conn->non_desktop;
	populate_modes(out, conn);
	populate_formats_and_gamma(out, conn);
}

struct tp_kms_output *tp_kms_output_create(struct tp_kms_backend *b,
	const struct tam_kms_connector *conn) {
	struct tp_kms_output *out = calloc(1, sizeof(*out));
	if (!out)
		return NULL;
	out->backend = b;
	out->connector_id = conn->id;
	snprintf(out->name, sizeof(out->name), "%s", conn->name);

	struct tp_hw_output_state init_state;
	tp_hw_output_state_init(&init_state);
	tp_hw_output_init(&out->wlr, &b->wlr, &tp_kms_output_impl, &init_state);
	tp_hw_output_state_finish(&init_state);

	tp_hw_output_set_name(&out->wlr, out->name);
	tp_hw_output_set_description(&out->wlr, out->name);
	out->wlr.adaptive_sync_supported = false;

	tp_kms_output_update_from_snapshot(out, conn);
	tp_list_insert(b->outputs.prev, &out->link);
	return out;
}

bool tp_kms_output_validate_state(const struct tp_kms_output *out,
	const struct tp_hw_output_state *state) {
	if (!out || !state)
		return false;

	/* Reject unsupported output state features per P8 architecture. */
	if ((state->committed & TP_HW_OUTPUT_STATE_LAYERS) && state->layers_len > 0)
		return false;
	if (state->committed & TP_HW_OUTPUT_STATE_IMAGE_DESCRIPTION)
		return false;
	if (state->committed & (TP_HW_OUTPUT_STATE_WAIT_TIMELINE |
			TP_HW_OUTPUT_STATE_SIGNAL_TIMELINE))
		return false;
	if ((state->committed & TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED) &&
		state->adaptive_sync_enabled)
		return false;
	if (state->tearing_page_flip)
		return false;

	return true;
}

bool tp_kms_output_resolve_mode(const struct tp_kms_output *out,
	const struct tp_hw_output_state *state, struct tam_kms_mode *dst) {
	if (state && (state->committed & TP_HW_OUTPUT_STATE_MODE)) {
		if (state->mode_type == TP_HW_OUTPUT_STATE_MODE_FIXED && state->mode) {
			struct tp_kms_mode *km = tp_container_of(state->mode, km, wlr);
			*dst = km->kms;
			return true;
		}
		if (state->mode_type == TP_HW_OUTPUT_STATE_MODE_CUSTOM) {
			struct tp_hw_output_mode *m;
			tp_list_for_each(m, &out->wlr.modes, link) {
				if (m->width == state->custom_mode.width &&
					m->height == state->custom_mode.height &&
					(state->custom_mode.refresh == 0 ||
					 abs(m->refresh - state->custom_mode.refresh) <= 1000)) {
					struct tp_kms_mode *km = tp_container_of(m, km, wlr);
					*dst = km->kms;
					return true;
				}
			}
			return false;
		}
	}
	if (out->has_mode) {
		*dst = out->mode;
		return true;
	}
	struct tp_hw_output_mode *pref = tp_hw_output_preferred_mode((struct tp_hw_output *)&out->wlr);
	if (pref) {
		struct tp_kms_mode *km = tp_container_of(pref, km, wlr);
		*dst = km->kms;
		return true;
	}
	return false;
}

void tp_kms_output_release_pending(struct tp_kms_output *out) {
	struct tp_kms_backend *b = out->backend;
	if (out->pending_fb.owned && b->ops.fb_destroy) {
		struct tam_kms_error err;
		b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &out->pending_fb, &err);
	}
	out->pending_fb = (struct tam_kms_fb){0};
	if (out->pending_buf) {
		tp_hw_buffer_unlock(out->pending_buf);
		out->pending_buf = NULL;
	}
	out->flip_pending = false;
	out->flip_queued = false;
}

void tp_kms_output_release_front(struct tp_kms_output *out) {
	struct tp_kms_backend *b = out->backend;
	if (out->front_fb.owned && b->ops.fb_destroy) {
		struct tam_kms_error err;
		b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &out->front_fb, &err);
	}
	out->front_fb = (struct tam_kms_fb){0};
	if (out->front_buf) {
		tp_hw_buffer_unlock(out->front_buf);
		out->front_buf = NULL;
	}
}

static bool output_test(struct tp_hw_output *wlr_out,
	const struct tp_hw_output_state *state) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out)
		return false;
	struct tp_hw_backend_output_state bs = {.output = wlr_out, .base = *state};
	return tp_kms_test_or_commit(out->backend, &bs, 1, false);
}

static bool output_commit(struct tp_hw_output *wlr_out,
	const struct tp_hw_output_state *state) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out)
		return false;
	struct tp_hw_backend_output_state bs = {.output = wlr_out, .base = *state};
	return tp_kms_test_or_commit(out->backend, &bs, 1, true);
}

static size_t output_get_gamma_size(struct tp_hw_output *wlr_out) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	return out ? out->gamma_size : 0;
}

static const struct tp_hw_drm_format_set *output_get_primary_formats(
	struct tp_hw_output *wlr_out, uint32_t buffer_caps) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out || !(buffer_caps & TP_HW_BUFFER_CAP_DMABUF))
		return NULL;
	return &out->primary_formats;
}

static bool output_set_cursor(struct tp_hw_output *wlr_out,
	struct tp_hw_buffer *buffer, int hotspot_x, int hotspot_y) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out)
		return false;
	return tp_kms_output_set_cursor(out, buffer, hotspot_x, hotspot_y);
}

static bool output_move_cursor(struct tp_hw_output *wlr_out, int x, int y) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out)
		return false;
	return tp_kms_output_move_cursor(out, x, y);
}

static void output_destroy(struct tp_hw_output *wlr_out) {
	struct tp_kms_output *out = tp_kms_output_from_wlr(wlr_out);
	if (!out)
		return;
	struct tp_kms_backend *b = out->backend;
	tp_kms_cancel_idle_frame(out);
	tp_list_remove(&out->link);
	/* Emit events.destroy and clean up wlroots output state while name/modes
	 * are still intact, before freeing the backend output struct. */
	tp_hw_output_finish(&out->wlr);

	tp_kms_output_release_pending(out);
	tp_kms_output_release_front(out);
	if (out->cursor_buf) {
		tp_hw_buffer_unlock(out->cursor_buf);
		out->cursor_buf = NULL;
	}
	if (out->mode_blob.owned && b->ops.blob_destroy) {
		struct tam_kms_error err;
		b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &out->mode_blob, &err);
	}
	if (out->gamma_blob.owned && b->ops.blob_destroy) {
		struct tam_kms_error err;
		b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &out->gamma_blob, &err);
	}
	tp_color_transform_unref(out->pending_gamma);
	tp_color_transform_unref(out->gamma_shown);
	tp_hw_drm_format_set_finish(&out->primary_formats);
	clear_modes(out);
	free(out);
}

const struct tp_hw_output_impl tp_kms_output_impl = {
	.set_cursor = output_set_cursor,
	.move_cursor = output_move_cursor,
	.destroy = output_destroy,
	.test = output_test,
	.commit = output_commit,
	.get_gamma_size = output_get_gamma_size,
	.get_primary_formats = output_get_primary_formats,
};
