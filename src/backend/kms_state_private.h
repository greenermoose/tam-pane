/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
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

bool tp_kms_backend_is_master(struct tp_kms_backend *b);
bool tp_kms_commit_cursor_plane(struct tp_kms_output *out, bool check);
bool tp_kms_create_gamma_blob_from_transform(struct tp_kms_backend *b,
	const struct tp_color_transform *tr, size_t gamma_size,
	struct tam_kms_blob *out_blob, struct tam_kms_error *err);
bool tp_kms_import_wlr_buffer(struct tp_kms_backend *b, struct tp_hw_buffer *buf,
	const struct tp_hw_drm_format_set *primary_formats,
	struct tam_kms_fb *out_fb, uint32_t *out_fourcc,
	struct tam_kms_error *err);
bool tp_kms_run_modeset_with_ladder(struct tp_kms_backend *b,
	struct staged_output *staged, size_t n, bool commit,
	struct tam_kms_routing *out_routing, int *out_errno);
bool tp_kms_submit_frame(struct tp_kms_output *out,
	const struct tam_kms_output_config *cfg, struct tam_kms_error *err);
const struct tam_kms_connector *tp_kms_snap_find_connector(
	const struct tam_kms_snapshot *snap, uint32_t connector_id);
enum tam_kms_result tp_kms_submit(struct tp_kms_output *out,
	const struct tam_kms_request *req, struct tam_kms_error *err);
void tp_kms_add_pointer(struct tp_kms_output *out, struct tam_kms_request *req);
void tp_kms_attempt_resume_restore(struct tp_kms_backend *b);
void tp_kms_on_frame_idle(void *data);
void tp_kms_restore_pointer(struct tp_kms_output *out);
void tp_kms_schedule_idle_frame(struct tp_kms_output *out, bool present);
void tp_kms_send_pointer(struct tp_kms_output *out);
void tp_kms_staged_cleanup_temps(struct tp_kms_backend *b,
	struct staged_output *staged, size_t n);
