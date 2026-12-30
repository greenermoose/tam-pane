/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_state_private.h"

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

static uint64_t flip_user_data(const struct tp_kms_output *out,
	uint32_t serial);

/* Send a frame or pointer update without waiting, and have the kernel
 * report when it is on screen. An output takes one at a time: until that
 * report, a pointer update is remembered and a frame is queued. Waiting
 * instead would stop the whole compositor for up to one refresh. */
enum tam_kms_result tp_kms_submit(struct tp_kms_output *out,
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
bool tp_kms_submit_frame(struct tp_kms_output *out,
	const struct tam_kms_output_config *cfg, struct tam_kms_error *err) {
	struct tp_kms_backend *b = out->backend;
	struct tam_kms_request *req = b->scratch_req;
	if (!req || tam_kms_build_pageflip(b->snap, cfg, req, err) != TAM_KMS_OK)
		return false;
	bool pointer = out->cursor_dirty;
	if (pointer)
		tp_kms_add_pointer(out, req);
	enum tam_kms_result rc = tp_kms_submit(out, req, err);
	if (rc != TAM_KMS_OK && pointer && err->system_errno != EBUSY) {
		if (tam_kms_build_pageflip(b->snap, cfg, req, err) != TAM_KMS_OK)
			return false;
		rc = tp_kms_submit(out, req, err);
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



void tp_kms_staged_cleanup_temps(struct tp_kms_backend *b,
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

bool tp_kms_run_modeset_with_ladder(struct tp_kms_backend *b,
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

void tp_kms_on_frame_idle(void *data) {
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
void tp_kms_schedule_idle_frame(struct tp_kms_output *out, bool present) {
	if (present)
		out->frame_idle_present = true;
	if (tam_loop_defer(out->backend->loop, tp_kms_on_frame_idle, out) < 0)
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
void tp_kms_restore_pointer(struct tp_kms_output *out) {
	out->pointer_busy = false;
	out->cursor_shown = false;
	out->cursor_dirty = out->cursor_hw_active && !out->cursor_refused;
	tp_kms_send_pointer(out);
}

bool tp_kms_backend_is_master(struct tp_kms_backend *b) {
	if (!b || !b->ops.is_master)
		return true;
	return b->ops.is_master(b->ops_ctx, b->drm_fd);
}


bool tp_kms_test_or_commit(struct tp_kms_backend *b,
	const struct tp_hw_backend_output_state *states, size_t states_len,
	bool commit) {
	if (!b || !b->active) {
		/* R5: Never touch the device while paused. */
		return false;
	}
	if (b->resume_pending && tp_kms_backend_is_master(b))
		tp_kms_attempt_resume_restore(b);
	if (!tp_kms_backend_is_master(b))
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
					tp_kms_schedule_idle_frame(out, false);
				return true;
			}
			struct tam_kms_error err = {0};
			struct tam_kms_fb new_fb = {0};
			uint32_t fourcc = out->front_fourcc;
			uint32_t w = out->front_w, h = out->front_h;
			uint32_t fb_id = out->front_fb.fb_id;
			if (st->committed & TP_HW_OUTPUT_STATE_BUFFER) {
				if (!st->buffer || !tp_kms_import_wlr_buffer(b, st->buffer,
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
				if (!tp_kms_create_gamma_blob_from_transform(b, gamma_tr,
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
				ok = tp_kms_submit_frame(out, &cfg, &err);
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
				tp_kms_output_keep_gamma(out);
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
			tp_kms_staged_cleanup_temps(b, staged, n);
			return false;
		}
		st->mode_changed = !out->has_mode || !modes_equal(&out->mode, &st->mode) ||
			out->mode_blob.id == 0;
		struct tam_kms_error err = {0};
		if (st->mode_changed) {
			if (b->ops.blob_create_mode(b->ops_ctx, b->drm_fd, &st->mode,
					&st->temp_mode_blob, &err) != TAM_KMS_OK) {
				tp_kms_staged_cleanup_temps(b, staged, n);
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
			if (!tp_kms_create_gamma_blob_from_transform(b, gamma_tr,
					out->gamma_size, &st->temp_gamma_blob, &err)) {
				tp_kms_staged_cleanup_temps(b, staged, n);
				return false;
			}
			st->has_gamma = st->temp_gamma_blob.id != 0;
			st->gamma_blob_id = st->temp_gamma_blob.id;
		}

		if (st->req_state && (st->req_state->committed & TP_HW_OUTPUT_STATE_BUFFER) &&
			st->req_state->buffer) {
			if (!tp_kms_import_wlr_buffer(b, st->req_state->buffer,
					&out->primary_formats, &st->temp_fb, &st->fourcc, &err)) {
				tp_kms_staged_cleanup_temps(b, staged, n);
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
			tp_kms_staged_cleanup_temps(b, staged, n);
			return false;
		}
	}

	if (any_bufferless && !commit) {
		tp_kms_staged_cleanup_temps(b, staged, n);
		return true;
	}

	struct tam_kms_routing routing = {0};
	bool ok = tp_kms_run_modeset_with_ladder(b, staged, n, commit, &routing, NULL);
	if (!ok || !commit) {
		tp_kms_staged_cleanup_temps(b, staged, n);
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
			tp_kms_output_keep_gamma(o);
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
		tp_kms_restore_pointer(o);
		tp_kms_schedule_idle_frame(o, true);
	}
	return true;
}
