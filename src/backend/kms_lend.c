/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Lending the graphics card to another program of this session, and taking
 * it again. logind opens the card anew each time, and framebuffers and
 * property blobs belong to the open file that made them, so everything the
 * outputs hold there is made again on the new one. Drawing does not notice:
 * it uses the render node, and its buffers are shared as DMA-BUFs. */
#include "kms_state_private.h"

#include <fcntl.h>
#include <unistd.h>

bool tp_kms_backend_lend(struct tp_hw_backend *wlr) {
	struct tp_kms_backend *b = tp_kms_backend_from_wlr(wlr);
	if (!b || b->active || b->lent || b->drm_fd < 0)
		return false;
	/* The same open file, kept so that the picture stays on screen until
	 * the other program shows its own. logind takes master from it. */
	int kept = fcntl(b->drm_fd, F_DUPFD_CLOEXEC, 3);
	if (kept < 0)
		return false;
	tam_loop_unwatch(b->loop, b->drm_fd);
	tp_session_close_file(b->session, b->drm_fd);
	b->drm_fd = kept;
	b->lent = true;
	return true;
}

static bool remake(struct tp_kms_output *out) {
	struct tp_kms_backend *b = out->backend;
	struct tam_kms_error err = {0};
	if (out->has_mode && b->ops.blob_create_mode(b->ops_ctx, b->drm_fd,
			&out->mode, &out->mode_blob, &err) != TAM_KMS_OK)
		return false;
	if (out->has_gamma && !tp_kms_create_gamma_blob_from_transform(b,
			out->gamma_shown, out->gamma_size, &out->gamma_blob, &err))
		out->has_gamma = false;
	if (out->front_buf && !tp_kms_import_wlr_buffer(b, out->front_buf,
			&out->primary_formats, &out->front_fb, &out->front_fourcc, &err))
		return false;
	if (out->cursor_buf && !tp_kms_import_wlr_buffer(b, out->cursor_buf,
			NULL, &out->cursor_fb, NULL, &err))
		out->cursor_refused = true;
	return true;
}

bool tp_kms_backend_reclaim(struct tp_hw_backend *wlr, int drm_fd) {
	struct tp_kms_backend *b = tp_kms_backend_from_wlr(wlr);
	if (!b || !b->lent || drm_fd < 0)
		return false;
	struct tam_kms_error err = {0};
	struct tp_kms_output *out, *tmp;
	tp_list_for_each(out, &b->outputs, link) {
		if (out->mode_blob.owned)
			b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &out->mode_blob, &err);
		if (out->gamma_blob.owned)
			b->ops.blob_destroy(b->ops_ctx, b->drm_fd, &out->gamma_blob, &err);
		out->mode_blob = out->gamma_blob = (struct tam_kms_blob){0};
		out->front_fb = out->cursor_fb = (struct tam_kms_fb){0};
	}
	tp_kms_fb_cache_finish(b);
	close(b->drm_fd);
	b->drm_fd = drm_fd;
	b->lent = false;
	if (tam_loop_watch(b->loop, drm_fd, TAM_FD_READ, tp_kms_on_drm_readable,
			b) < 0)
		return false;
	tp_list_for_each_safe(out, tmp, &b->outputs, link) {
		if (!remake(out)) {
			tam_log_warn("tam_kms: %s could not be restored; announcing it again",
				out->name);
			tp_hw_output_destroy(&out->wlr);
			b->hotplug_pending = true;
		}
	}
	return true;
}
