/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_state_private.h"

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
void tp_kms_add_pointer(struct tp_kms_output *out, struct tam_kms_request *req) {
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
bool tp_kms_commit_cursor_plane(struct tp_kms_output *out, bool check) {
	struct tp_kms_backend *b = out->backend;
	if (!b || !b->active || !b->snapshot_valid || !b->snap || !b->scratch_req)
		return false;
	if (!out->desired_enabled || out->crtc_id == 0 || out->cursor_plane_id == 0)
		return false;
	if (!tp_kms_backend_is_master(b))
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
	tp_kms_add_pointer(out, req);
	struct tam_kms_error err = {0};
	if (out->pointer_busy || out->flip_pending) {
		if (check && b->ops.apply(b->ops_ctx, b->drm_fd, req,
				TAM_KMS_APPLY_TEST_ONLY, 0, &err) != TAM_KMS_OK)
			return false;
		out->cursor_dirty = true;
	} else {
		if (tp_kms_submit(out, req, &err) != TAM_KMS_OK)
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
void tp_kms_send_pointer(struct tp_kms_output *out) {
	if (!out->cursor_dirty || !out->backend->active ||
			out->pointer_busy || out->flip_pending)
		return;
	if (!tp_kms_commit_cursor_plane(out, false) && out->cursor_buf) {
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
		if (tp_kms_commit_cursor_plane(out, false))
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
	if (!tp_kms_import_wlr_buffer(b, buffer, NULL, &fb, NULL, &err))
		return false;

	struct tp_hw_buffer *prev_buf = out->cursor_buf;
	struct tam_kms_fb prev_fb = out->cursor_fb;
	int prev_hx = out->cursor_hx, prev_hy = out->cursor_hy;

	out->cursor_buf = tp_hw_buffer_lock(buffer);
	out->cursor_fb = fb;
	out->cursor_hx = hotspot_x;
	out->cursor_hy = hotspot_y;

	if (!tp_kms_commit_cursor_plane(out, true)) {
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
	return tp_kms_commit_cursor_plane(out, false);
}
