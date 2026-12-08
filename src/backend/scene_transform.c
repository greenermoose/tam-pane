/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pure logical→buffer helpers matching wlroots 0.20 scene render_data math. */
#include "tam-pane/scene.h"
#include <math.h>
#include <wlr/util/box.h>
#include <wlr/util/transform.h>

int tp_scene_scale_length(int length, int offset, float scale) {
	return (int)round((offset + length) * scale) - (int)round(offset * scale);
}

void tp_scene_scale_box(struct wlr_box *box, float scale) {
	if (!box)
		return;
	box->width = tp_scene_scale_length(box->width, box->x, scale);
	box->height = tp_scene_scale_length(box->height, box->y, scale);
	box->x = (int)round(box->x * scale);
	box->y = (int)round(box->y * scale);
}

void tp_scene_trans_size(int buf_width, int buf_height,
	enum wl_output_transform transform, int *trans_width, int *trans_height) {
	int tw = buf_width;
	int th = buf_height;
	wlr_output_transform_coords(transform, &tw, &th);
	if (trans_width)
		*trans_width = tw;
	if (trans_height)
		*trans_height = th;
}

void tp_scene_logical_viewport(struct wlr_box *out, int so_x, int so_y,
	int buf_width, int buf_height, float scale,
	enum wl_output_transform transform) {
	if (!out)
		return;
	int tw = 0, th = 0;
	tp_scene_trans_size(buf_width, buf_height, transform, &tw, &th);
	float s = scale > 0.0f ? scale : 1.0f;
	out->x = so_x;
	out->y = so_y;
	/* Match wlroots: integer truncation of (trans / scale). */
	out->width = (int)(tw / s);
	out->height = (int)(th / s);
}

void tp_scene_output_local_to_buffer(struct wlr_box *box, float scale,
	enum wl_output_transform transform, int trans_width, int trans_height) {
	if (!box)
		return;
	enum wl_output_transform inv = wlr_output_transform_invert(transform);
	tp_scene_scale_box(box, scale);
	wlr_box_transform(box, box, inv, trans_width, trans_height);
}

void tp_scene_layout_to_buffer_box(struct wlr_box *box, int so_x, int so_y,
	float scale, enum wl_output_transform transform, int trans_width,
	int trans_height) {
	if (!box)
		return;
	box->x -= so_x;
	box->y -= so_y;
	tp_scene_output_local_to_buffer(box, scale, transform, trans_width,
		trans_height);
}
