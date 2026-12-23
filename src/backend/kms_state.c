/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_internal.h"
#include "tam-pane/buffer.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include "tam-pane/platform/native.h"

static bool modes_equal(const struct tam_kms_mode *a,
	const struct tam_kms_mode *b) {
	return a->clock == b->clock && a->hdisplay == b->hdisplay &&
		a->vdisplay == b->vdisplay && a->htotal == b->htotal &&
		a->vtotal == b->vtotal && a->flags == b->flags;
}

static double mode_hz(const struct tam_kms_mode *m) {
	if (m->htotal == 0 || m->vtotal == 0)
		return (double)m->vrefresh;
	double den = (double)m->htotal * (double)m->vtotal;
	if (m->vscan > 1)
		den *= (double)m->vscan;
	return ((double)m->clock * 1000.0) / den;
}

struct tp_kms_cached_fb {
	struct tp_hw_addon addon;
	struct tp_list link; /* tp_kms_backend.fb_cache */
	struct tp_kms_backend *backend;
	struct tam_kms_fb fb;
	uint32_t fourcc;
};

static void cached_fb_free(struct tp_kms_cached_fb *c) {
	struct tp_kms_backend *b = c->backend;
	struct tam_kms_error err = {0};
	if (c->fb.owned && b->ops.fb_destroy)
		b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &c->fb, &err);
	tp_hw_addon_finish(&c->addon);
	tp_list_remove(&c->link);
	free(c);
}

static void cached_fb_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_kms_cached_fb *c = tp_container_of(addon, c, addon);
	cached_fb_free(c);
}

static const struct tp_hw_addon_interface cached_fb_impl = {
	.name = "tp_kms_fb",
	.destroy = cached_fb_addon_destroy,
};

static bool commit_cursor_plane(struct tp_kms_output *out, bool check);
static void add_pointer(struct tp_kms_output *out, struct tam_kms_request *req);
static void send_pointer(struct tp_kms_output *out);
static uint64_t flip_user_data(const struct tp_kms_output *out,
	uint32_t serial);

/* Send a frame or pointer update without waiting, and have the kernel
 * report when it is on screen. An output takes one at a time: until that
 * report, a pointer update is remembered and a frame is queued. Waiting
 * instead would stop the whole compositor for up to one refresh. */
static enum tam_kms_result submit(struct tp_kms_output *out,
	const struct tam_kms_request *req, struct tam_kms_error *err) {
	struct tp_kms_backend *b = out->backend;
	uint32_t serial = out->flip_serial + 1;
	if (serial == 0)
		serial = 1;
	enum tam_kms_result rc = b->ops.apply(b->ops_ctx, b->drm_fd, req,
		TAM_KMS_APPLY_NONBLOCK | TAM_KMS_APPLY_PAGE_FLIP_EVENT,
		flip_user_data(out, serial), err);
	if (rc == TAM_KMS_OK)
		out->flip_serial = serial;
	return rc;
}

/* Send a frame, with the pointer when it changed. If the kernel refuses
 * the pair, the frame goes alone and the pointer is drawn into frames. */
static bool submit_frame(struct tp_kms_output *out,
	const struct tam_kms_output_config *cfg, struct tam_kms_error *err) {
	struct tp_kms_backend *b = out->backend;
	struct tam_kms_request *req = b->scratch_req;
	if (!req || tam_kms_build_pageflip(b->snap, cfg, req, err) != TAM_KMS_OK)
		return false;
	bool pointer = out->cursor_dirty;
	if (pointer)
		add_pointer(out, req);
	enum tam_kms_result rc = submit(out, req, err);
	if (rc != TAM_KMS_OK && pointer && err->system_errno != EBUSY) {
		if (tam_kms_build_pageflip(b->snap, cfg, req, err) != TAM_KMS_OK)
			return false;
		rc = submit(out, req, err);
		if (rc == TAM_KMS_OK) {
			out->cursor_refused = true;
			out->cursor_dirty = false;
		}
		return rc == TAM_KMS_OK;
	}
	if (rc == TAM_KMS_OK && pointer) {
		out->cursor_shown = out->cursor_buf != NULL;
		out->cursor_dirty = false;
	}
	return rc == TAM_KMS_OK;
}

struct tp_kms_poison_fb {
	struct tp_hw_addon addon;
	struct tp_list link; /* tp_kms_backend.fb_poison */
};

static void poison_fb_free(struct tp_kms_poison_fb *p) {
	tp_list_remove(&p->link);
	tp_hw_addon_finish(&p->addon);
	free(p);
}

static void poison_fb_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_kms_poison_fb *p = tp_container_of(addon, p, addon);
	poison_fb_free(p);
}

static const struct tp_hw_addon_interface poison_fb_impl = {
	.name = "tp_kms_poison_fb",
	.destroy = poison_fb_addon_destroy,
};

void tp_kms_fb_cache_finish(struct tp_kms_backend *b) {
	struct tp_kms_cached_fb *c, *tmp;
	tp_list_for_each_safe(c, tmp, &b->fb_cache, link)
		cached_fb_free(c);
	struct tp_kms_poison_fb *p, *ptmp;
	tp_list_for_each_safe(p, ptmp, &b->fb_poison, link)
		poison_fb_free(p);
}

static uint32_t opaque_fourcc(uint32_t fourcc) {
	switch (fourcc) {
	case DRM_FORMAT_ARGB8888: return DRM_FORMAT_XRGB8888;
	case DRM_FORMAT_ABGR8888: return DRM_FORMAT_XBGR8888;
	case DRM_FORMAT_RGBA8888: return DRM_FORMAT_RGBX8888;
	case DRM_FORMAT_BGRA8888: return DRM_FORMAT_BGRX8888;
	case DRM_FORMAT_ARGB2101010: return DRM_FORMAT_XRGB2101010;
	case DRM_FORMAT_ABGR2101010: return DRM_FORMAT_XBGR2101010;
	default: return fourcc;
	}
}

/* The framebuffer for buf: imported once (PRIME + ADDFB2) and reused on
 * every later flip of the same buffer. *out_fb is a non-owned copy. */
static bool import_wlr_buffer(struct tp_kms_backend *b, struct tp_hw_buffer *buf,
	const struct tp_hw_drm_format_set *primary_formats,
	struct tam_kms_fb *out_fb, uint32_t *out_fourcc,
	struct tam_kms_error *err) {
	if (tp_hw_addon_find(&buf->addons, b, &poison_fb_impl)) {
		snprintf(err->message, sizeof(err->message),
			"buffer previously rejected by KMS");
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	struct tp_hw_addon *addon = tp_hw_addon_find(&buf->addons, b, &cached_fb_impl);
	struct tp_kms_cached_fb *c =
		addon ? tp_container_of(addon, c, addon) : NULL;
	if (!c) {
		struct tp_buffer view;
		if (!tp_buffer_resolve(buf, &view) || !view.has_dmabuf) {
			snprintf(err->message, sizeof(err->message),
				"buffer does not expose DMABUF attributes");
			err->code = TAM_KMS_UNSUPPORTED;
			return false;
		}
		struct tp_hw_dmabuf_attributes *attribs = &view.dmabuf;
		uint32_t fmt = attribs->format;
		if (primary_formats && primary_formats->len > 0 &&
				!tp_hw_drm_format_set_has(primary_formats, fmt,
					attribs->modifier)) {
			uint32_t opq = opaque_fourcc(fmt);
			if (opq != fmt && tp_hw_drm_format_set_has(primary_formats,
					opq, attribs->modifier)) {
				fmt = opq;
			}
		}
		bool allow_mod = !b->snap || !b->snap->addfb2_modifiers_known ||
			b->snap->addfb2_modifiers;
		struct tam_kms_dmabuf db = {0};
		db.width = (uint32_t)attribs->width;
		db.height = (uint32_t)attribs->height;
		db.fourcc = fmt;
		db.has_modifier = allow_mod &&
			(attribs->modifier != UINT64_C(0x00ffffffffffffff));
		db.modifier = attribs->modifier;
		db.num_planes = (size_t)attribs->n_planes;
		for (size_t i = 0; i < 4; ++i)
			db.fds[i] = -1;
		for (size_t i = 0; i < db.num_planes && i < 4; ++i) {
			db.fds[i] = attribs->fd[i];
			db.strides[i] = attribs->stride[i];
			db.offsets[i] = attribs->offset[i];
		}
		c = calloc(1, sizeof(*c));
		if (!c) {
			snprintf(err->message, sizeof(err->message), "out of memory");
			err->code = TAM_KMS_IO;
			return false;
		}
		if (b->ops.fb_import_dmabuf(b->ops_ctx, b->drm_fd, &db, &c->fb,
				err) != TAM_KMS_OK) {
			free(c);
			/* Negative FB poison cache (0.7.59): O(1) zero-syscall
			 * rejection on repeat direct-scanout probes. */
			struct tp_kms_poison_fb *p = calloc(1, sizeof(*p));
			if (p) {
				tp_hw_addon_init(&p->addon, &buf->addons, b, &poison_fb_impl);
				tp_list_insert(&b->fb_poison, &p->link);
			}
			return false;
		}
		c->backend = b;
		c->fourcc = fmt;
		tp_hw_addon_init(&c->addon, &buf->addons, b, &cached_fb_impl);
		tp_list_insert(&b->fb_cache, &c->link);
	}
	*out_fb = c->fb;
	out_fb->owned = false;
	if (out_fourcc)
		*out_fourcc = c->fourcc;
	return true;
}

static bool create_gamma_blob_from_transform(struct tp_kms_backend *b,
	const struct tp_color_transform *tr, size_t gamma_size,
	struct tam_kms_blob *out_blob, struct tam_kms_error *err) {
	*out_blob = (struct tam_kms_blob){0};
	if (!tr)
		return true; /* NULL transform clears GAMMA_LUT (blob_id = 0). */
	if (gamma_size == 0) {
		snprintf(err->message, sizeof(err->message), "CRTC has gamma_lut_size=0");
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	struct tam_kms_gamma_lut_entry *lut = calloc(gamma_size, sizeof(*lut));
	uint16_t *ramps = calloc(3 * gamma_size, sizeof(uint16_t));
	if (!lut || !ramps) {
		free(lut);
		free(ramps);
		err->code = TAM_KMS_NOMEM;
		err->system_errno = ENOMEM;
		return false;
	}
	if (!tp_color_transform_resample_u16(tr, gamma_size, ramps,
			ramps + gamma_size, ramps + 2 * gamma_size)) {
		free(lut);
		free(ramps);
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	for (size_t i = 0; i < gamma_size; ++i) {
		lut[i].red = ramps[i];
		lut[i].green = ramps[gamma_size + i];
		lut[i].blue = ramps[2 * gamma_size + i];
	}
	free(ramps);
	enum tam_kms_result rc =
		b->ops.blob_create_gamma(b->ops_ctx, b->drm_fd, lut, gamma_size,
			out_blob, err);
	free(lut);
	return rc == TAM_KMS_OK;
}

bool tp_kms_refresh_snapshot(struct tp_kms_backend *b) {
	struct tam_kms_snapshot *fresh = NULL;
	struct tam_kms_error err;
	enum tam_kms_result rc =
		b->ops.snapshot_read(b->ops_ctx, b->drm_fd, &fresh, &err);
	if (rc != TAM_KMS_OK || !fresh) {
		tam_log_warn("tam_kms: snapshot read failed: %s (errno=%d)",
			err.message, err.system_errno);
		return false;
	}
	if (b->snap)
		b->ops.snapshot_free(b->ops_ctx, b->snap);
	b->snap = fresh;
	b->snapshot_valid = true;
	return true;
}

static const struct tam_kms_connector *snap_find_connector(
	const struct tam_kms_snapshot *snap, uint32_t connector_id) {
	if (!snap)
		return NULL;
	for (size_t i = 0; i < snap->connector_count; ++i) {
		if (snap->connectors[i].id == connector_id)
			return &snap->connectors[i];
	}
	return NULL;
}

void tp_kms_rescan_connectors(struct tp_kms_backend *b) {
	if (!b->snapshot_valid && !tp_kms_refresh_snapshot(b))
		return;

	/* Destroy outputs whose connector disappeared or became disconnected. */
	struct tp_kms_output *out, *tmp;
	tp_list_for_each_safe(out, tmp, &b->outputs, link) {
		const struct tam_kms_connector *found =
			snap_find_connector(b->snap, out->connector_id);
		if (!found || found->connection != TAM_KMS_CONN_CONNECTED) {
			tam_log_info("tam_kms: connector %s (id=%u) disconnected",
				out->name, out->connector_id);
			tp_hw_output_destroy(&out->wlr);
		} else {
			tp_kms_output_update_from_snapshot(out, found);
		}
	}

	/* Create and announce newly connected outputs. */
	for (size_t i = 0; i < b->snap->connector_count; ++i) {
		const struct tam_kms_connector *conn = &b->snap->connectors[i];
		if (conn->connection != TAM_KMS_CONN_CONNECTED)
			continue;
		if (tp_kms_find_output(b, conn->id))
			continue;
		struct tp_kms_output *created = tp_kms_output_create(b, conn);
		if (!created)
			continue;
		created->announced = true;
		tp_signal_emit_mutable(&b->wlr.events.new_output, &created->wlr);
	}
}

/* Per-output staged commit data for whole-device R2 commits. */
struct staged_output {
	struct tp_kms_output *out;
	const struct tp_hw_output_state *req_state; /* NULL if unchanged in this call */
	bool want_enabled;
	bool mode_changed;
	struct tam_kms_mode mode;
	struct tam_kms_blob temp_mode_blob;
	uint32_t mode_blob_id;

	bool gamma_changed;
	bool has_gamma;
	struct tam_kms_blob temp_gamma_blob;
	uint32_t gamma_blob_id;

	bool has_new_buf;
	struct tam_kms_fb temp_fb;
	uint32_t fb_id;
	uint32_t fourcc;
	uint32_t w;
	uint32_t h;
};

static void staged_cleanup_temps(struct tp_kms_backend *b,
	struct staged_output *staged, size_t n) {
	struct tam_kms_error err;
	for (size_t i = 0; i < n; ++i) {
		if (staged[i].temp_mode_blob.owned)
			b->ops.blob_destroy(b->ops_ctx, b->drm_fd,
				&staged[i].temp_mode_blob, &err);
		if (staged[i].temp_gamma_blob.owned)
			b->ops.blob_destroy(b->ops_ctx, b->drm_fd,
				&staged[i].temp_gamma_blob, &err);
		if (staged[i].temp_fb.owned)
			b->ops.fb_destroy(b->ops_ctx, b->drm_fd,
				&staged[i].temp_fb, &err);
	}
}

static void log_r7_failure(const char *phase, const struct staged_output *st,
	uint32_t crtc_id, uint32_t plane_id, const struct tam_kms_error *err) {
	tam_log_warn("tam_kms: %s failed: errno=%d (%s) conn=%s(%u) crtc=%u plane=%u mode=%ux%u@%.2fHz fmt=0x%08x",
		phase, err->system_errno, err->message,
		st ? st->out->name : "-", st ? st->out->connector_id : 0,
		crtc_id, plane_id,
		st ? st->mode.hdisplay : 0, st ? st->mode.vdisplay : 0,
		st ? mode_hz(&st->mode) : 0.0,
		st ? st->fourcc : 0);
}

static bool run_modeset_with_ladder(struct tp_kms_backend *b,
	struct staged_output *staged, size_t n, bool commit,
	struct tam_kms_routing *out_routing, int *out_errno) {
	if (out_errno)
		*out_errno = 0;
	struct tam_kms_desired_output desired[TAM_KMS_MAX_CONNECTORS];
	size_t desired_idx[TAM_KMS_MAX_CONNECTORS];
	size_t dcount = 0;

	for (size_t i = 0; i < n; ++i) {
		if (!staged[i].want_enabled)
			continue;
		desired[dcount].connector_id = staged[i].out->connector_id;
		desired[dcount].prev_crtc_id = staged[i].out->crtc_id;
		desired_idx[dcount] = i;
		dcount++;
	}

	struct tam_kms_request *req = calloc(1, sizeof(*req));
	if (!req)
		return false;

	bool ok = false;
	struct tam_kms_error err = {0};
	struct tam_kms_routing routing = {0};

	/* R4 ladder: attempt 0 = normal R3 solve; attempt 1 = IGNORE_HISTORY;
	 * attempt 2 = preferred modes + IGNORE_HISTORY. */
	for (int attempt = 0; attempt < 3; ++attempt) {
		unsigned int sflags = (attempt == 0) ? 0u : TAM_KMS_SOLVE_IGNORE_HISTORY;
		if (attempt == 2) {
			bool any_switched = false;
			for (size_t k = 0; k < dcount; ++k) {
				struct staged_output *st = &staged[desired_idx[k]];
				struct tp_hw_output_mode *pref =
					tp_hw_output_preferred_mode(&st->out->wlr);
				if (!pref)
					continue;
				struct tp_kms_mode *km = tp_container_of(pref, km, wlr);
				if (!modes_equal(&st->mode, &km->kms) &&
						(st->w == 0 || (st->w == km->kms.hdisplay &&
							st->h == km->kms.vdisplay))) {
					struct tam_kms_blob next_blob = {0};
					if (b->ops.blob_create_mode(b->ops_ctx, b->drm_fd,
							&km->kms, &next_blob, &err) == TAM_KMS_OK) {
						if (st->temp_mode_blob.owned)
							b->ops.blob_destroy(b->ops_ctx, b->drm_fd,
								&st->temp_mode_blob, &err);
						st->temp_mode_blob = next_blob;
						st->mode = km->kms;
						st->mode_changed = true;
						st->mode_blob_id = st->temp_mode_blob.id;
						any_switched = true;
					}
				}
			}
			if (!any_switched)
				break;
		}

		enum tam_kms_result src = tam_kms_solve_routing(
			b->snap, desired, dcount, sflags, &routing, &err);
		if (src != TAM_KMS_OK) {
			log_r7_failure("solve_routing",
				dcount > 0 ? &staged[desired_idx[0]] : NULL, 0, 0, &err);
			continue;
		}

		struct tam_kms_output_config cfgs[TAM_KMS_MAX_CONNECTORS];
		memset(cfgs, 0, sizeof(cfgs));
		for (size_t k = 0; k < routing.count; ++k) {
			struct staged_output *st = &staged[desired_idx[k]];
			cfgs[k].connector_id = routing.routes[k].connector_id;
			cfgs[k].crtc_id = routing.routes[k].crtc_id;
			cfgs[k].primary_plane_id = routing.routes[k].primary_plane_id;
			cfgs[k].mode_blob_id = st->mode_blob_id;
			cfgs[k].fb_id = st->fb_id;
			cfgs[k].src_w = st->w ? st->w : st->mode.hdisplay;
			cfgs[k].src_h = st->h ? st->h : st->mode.vdisplay;
			cfgs[k].crtc_w = st->mode.hdisplay;
			cfgs[k].crtc_h = st->mode.vdisplay;
			cfgs[k].has_gamma_lut = st->has_gamma || st->gamma_changed;
			cfgs[k].gamma_lut_blob_id = st->has_gamma ? st->gamma_blob_id : 0;
		}

		enum tam_kms_result brc = tam_kms_build_modeset(
			b->snap, cfgs, routing.count, req, &err);
		if (brc != TAM_KMS_OK) {
			log_r7_failure("build_modeset",
				dcount > 0 ? &staged[desired_idx[0]] : NULL,
				routing.count > 0 ? routing.routes[0].crtc_id : 0,
				routing.count > 0 ? routing.routes[0].primary_plane_id : 0,
				&err);
			continue;
		}

		/* R4: Always run TEST_ONLY first. */
		enum tam_kms_result trc = b->ops.apply(b->ops_ctx, b->drm_fd, req,
			TAM_KMS_APPLY_TEST_ONLY | TAM_KMS_APPLY_ALLOW_MODESET, 0, &err);
		if (trc != TAM_KMS_OK) {
			if (out_errno)
				*out_errno = err.system_errno;
			log_r7_failure("modeset TEST_ONLY",
				dcount > 0 ? &staged[desired_idx[0]] : NULL,
				routing.count > 0 ? routing.routes[0].crtc_id : 0,
				routing.count > 0 ? routing.routes[0].primary_plane_id : 0,
				&err);
			if (err.system_errno == EACCES)
				break;
			continue;
		}

		if (!commit) {
			ok = true;
			break;
		}

		/* Modesets commit synchronously without NONBLOCK|PAGE_FLIP_EVENT:
		 * Linux DRM rejects PAGE_FLIP_EVENT when an atomic commit also
		 * disables unused CRTCs (ACTIVE=0 -> -EINVAL). */
		unsigned int cflags = TAM_KMS_APPLY_ALLOW_MODESET;
		enum tam_kms_result crc =
			b->ops.apply(b->ops_ctx, b->drm_fd, req, cflags, 0, &err);
		if (crc != TAM_KMS_OK) {
			if (out_errno)
				*out_errno = err.system_errno;
			log_r7_failure("modeset commit",
				dcount > 0 ? &staged[desired_idx[0]] : NULL,
				routing.count > 0 ? routing.routes[0].crtc_id : 0,
				routing.count > 0 ? routing.routes[0].primary_plane_id : 0,
				&err);
			if (err.system_errno == EACCES)
				break;
			continue;
		}
		ok = true;
		break;
	}

	free(req);
	if (ok && out_routing)
		*out_routing = routing;
	return ok;
}

static void on_frame_idle(void *data) {
	struct tp_kms_output *out = data;
	bool present = out->frame_idle_present;
	out->frame_idle_present = false;
	struct tp_kms_backend *b = out->backend;
	if (!b || b->destroying || !b->active || !out->desired_enabled)
		return;

	if (present) {
		struct timespec now = {0};
		clock_gettime(CLOCK_MONOTONIC, &now);
		int refresh_ns = 0;
		if (out->wlr.refresh > 0)
			refresh_ns = (int)(1000000000000LL / out->wlr.refresh);
		struct tp_hw_output_event_present pev = {
			.commit_seq = out->wlr.commit_seq,
			.presented = true,
			.when = now,
			.refresh = refresh_ns,
			.flags = TP_HW_OUTPUT_PRESENT_VSYNC |
				TP_HW_OUTPUT_PRESENT_HW_COMPLETION |
				TP_HW_OUTPUT_PRESENT_ZERO_COPY,
		};
		tp_hw_output_send_present(&out->wlr, &pev);
	}
	tp_hw_output_send_frame(&out->wlr);
}

/* Answer a commit that gets no kernel page-flip event with a frame on the
 * next event-loop pass, once the commit has been applied (B16). An event,
 * not a timer: the idle source runs as soon as this dispatch pass ends. */
static void schedule_idle_frame(struct tp_kms_output *out, bool present) {
	if (present)
		out->frame_idle_present = true;
	if (tam_loop_defer(out->backend->loop, on_frame_idle, out) < 0)
		tam_log_error("tam_kms: cannot queue frame completion");
}

/* A page flip's kernel user data: connector id above, flip serial below. */
static uint64_t flip_user_data(const struct tp_kms_output *out,
	uint32_t serial) {
	return ((uint64_t)out->connector_id << 32) | serial;
}

/* A synchronous modeset replaced the flip in flight on this output. The
 * modeset waited for that flip and scans out its buffer (or a newer one),
 * so report it presented now. Its kernel event still arrives later and is
 * dropped as stale (B17). */
static void supersede_flip(struct tp_kms_output *out, bool presented) {
	if (!out->flip_pending)
		return;
	out->flip_pending = false;
	out->flip_queued = false;
	struct tp_hw_output_event_present pev = {
		.commit_seq = out->pending_commit_seq,
		.presented = presented,
	};
	if (presented) {
		clock_gettime(CLOCK_MONOTONIC, &pev.when);
		pev.flags = TP_HW_OUTPUT_PRESENT_HW_COMPLETION |
			TP_HW_OUTPUT_PRESENT_ZERO_COPY;
	}
	tp_hw_output_send_present(&out->wlr, &pev);
}

/* A synchronous modeset waited for everything in flight and turned the
 * pointer planes off. Show the pointer again. */
static void restore_pointer(struct tp_kms_output *out) {
	out->pointer_busy = false;
	out->cursor_shown = false;
	out->cursor_dirty = out->cursor_hw_active && !out->cursor_refused;
	send_pointer(out);
}

static bool backend_is_master(struct tp_kms_backend *b) {
	if (!b || !b->ops.is_master)
		return true;
	return b->ops.is_master(b->ops_ctx, b->drm_fd);
}

static void attempt_resume_restore(struct tp_kms_backend *b);

bool tp_kms_test_or_commit(struct tp_kms_backend *b,
	const struct tp_hw_backend_output_state *states, size_t states_len,
	bool commit) {
	if (!b || !b->active) {
		/* R5: Never touch the device while paused. */
		return false;
	}
	if (b->resume_pending && backend_is_master(b))
		attempt_resume_restore(b);
	if (!backend_is_master(b))
		return false;
	if (!b->snapshot_valid && !tp_kms_refresh_snapshot(b))
		return false;

	for (size_t i = 0; i < states_len; ++i) {
		struct tp_kms_output *out = tp_kms_output_from_wlr(states[i].output);
		if (!out || out->backend != b)
			return false;
		if (!tp_kms_output_validate_state(out, &states[i].base))
			return false;
	}

	/* Check if this is a single-output non-modeset pageflip (R2 allows per-output). */
	if (states_len == 1) {
		struct tp_kms_output *out = tp_kms_output_from_wlr(states[0].output);
		const struct tp_hw_output_state *st = &states[0].base;
		bool enable_changing = (st->committed & TP_HW_OUTPUT_STATE_ENABLED) &&
			(st->enabled != out->desired_enabled);
		bool mode_changing = (st->committed & TP_HW_OUTPUT_STATE_MODE) != 0;
		if (!enable_changing && !mode_changing && out->desired_enabled &&
			out->crtc_id != 0 && out->primary_plane_id != 0) {
			/* Pure compositor-side state changes (scale, transform, damage,
			 * render_format, subpixel) require no kernel DRM ioctl. The
			 * output layer drops fields that did not change, so a request
			 * for the current mode lands here too. No page flip follows,
			 * so send the frame ourselves, or the output waits for it
			 * forever and its screen freezes (B16). Leave a flip already
			 * in flight to deliver it. */
			if (!(st->committed &
					(TP_HW_OUTPUT_STATE_BUFFER | TP_HW_OUTPUT_STATE_COLOR_TRANSFORM)) &&
					!out->pending_gamma_active) {
				if (commit && !out->flip_pending)
					schedule_idle_frame(out, false);
				return true;
			}
			struct tam_kms_error err = {0};
			struct tam_kms_fb new_fb = {0};
			uint32_t fourcc = out->front_fourcc;
			uint32_t w = out->front_w, h = out->front_h;
			uint32_t fb_id = out->front_fb.fb_id;
			if (st->committed & TP_HW_OUTPUT_STATE_BUFFER) {
				if (!st->buffer || !import_wlr_buffer(b, st->buffer,
						&out->primary_formats, &new_fb, &fourcc, &err)) {
					/* During test(), wlroots direct-scanout probes client buffers
					 * expecting false on unsupported formats; warn only on commit. */
					if (commit) {
						tam_log_warn("tam_kms: pageflip fb import failed on %s: %s",
							out->name, err.message);
					}
					return false;
				}
				fb_id = new_fb.fb_id;
				w = (uint32_t)st->buffer->width;
				h = (uint32_t)st->buffer->height;
			}
			if (fb_id == 0) {
				if (new_fb.owned)
					b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &new_fb, &err);
				return !commit; /* Allow buffer-less test before swapchain exists. */
			}

			struct tam_kms_blob new_gamma = {0};
			bool gamma_changed = out->pending_gamma_active ||
				(st->committed & TP_HW_OUTPUT_STATE_COLOR_TRANSFORM) != 0;
			if (gamma_changed) {
				const struct tp_color_transform *gamma_tr =
					out->pending_gamma_active ? out->pending_gamma : NULL;
				if (!create_gamma_blob_from_transform(b, gamma_tr,
						out->gamma_size, &new_gamma, &err)) {
					if (new_fb.owned)
						b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &new_fb, &err);
					return false;
				}
			}

			struct tam_kms_output_config cfg = {
				.connector_id = out->connector_id,
				.crtc_id = out->crtc_id,
				.primary_plane_id = out->primary_plane_id,
				.fb_id = fb_id,
				.src_w = w ? w : out->mode.hdisplay,
				.src_h = h ? h : out->mode.vdisplay,
				.crtc_w = out->mode.hdisplay,
				.crtc_h = out->mode.vdisplay,
				.has_gamma_lut = gamma_changed || out->gamma_unsent,
				.gamma_lut_blob_id = gamma_changed ? new_gamma.id
					: out->gamma_unsent ? out->gamma_blob.id : 0,
			};
			/* An atomic commit is all-or-nothing, so a flip commits
			 * directly; only output_test() asks the kernel to test (E2).
			 * A frame that must queue is tested now, so that a refusal
			 * still reaches the caller. */
			bool queue = commit && out->pointer_busy;
			struct tam_kms_request *req = b->scratch_req;
			bool ok;
			if (commit && !queue)
				ok = submit_frame(out, &cfg, &err);
			else
				ok = req &&
					tam_kms_build_pageflip(b->snap, &cfg, req, &err) == TAM_KMS_OK &&
					b->ops.apply(b->ops_ctx, b->drm_fd, req,
						TAM_KMS_APPLY_TEST_ONLY, 0, &err) == TAM_KMS_OK;
			if (!ok) {
				tam_log_warn("tam_kms: pageflip %s failed: errno=%d (%s) conn=%s(%u) crtc=%u plane=%u fmt=0x%08x",
					commit ? "commit" : "test", err.system_errno, err.message,
					out->name, out->connector_id, out->crtc_id,
					out->primary_plane_id, fourcc);
				if (new_fb.owned)
					b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &new_fb, &err);
				if (new_gamma.owned)
					b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &new_gamma, &err);
				return false;
			}
			if (!commit) {
				if (new_fb.owned)
					b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &new_fb, &err);
				if (new_gamma.owned)
					b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &new_gamma, &err);
				return true;
			}
			if (st->committed & TP_HW_OUTPUT_STATE_BUFFER) {
				if (out->flip_pending) {
					struct tp_hw_output_event_present pev = {
						.commit_seq = out->pending_commit_seq,
						.presented = false,
					};
					tp_hw_output_send_present(&out->wlr, &pev);
				}
				tp_kms_output_release_pending(out);
				out->pending_fb = new_fb;
				out->pending_buf = tp_hw_buffer_lock(st->buffer);
				out->pending_fourcc = fourcc;
				out->pending_w = w;
				out->pending_h = h;
			}
			if (gamma_changed) {
				if (out->gamma_blob.owned)
					b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &out->gamma_blob, &err);
				out->gamma_blob = new_gamma;
				out->has_gamma = new_gamma.id != 0;
			}
			out->gamma_unsent = queue && (gamma_changed || out->gamma_unsent);
			out->flip_pending = true;
			out->flip_queued = queue;
			out->pending_commit_seq = out->wlr.commit_seq + 1;
			return true;
		}
	}

	/* Whole-device R2 modeset across ALL outputs in backend. */
	struct staged_output staged[TAM_KMS_MAX_CONNECTORS];
	memset(staged, 0, sizeof(staged));
	size_t n = 0;
	bool any_bufferless = false;

	struct tp_kms_output *out;
	tp_list_for_each(out, &b->outputs, link) {
		if (n >= TAM_KMS_MAX_CONNECTORS)
			break;
		struct staged_output *st = &staged[n++];
		st->out = out;
		for (size_t i = 0; i < states_len; ++i) {
			if (states[i].output == &out->wlr) {
				st->req_state = &states[i].base;
				break;
			}
		}

		st->want_enabled = out->desired_enabled;
		if (st->req_state && (st->req_state->committed & TP_HW_OUTPUT_STATE_ENABLED))
			st->want_enabled = st->req_state->enabled;

		if (!st->want_enabled)
			continue;

		if (!tp_kms_output_resolve_mode(out, st->req_state, &st->mode)) {
			staged_cleanup_temps(b, staged, n);
			return false;
		}
		st->mode_changed = !out->has_mode || !modes_equal(&out->mode, &st->mode) ||
			out->mode_blob.id == 0;
		struct tam_kms_error err = {0};
		if (st->mode_changed) {
			if (b->ops.blob_create_mode(b->ops_ctx, b->drm_fd, &st->mode,
					&st->temp_mode_blob, &err) != TAM_KMS_OK) {
				staged_cleanup_temps(b, staged, n);
				return false;
			}
			st->mode_blob_id = st->temp_mode_blob.id;
		} else {
			st->mode_blob_id = out->mode_blob.id;
		}

		st->has_gamma = out->has_gamma;
		st->gamma_blob_id = out->gamma_blob.id;
		if (out->pending_gamma_active ||
			(st->req_state &&
			(st->req_state->committed & TP_HW_OUTPUT_STATE_COLOR_TRANSFORM))) {
			st->gamma_changed = true;
			const struct tp_color_transform *gamma_tr =
				out->pending_gamma_active ? out->pending_gamma : NULL;
			if (!create_gamma_blob_from_transform(b, gamma_tr,
					out->gamma_size, &st->temp_gamma_blob, &err)) {
				staged_cleanup_temps(b, staged, n);
				return false;
			}
			st->has_gamma = st->temp_gamma_blob.id != 0;
			st->gamma_blob_id = st->temp_gamma_blob.id;
		}

		if (st->req_state && (st->req_state->committed & TP_HW_OUTPUT_STATE_BUFFER) &&
			st->req_state->buffer) {
			if (!import_wlr_buffer(b, st->req_state->buffer,
					&out->primary_formats, &st->temp_fb, &st->fourcc, &err)) {
				staged_cleanup_temps(b, staged, n);
				return false;
			}
			st->has_new_buf = true;
			st->fb_id = st->temp_fb.fb_id;
			st->w = (uint32_t)st->req_state->buffer->width;
			st->h = (uint32_t)st->req_state->buffer->height;
		} else if (out->flip_pending && out->pending_fb.fb_id != 0) {
			/* Keep the newest content: the blocking modeset waits for the
			 * flip in flight, then scans out its buffer (B17). */
			st->fb_id = out->pending_fb.fb_id;
			st->fourcc = out->pending_fourcc;
			st->w = out->pending_w;
			st->h = out->pending_h;
		} else if (out->front_fb.fb_id != 0) {
			st->fb_id = out->front_fb.fb_id;
			st->fourcc = out->front_fourcc;
			st->w = out->front_w;
			st->h = out->front_h;
		} else if (!commit) {
			/* wlroots tests mode/enable before allocating swapchain buffer;
			 * finish validating all remaining outputs before returning. */
			any_bufferless = true;
		} else {
			staged_cleanup_temps(b, staged, n);
			return false;
		}
	}

	if (any_bufferless && !commit) {
		staged_cleanup_temps(b, staged, n);
		return true;
	}

	struct tam_kms_routing routing = {0};
	bool ok = run_modeset_with_ladder(b, staged, n, commit, &routing, NULL);
	if (!ok || !commit) {
		staged_cleanup_temps(b, staged, n);
		return ok;
	}

	/* Commit succeeded: promote staged resources to live output state. */
	struct tam_kms_error err = {0};
	for (size_t i = 0; i < n; ++i) {
		struct staged_output *st = &staged[i];
		struct tp_kms_output *o = st->out;
		o->desired_enabled = st->want_enabled;
		if (!st->want_enabled) {
			o->crtc_id = 0;
			o->primary_plane_id = 0;
			o->cursor_plane_id = 0;
			o->cursor_hw_active = false;
			o->cursor_shown = false;
			o->cursor_dirty = false;
			o->pointer_busy = false;
			supersede_flip(o, false);
			tp_kms_output_release_pending(o);
			continue;
		}
		for (size_t r = 0; r < routing.count; ++r) {
			if (routing.routes[r].connector_id == o->connector_id) {
				o->crtc_id = routing.routes[r].crtc_id;
				o->crtc_index = routing.routes[r].crtc_index;
				o->primary_plane_id = routing.routes[r].primary_plane_id;
				o->cursor_plane_id = routing.routes[r].cursor_plane_id;
				break;
			}
		}
		if (st->temp_mode_blob.owned) {
			if (o->mode_blob.owned)
				b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &o->mode_blob, &err);
			o->mode_blob = st->temp_mode_blob;
			st->temp_mode_blob.owned = false;
			o->mode = st->mode;
			o->has_mode = true;
			/* Required by msi-mp161-resume-workaround (P8). */
			tam_log_info("output %s: modeset %ux%u@%.2fHz",
				o->name, o->mode.hdisplay, o->mode.vdisplay, mode_hz(&o->mode));
		}
		if (st->gamma_changed) {
			if (o->gamma_blob.owned)
				b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &o->gamma_blob, &err);
			o->gamma_blob = st->temp_gamma_blob;
			st->temp_gamma_blob.owned = false;
			o->has_gamma = o->gamma_blob.id != 0;
		}
		bool superseded = o->flip_pending;
		supersede_flip(o, true);
		if (st->has_new_buf) {
			/* Synchronous modeset completed: promote straight to front buffer. */
			tp_kms_output_release_pending(o);
			tp_kms_output_release_front(o);
			o->front_fb = st->temp_fb;
			st->temp_fb.owned = false;
			o->front_buf = tp_hw_buffer_lock(st->req_state->buffer);
			o->front_fourcc = st->fourcc;
			o->front_w = st->w;
			o->front_h = st->h;
		} else if (superseded &&
				(o->pending_fb.owned || o->pending_buf)) {
			/* The modeset scans out the superseded flip's buffer, so
			 * it becomes the front; the old front is off screen. */
			tp_kms_output_release_front(o);
			o->front_fb = o->pending_fb;
			o->front_buf = o->pending_buf;
			o->front_fourcc = o->pending_fourcc;
			o->front_w = o->pending_w;
			o->front_h = o->pending_h;
			o->pending_fb = (struct tam_kms_fb){0};
			o->pending_buf = NULL;
		}
		restore_pointer(o);
		schedule_idle_frame(o, true);
	}
	return true;
}

static void on_resume_idle(void *data);

void tp_kms_cancel_resume(struct tp_kms_backend *b) {
	tam_loop_defer_cancel(b->loop, on_resume_idle, b);
	tam_loop_timer_cancel(b->loop, b->resume_timer);
	b->resume_timer = 0;
}

void tp_kms_cancel_idle_frame(struct tp_kms_output *out) {
	tam_loop_defer_cancel(out->backend->loop, on_frame_idle, out);
	out->frame_idle_present = false;
}

void tp_kms_on_pause(struct tp_kms_backend *b) {
	if (!b || !b->active)
		return;
	b->active = false;
	b->resume_pending = false;
	tp_kms_cancel_resume(b);
	b->resume_attempts = 0;
	b->resume_took_master = false;
	/* R5: Cancel pending flips, mark snapshot unknown, make NO commits.
	 * R6: Keep wlr_outputs alive across the pause. */
	b->snapshot_valid = false;
	struct tp_kms_output *out, *tmp;
	tp_list_for_each_safe(out, tmp, &b->outputs, link) {
		tp_kms_cancel_idle_frame(out);
		out->pointer_busy = false;
		if (out->flip_pending) {
			struct tp_hw_output_event_present ev = {
				.commit_seq = out->pending_commit_seq,
				.presented = false,
			};
			tp_kms_output_release_pending(out);
			tp_hw_output_send_present(&out->wlr, &ev);
		}
	}
}

static void on_resume_idle(void *data) {
	struct tp_kms_backend *b = data;
	if (!b->destroying && b->active && b->resume_pending)
		attempt_resume_restore(b);
}

/* B42: a deferred resume (DRM master not yet held when the session
 * became active again) must retry on its own. Before this timer the
 * only retries were the one-shot resume idle and coincidental commit
 * attempts, so switch-back could sit black for seconds waiting for
 * an unrelated frame event after logind granted master. Retry every
 * 100 ms while resume_pending; attempt_resume_restore re-arms on
 * each deferral and disarms on completion. */
static bool on_resume_retry_timer(void *data) {
	struct tp_kms_backend *b = data;
	b->resume_timer = 0;
	if (!b->destroying && b->active && b->resume_pending)
		attempt_resume_restore(b);
	return false;
}

static void arm_resume_retry(struct tp_kms_backend *b) {
	if (!b->loop || b->destroying)
		return;
	tam_loop_timer_cancel(b->loop, b->resume_timer);
	b->resume_timer = tam_loop_timer(b->loop, 100, on_resume_retry_timer, b);
	if (b->resume_timer < 0)
		tam_log_error("tam_kms: cannot arm resume retry");
}

static int64_t kms_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void attempt_resume_restore(struct tp_kms_backend *b) {
	if (b->resume_pending) {
		if (b->resume_attempts == 0)
			b->resume_since_ms = kms_now_ms();
		b->resume_attempts++;
	}
	if (!backend_is_master(b)) {
		/* Take master ourselves first (B42): nothing in the logind
		 * session stack re-grants it to our already-open fd after
		 * a VT switch, and SET_MASTER cannot displace an existing
		 * master, so this is safe to try on every attempt. */
		if (b->ops.set_master && b->ops.set_master(b->ops_ctx, b->drm_fd) &&
				backend_is_master(b)) {
			b->resume_took_master = true;
			tam_log_info("tam_kms: resume: took DRM master");
		} else {
			/* Deterministically defer until DRM master is held;
			 * never destroy outputs while master is absent.
			 * Retry on a timer (B42): no frame event may
			 * arrive to notice the grant. */
			tam_log_info("tam_kms: resume deferred: DRM master not yet held");
			b->resume_pending = true;
			arm_resume_retry(b);
			return;
		}
	}

	/* R1: Discard cached routing and read kernel state fresh. */
	b->snapshot_valid = false;
	if (!tp_kms_refresh_snapshot(b)) {
		tam_log_warn("tam_kms: resume failed to read fresh kernel snapshot");
		arm_resume_retry(b);
		return;
	}

	/* R6: Restore all previously enabled outputs in ONE whole-device R2 commit. */
	struct staged_output staged[TAM_KMS_MAX_CONNECTORS];
	memset(staged, 0, sizeof(staged));
	size_t n = 0;
	size_t enabled_to_restore = 0;

	struct tp_kms_output *out;
	tp_list_for_each(out, &b->outputs, link) {
		if (n >= TAM_KMS_MAX_CONNECTORS)
			break;
		const struct tam_kms_connector *conn =
			snap_find_connector(b->snap, out->connector_id);
		if (!conn || conn->connection != TAM_KMS_CONN_CONNECTED) {
			b->hotplug_pending = true;
			continue;
		}
		struct staged_output *st = &staged[n++];
		st->out = out;
		st->want_enabled = out->desired_enabled && out->has_mode &&
			out->mode_blob.id != 0 && out->front_fb.fb_id != 0;
		if (!st->want_enabled)
			continue;
		enabled_to_restore++;
		st->mode = out->mode;
		st->mode_blob_id = out->mode_blob.id;
		st->has_gamma = out->has_gamma;
		st->gamma_blob_id = out->gamma_blob.id;
		st->fb_id = out->front_fb.fb_id;
		st->fourcc = out->front_fourcc;
		st->w = out->front_w;
		st->h = out->front_h;
	}

	b->resume_pending = false;
	/* If all outputs were DPMS-off (e.g. idle blanked), there is nothing to
	 * restore on resume; leave outputs alive until idle wakes them. */
	if (enabled_to_restore > 0) {
		struct tam_kms_routing routing = {0};
		int last_errno = 0;
		bool restored =
			run_modeset_with_ladder(b, staged, n, true, &routing, &last_errno);
		if (restored) {
			struct tam_kms_error err = {0};
			for (size_t i = 0; i < n; ++i) {
				struct staged_output *st = &staged[i];
				struct tp_kms_output *o = st->out;
				if (!st->want_enabled)
					continue;
				for (size_t r = 0; r < routing.count; ++r) {
					if (routing.routes[r].connector_id == o->connector_id) {
						o->crtc_id = routing.routes[r].crtc_id;
						o->crtc_index = routing.routes[r].crtc_index;
						o->primary_plane_id = routing.routes[r].primary_plane_id;
						o->cursor_plane_id = routing.routes[r].cursor_plane_id;
						break;
					}
				}
				if (st->temp_mode_blob.owned) {
					if (o->mode_blob.owned)
						b->ops.blob_destroy(b->ops_ctx, b->drm_fd,
							&o->mode_blob, &err);
					o->mode_blob = st->temp_mode_blob;
					st->temp_mode_blob.owned = false;
					o->mode = st->mode;
					o->has_mode = true;
				}
				o->flip_pending = false;
				o->flip_queued = false;
				restore_pointer(o);
				schedule_idle_frame(o, false);
			}
		} else if (last_errno == EACCES || last_errno == EBUSY) {
			/* Master dropped or previous VT flip in flight; retry. */
			tam_log_debug("tam_kms: resume restore errno=%d; will retry",
				last_errno);
			b->resume_pending = true;
			arm_resume_retry(b);
			staged_cleanup_temps(b, staged, n);
			return;
		} else {
			/* R4 step 3 / R6: Fallthrough destroys unrestorable outputs so they
			 * can be re-announced cleanly on rescan. */
			struct tp_kms_output *o, *tmp;
			tp_list_for_each_safe(o, tmp, &b->outputs, link) {
				if (o->desired_enabled) {
					tam_log_warn("tam_kms: resume restore failed for %s; destroying output for re-announce",
						o->name);
					tp_hw_output_destroy(&o->wlr);
				}
			}
			b->hotplug_pending = true;
		}
	}
	staged_cleanup_temps(b, staged, n);

	/* R8: Apply any hotplugs queued while paused AFTER resume restore. */
	if (b->hotplug_pending) {
		b->hotplug_pending = false;
		tp_kms_refresh_snapshot(b);
		tp_kms_rescan_connectors(b);
	}
	if (!b->resume_pending) {
		tp_kms_cancel_resume(b);
		if (b->resume_attempts > 1 || b->resume_took_master) {
			tam_log_info("tam_kms: resume restored after %d attempts "
				"in %lld ms (took_master=%d)",
				b->resume_attempts,
				(long long)(kms_now_ms() - b->resume_since_ms),
				b->resume_took_master ? 1 : 0);
		}
		b->resume_attempts = 0;
		b->resume_took_master = false;
	}
}

void tp_kms_on_resume(struct tp_kms_backend *b) {
	if (!b || b->active)
		return;
	b->active = true;
	b->resume_pending = true;
	/* Let the logind session finish dispatching ResumeDevice messages
	 * before attempting to restore scanout. */
	if (tam_loop_defer(b->loop, on_resume_idle, b) < 0) {
		attempt_resume_restore(b);
	}
}

void tp_kms_on_hotplug(struct tp_kms_backend *b) {
	if (!b)
		return;
	if (!b->active) {
		/* R8: Queue hotplugs arriving while paused. */
		b->hotplug_pending = true;
		return;
	}
	if (b->resume_pending) {
		b->hotplug_pending = true;
		attempt_resume_restore(b);
		return;
	}
	if (tp_kms_refresh_snapshot(b))
		tp_kms_rescan_connectors(b);
}

/* The pointer update ahead of a queued frame is on screen: send the frame. */
static void send_queued_frame(struct tp_kms_output *out) {
	out->flip_queued = false;
	bool own = out->pending_fb.fb_id != 0;
	uint32_t w = own ? out->pending_w : out->front_w;
	uint32_t h = own ? out->pending_h : out->front_h;
	struct tam_kms_output_config cfg = {
		.connector_id = out->connector_id,
		.crtc_id = out->crtc_id,
		.primary_plane_id = out->primary_plane_id,
		.fb_id = own ? out->pending_fb.fb_id : out->front_fb.fb_id,
		.src_w = w ? w : out->mode.hdisplay,
		.src_h = h ? h : out->mode.vdisplay,
		.crtc_w = out->mode.hdisplay,
		.crtc_h = out->mode.vdisplay,
		.has_gamma_lut = out->gamma_unsent,
		.gamma_lut_blob_id = out->gamma_unsent ? out->gamma_blob.id : 0,
	};
	struct tam_kms_error err = {0};
	if (submit_frame(out, &cfg, &err)) {
		out->gamma_unsent = false;
		return;
	}
	tam_log_warn("tam_kms: queued frame failed on %s: errno=%d (%s)",
		out->name, err.system_errno, err.message);
	struct tp_hw_output_event_present pev = {
		.commit_seq = out->pending_commit_seq,
		.presented = false,
	};
	tp_kms_output_release_pending(out);
	tp_hw_output_send_present(&out->wlr, &pev);
	schedule_idle_frame(out, false);
}

void tp_kms_on_flip(struct tp_kms_backend *b,
	const struct tam_kms_flip_event *ev) {
	if (!b || !ev)
		return;
	/* Match the event to the flip in flight by connector and serial, not
	 * by CRTC: a modeset may have superseded the flip that raised it, or
	 * moved the output to another CRTC (B17). A stale event changes
	 * nothing; promoting on it would free a buffer still on screen and
	 * send a frame whose flip fails EBUSY. */
	struct tp_kms_output *out =
		tp_kms_find_output(b, (uint32_t)(ev->user_data >> 32));
	if (!out || (!out->flip_pending && !out->pointer_busy) ||
		(uint32_t)ev->user_data != out->flip_serial)
		return;

	if (out->pointer_busy) {
		out->pointer_busy = false;
		if (out->flip_queued)
			send_queued_frame(out);
		else
			send_pointer(out);
		return;
	}

	/* Promote pending buffer/FB to front buffer/FB. */
	if (out->pending_fb.owned || out->pending_buf) {
		tp_kms_output_release_front(out);
		out->front_fb = out->pending_fb;
		out->front_buf = out->pending_buf;
		out->front_fourcc = out->pending_fourcc;
		out->front_w = out->pending_w;
		out->front_h = out->pending_h;
		out->pending_fb = (struct tam_kms_fb){0};
		out->pending_buf = NULL;
	}
	out->flip_pending = false;

	int refresh_ns = 0;
	if (out->wlr.refresh > 0)
		refresh_ns = (int)(1000000000000LL / out->wlr.refresh);

	struct tp_hw_output_event_present pev = {
		.commit_seq = out->pending_commit_seq,
		.presented = true,
		.when = {.tv_sec = (time_t)ev->tv_sec, .tv_nsec = (long)ev->tv_usec * 1000L},
		.seq = ev->sequence,
		.refresh = refresh_ns,
		.flags = TP_HW_OUTPUT_PRESENT_VSYNC | TP_HW_OUTPUT_PRESENT_HW_CLOCK |
			TP_HW_OUTPUT_PRESENT_HW_COMPLETION | TP_HW_OUTPUT_PRESENT_ZERO_COPY,
	};
	tp_hw_output_send_present(&out->wlr, &pev);
	if (b->active && out->desired_enabled)
		tp_hw_output_send_frame(&out->wlr);

	/* A frame drawn just now took the pointer along. If nothing was drawn,
	 * send the pointer alone. Sending it first would make every frame of
	 * an animation wait a refresh while the pointer moves. */
	out = tp_kms_find_output(b, (uint32_t)(ev->user_data >> 32));
	if (out)
		send_pointer(out);
}

/* ---- Atomic hardware cursor plane (P6 0.7.59) ---- */

static const struct tam_kms_plane *find_plane(const struct tam_kms_snapshot *snap,
	uint32_t plane_id) {
	if (!snap || plane_id == 0)
		return NULL;
	for (size_t i = 0; i < snap->plane_count; ++i) {
		if (snap->planes[i].id == plane_id)
			return &snap->planes[i];
	}
	return NULL;
}

/* Add the pointer's newest state. The caller checked the plane. */
static void add_pointer(struct tp_kms_output *out, struct tam_kms_request *req) {
	const struct tam_kms_plane *pl =
		find_plane(out->backend->snap, out->cursor_plane_id);
	if (!pl)
		return;
	uint32_t pid = pl->id;
	if (!out->cursor_buf || out->cursor_fb.fb_id == 0) {
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.fb_id, 0
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_id, 0
		};
	} else {
		uint32_t w = (uint32_t)out->cursor_buf->width;
		uint32_t h = (uint32_t)out->cursor_buf->height;
		int64_t cx = (int64_t)out->cursor_x - (int64_t)out->cursor_hx;
		int64_t cy = (int64_t)out->cursor_y - (int64_t)out->cursor_hy;
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.fb_id, out->cursor_fb.fb_id
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_id, out->crtc_id
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.src_x, 0
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.src_y, 0
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.src_w, (uint64_t)w << 16
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.src_h, (uint64_t)h << 16
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_x, (uint64_t)cx
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_y, (uint64_t)cy
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_w, (uint64_t)w
		};
		req->entries[req->count++] = (struct tam_kms_prop_entry){
			pid, pl->props.crtc_h, (uint64_t)h
		};
	}
}

/* Show, move or clear the hardware pointer. While an earlier update or a
 * frame is in flight, only remember the newest state: it goes out when the
 * display is ready. With `check`, ask the kernel now whether it accepts it. */
static bool commit_cursor_plane(struct tp_kms_output *out, bool check) {
	struct tp_kms_backend *b = out->backend;
	if (!b || !b->active || !b->snapshot_valid || !b->snap || !b->scratch_req)
		return false;
	if (!out->desired_enabled || out->crtc_id == 0 || out->cursor_plane_id == 0)
		return false;
	if (!backend_is_master(b))
		return false;
	const struct tam_kms_plane *pl = find_plane(b->snap, out->cursor_plane_id);
	if (!pl || !pl->props.crtc_id || !pl->props.fb_id ||
			!pl->props.src_x || !pl->props.src_y ||
			!pl->props.src_w || !pl->props.src_h ||
			!pl->props.crtc_x || !pl->props.crtc_y ||
			!pl->props.crtc_w || !pl->props.crtc_h)
		return false;

	bool show = out->cursor_buf != NULL;
	if (!show && !out->cursor_shown) {
		out->cursor_hw_active = false;
		out->cursor_dirty = false;
		return true;
	}

	struct tam_kms_request *req = b->scratch_req;
	req->allow_modeset = false;
	req->count = 0;
	add_pointer(out, req);
	struct tam_kms_error err = {0};
	if (out->pointer_busy || out->flip_pending) {
		if (check && b->ops.apply(b->ops_ctx, b->drm_fd, req,
				TAM_KMS_APPLY_TEST_ONLY, 0, &err) != TAM_KMS_OK)
			return false;
		out->cursor_dirty = true;
	} else {
		if (submit(out, req, &err) != TAM_KMS_OK)
			return false;
		out->pointer_busy = true;
		out->cursor_shown = show;
		out->cursor_dirty = false;
	}
	out->cursor_hw_active = show;
	return true;
}

/* Send a remembered pointer update, if there is one. When the kernel
 * refuses it, the next move reports failure and the pointer is drawn into
 * frames instead. */
static void send_pointer(struct tp_kms_output *out) {
	if (!out->cursor_dirty || !out->backend->active ||
			out->pointer_busy || out->flip_pending)
		return;
	if (!commit_cursor_plane(out, false) && out->cursor_buf) {
		out->cursor_refused = true;
		out->cursor_dirty = false;
	}
}

bool tp_kms_output_set_cursor(struct tp_kms_output *out,
	struct tp_hw_buffer *buffer, int hotspot_x, int hotspot_y) {
	struct tp_kms_backend *b = out ? out->backend : NULL;
	if (!b || !b->active || !b->snapshot_valid || !b->snap)
		return false;
	if (!out->desired_enabled || out->crtc_id == 0 || out->cursor_plane_id == 0)
		return false;
	out->cursor_refused = false;

	if (!buffer) {
		if (out->cursor_buf) {
			tp_hw_buffer_unlock(out->cursor_buf);
			out->cursor_buf = NULL;
		}
		out->cursor_fb = (struct tam_kms_fb){0};
		out->cursor_hx = 0;
		out->cursor_hy = 0;
		if (commit_cursor_plane(out, false))
			return true;
		/* Take it off the screen with the next update. */
		out->cursor_hw_active = false;
		out->cursor_dirty = out->cursor_shown;
		return false;
	}

	uint32_t max_w = b->snap->cursor_width ? b->snap->cursor_width : 64u;
	uint32_t max_h = b->snap->cursor_height ? b->snap->cursor_height : 64u;
	if (buffer->width <= 0 || buffer->height <= 0 ||
			(uint32_t)buffer->width > max_w ||
			(uint32_t)buffer->height > max_h)
		return false;

	struct tam_kms_fb fb = {0};
	struct tam_kms_error err = {0};
	if (!import_wlr_buffer(b, buffer, NULL, &fb, NULL, &err))
		return false;

	struct tp_hw_buffer *prev_buf = out->cursor_buf;
	struct tam_kms_fb prev_fb = out->cursor_fb;
	int prev_hx = out->cursor_hx, prev_hy = out->cursor_hy;

	out->cursor_buf = tp_hw_buffer_lock(buffer);
	out->cursor_fb = fb;
	out->cursor_hx = hotspot_x;
	out->cursor_hy = hotspot_y;

	if (!commit_cursor_plane(out, true)) {
		tp_hw_buffer_unlock(out->cursor_buf);
		out->cursor_buf = prev_buf;
		out->cursor_fb = prev_fb;
		out->cursor_hx = prev_hx;
		out->cursor_hy = prev_hy;
		return false;
	}
	if (prev_buf)
		tp_hw_buffer_unlock(prev_buf);
	return true;
}

bool tp_kms_output_move_cursor(struct tp_kms_output *out, int x, int y) {
	if (!out || !out->cursor_hw_active || out->cursor_refused)
		return false;
	out->cursor_x = x;
	out->cursor_y = y;
	return commit_cursor_plane(out, false);
}
