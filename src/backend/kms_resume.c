/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_state_private.h"

static void on_resume_idle(void *data);

void tp_kms_cancel_resume(struct tp_kms_backend *b) {
	tam_loop_defer_cancel(b->loop, on_resume_idle, b);
	tam_loop_timer_cancel(b->loop, b->resume_timer);
	b->resume_timer = 0;
}

void tp_kms_cancel_idle_frame(struct tp_kms_output *out) {
	tam_loop_defer_cancel(out->backend->loop, tp_kms_on_frame_idle, out);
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
		tp_kms_attempt_resume_restore(b);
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
		tp_kms_attempt_resume_restore(b);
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

void tp_kms_attempt_resume_restore(struct tp_kms_backend *b) {
	if (b->resume_pending) {
		if (b->resume_attempts == 0)
			b->resume_since_ms = kms_now_ms();
		b->resume_attempts++;
	}
	if (!tp_kms_backend_is_master(b)) {
		/* Take master ourselves first (B42): nothing in the logind
		 * session stack re-grants it to our already-open fd after
		 * a VT switch, and SET_MASTER cannot displace an existing
		 * master, so this is safe to try on every attempt. */
		if (b->ops.set_master && b->ops.set_master(b->ops_ctx, b->drm_fd) &&
				tp_kms_backend_is_master(b)) {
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
			tp_kms_snap_find_connector(b->snap, out->connector_id);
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
			tp_kms_run_modeset_with_ladder(b, staged, n, true, &routing, &last_errno);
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
				tp_kms_restore_pointer(o);
				tp_kms_schedule_idle_frame(o, false);
			}
		} else if (last_errno == EACCES || last_errno == EBUSY) {
			/* Master dropped or previous VT flip in flight; retry. */
			tam_log_debug("tam_kms: resume restore errno=%d; will retry",
				last_errno);
			b->resume_pending = true;
			arm_resume_retry(b);
			tp_kms_staged_cleanup_temps(b, staged, n);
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
	tp_kms_staged_cleanup_temps(b, staged, n);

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
		tp_kms_attempt_resume_restore(b);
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
		tp_kms_attempt_resume_restore(b);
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
	if (tp_kms_submit_frame(out, &cfg, &err)) {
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
	tp_kms_schedule_idle_frame(out, false);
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
			tp_kms_send_pointer(out);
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
		tp_kms_send_pointer(out);
}
