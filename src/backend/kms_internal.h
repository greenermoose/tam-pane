/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_KMS_INTERNAL_H
#define TAM_PANE_KMS_INTERNAL_H

#include "tam-pane/backend.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tam_kms.h>
#include <wayland-server-core.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_output.h>
#include "tam-pane/color_transform.h"
#include <wlr/render/drm_format_set.h>

struct tp_kms_backend;

struct tp_kms_mode {
	struct wlr_output_mode wlr;
	struct tam_kms_mode kms;
};

struct tp_kms_output {
	struct wlr_output wlr;
	struct tp_kms_backend *backend;
	struct wl_list link; /* tp_kms_backend.outputs */

	uint32_t connector_id;
	char name[40];

	/* Current routing assignment (0 if unassigned/disabled). */
	uint32_t crtc_id;
	uint32_t crtc_index;
	uint32_t primary_plane_id;
	uint32_t cursor_plane_id;
	size_t gamma_size;

	/* Atomic hardware cursor plane state (0.7.59). */
	struct wlr_buffer *cursor_buf;
	struct tam_kms_fb cursor_fb;
	int cursor_x, cursor_y;
	int cursor_hx, cursor_hy;
	bool cursor_hw_active;
	bool cursor_dirty;

	/* Last committed state (retained across pause for R6 restore). */
	bool desired_enabled;
	bool has_mode;
	struct tam_kms_mode mode;
	struct tam_kms_blob mode_blob;

	bool has_gamma;
	struct tam_kms_blob gamma_blob;

	/* Pending gamma side channel (0.7.54): when active, the next
	 * test/commit stages pending_gamma (NULL clears the LUT) instead
	 * of the wlr_output_state color transform, which tam-pane no
	 * longer sets. Owned reference; cleared by the committer. */
	bool pending_gamma_active;
	struct tp_color_transform *pending_gamma;

	struct wlr_buffer *front_buf;
	struct tam_kms_fb front_fb;
	uint32_t front_fourcc;
	uint32_t front_w;
	uint32_t front_h;

	struct wlr_buffer *pending_buf;
	struct tam_kms_fb pending_fb;
	uint32_t pending_fourcc;
	uint32_t pending_w;
	uint32_t pending_h;
	uint32_t pending_commit_seq;
	bool flip_pending;
	/* Serial of the page flip in flight, sent to the kernel in the flip's
	 * user data with the connector id. A modeset can supersede a flip
	 * whose event the kernel still delivers afterwards; the serial tells
	 * that stale event from the event of the flip now pending (B17). */
	uint32_t flip_serial;

	struct wlr_drm_format_set primary_formats;
	/* Every successful commit on an enabled output owes the output layer
	 * a frame event: it marks the output frame-pending after any commit
	 * and draws nothing more until the frame arrives (B16). Commits that
	 * get no kernel page-flip event (synchronous modesets, and commits
	 * with nothing for the kernel to do) send it from this idle source.
	 * frame_idle_present also reports the commit as presented; only a
	 * modeset puts new content on screen this way. */
	struct wl_event_source *frame_idle;
	bool frame_idle_present;
	bool announced;
};

struct tp_kms_backend {
	struct wlr_backend wlr;
	struct wl_event_loop *loop;
	struct tp_session *session;
	int drm_fd;
	int uevent_fd;

	struct tp_kms_ops ops;
	void *ops_ctx;

	struct tam_kms_snapshot *snap;
	bool started;
	bool active;
	bool snapshot_valid;
	bool hotplug_pending; /* R8: queued while paused */
	bool destroying;

	struct wl_list outputs; /* tp_kms_output.link */
	/* E2: one KMS framebuffer per wlr_buffer, kept on the buffer as an
	 * addon and removed with it (as wlroots' drm_fb). Front and pending
	 * hold buffer locks; their tam_kms_fb copies are not owned. */
	struct wl_list fb_cache; /* tp_kms_cached_fb.link */
	struct wl_list fb_poison; /* tp_kms_poison_fb.link (0.7.59) */
	struct tam_kms_request *scratch_req; /* reused per flip (0.7.59) */

	struct wl_event_source *drm_event;
	struct wl_event_source *uevent_source;
	struct wl_event_source *resume_idle;
	struct wl_event_source *resume_timer; /* B42: deferred-resume retry */
	bool resume_pending;
	int resume_attempts; /* B42 summary evidence */
	int64_t resume_since_ms;
	bool resume_took_master;
	struct wl_listener session_active;
	struct wl_listener session_destroy;
	struct wl_listener loop_destroy;
};

/* Production ops wrapping libtam-kms. */
extern const struct tp_kms_ops tp_kms_prod_ops;

/* Output helpers (kms_output.c). */
extern const struct wlr_output_impl tp_kms_output_impl;
struct tp_kms_output *tp_kms_output_from_wlr(struct wlr_output *wlr);
struct tp_kms_output *tp_kms_find_output(struct tp_kms_backend *b,
	uint32_t connector_id);
struct tp_kms_output *tp_kms_output_create(struct tp_kms_backend *b,
	const struct tam_kms_connector *conn);
void tp_kms_output_update_from_snapshot(struct tp_kms_output *out,
	const struct tam_kms_connector *conn);
bool tp_kms_output_validate_state(const struct tp_kms_output *out,
	const struct wlr_output_state *state);
bool tp_kms_output_resolve_mode(const struct tp_kms_output *out,
	const struct wlr_output_state *state, struct tam_kms_mode *dst);
void tp_kms_output_release_pending(struct tp_kms_output *out);
void tp_kms_output_release_front(struct tp_kms_output *out);

/* State machine helpers (kms_state.c). */
bool tp_kms_refresh_snapshot(struct tp_kms_backend *b);
void tp_kms_rescan_connectors(struct tp_kms_backend *b);
bool tp_kms_test_or_commit(struct tp_kms_backend *b,
	const struct wlr_backend_output_state *states, size_t states_len,
	bool commit);
void tp_kms_fb_cache_finish(struct tp_kms_backend *b);
bool tp_kms_output_set_cursor(struct tp_kms_output *out,
	struct wlr_buffer *buffer, int hotspot_x, int hotspot_y);
bool tp_kms_output_move_cursor(struct tp_kms_output *out, int x, int y);
void tp_kms_on_pause(struct tp_kms_backend *b);
void tp_kms_on_resume(struct tp_kms_backend *b);
void tp_kms_on_hotplug(struct tp_kms_backend *b);
void tp_kms_on_flip(struct tp_kms_backend *b,
	const struct tam_kms_flip_event *ev);

#endif
