/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Render pass options and texture types shared by the EGL/GLES2
 * renderer and the scene (0.8.29). See arch/renderer.md. */
#pragma once
#include "tam-pane/platform/storage.h"

struct tp_hw_render_color { float r, g, b, a; };
enum tp_hw_render_blend_mode { TP_HW_RENDER_BLEND_MODE_PREMULTIPLIED, TP_HW_RENDER_BLEND_MODE_NONE };
enum tp_hw_scale_filter_mode { TP_HW_SCALE_FILTER_BILINEAR, TP_HW_SCALE_FILTER_NEAREST };
struct tp_hw_render_rect_options {
	struct tp_hw_box box;
	struct tp_hw_render_color color;
	enum tp_hw_render_blend_mode blend_mode;
};
struct tp_hw_render_texture_options {
	struct tp_hw_texture *texture;
	struct tp_hw_fbox src_box;
	struct tp_hw_box dst_box;
	const float *alpha;
	enum tp_hw_output_transform transform;
	enum tp_hw_render_blend_mode blend_mode;
	enum tp_hw_scale_filter_mode filter_mode;
};
struct tp_hw_texture_read_pixels_options {
	void *data;
	uint32_t format, stride, dst_x, dst_y;
	struct tp_hw_box src_box;
};
struct tp_hw_texture {
	const struct tp_hw_texture_impl *impl;
	struct tp_hw_renderer *renderer;
	uint32_t width, height;
};
struct tp_hw_texture_impl {
	void (*destroy)(struct tp_hw_texture *);
	bool (*read_pixels)(struct tp_hw_texture *, const struct tp_hw_texture_read_pixels_options *);
	uint32_t (*preferred_read_format)(struct tp_hw_texture *);
};
struct tp_hw_renderer {
	const struct tp_hw_renderer_impl *impl;
	uint32_t render_buffer_caps;
	struct { struct tp_signal lost, destroy; } events;
};
struct tp_hw_renderer_impl {
	void (*destroy)(struct tp_hw_renderer *);
	const struct tp_hw_drm_format_set *(*get_texture_formats)(struct tp_hw_renderer *, uint32_t);
	const struct tp_hw_drm_format_set *(*get_render_formats)(struct tp_hw_renderer *);
	int (*get_drm_fd)(struct tp_hw_renderer *);
	struct tp_hw_texture *(*texture_from_buffer)(struct tp_hw_renderer *, struct tp_hw_buffer *);
};
static inline void tp_hw_renderer_init(struct tp_hw_renderer *r, const struct tp_hw_renderer_impl *impl, uint32_t caps) {
	r->impl = impl;
	r->render_buffer_caps = caps;
	tp_signal_init(&r->events.lost);
	tp_signal_init(&r->events.destroy);
}
static inline void tp_hw_renderer_destroy(struct tp_hw_renderer *r) {
	tp_signal_emit_mutable(&r->events.destroy, r);
	r->impl->destroy(r);
}
static inline const struct tp_hw_drm_format_set *tp_hw_renderer_get_texture_formats(struct tp_hw_renderer *r, uint32_t caps) {
	return r->impl->get_texture_formats(r, caps);
}
static inline const struct tp_hw_drm_format_set *tp_hw_renderer_get_render_formats(struct tp_hw_renderer *r) {
	return r->impl->get_render_formats(r);
}
static inline int tp_hw_renderer_get_drm_fd(struct tp_hw_renderer *r) {
	return r->impl->get_drm_fd(r);
}
static inline void tp_hw_texture_init(struct tp_hw_texture *t, struct tp_hw_renderer *r,
		const struct tp_hw_texture_impl *impl, uint32_t width, uint32_t height) {
	*t = (struct tp_hw_texture){impl, r, width, height};
}
static inline struct tp_hw_texture *tp_hw_texture_from_buffer(struct tp_hw_renderer *r, struct tp_hw_buffer *b) {
	return r->impl->texture_from_buffer(r, b);
}
static inline void tp_hw_texture_destroy(struct tp_hw_texture *t) {
	if (t)
		t->impl->destroy(t);
}
static inline bool tp_hw_texture_read_pixels(struct tp_hw_texture *t, const struct tp_hw_texture_read_pixels_options *opts) {
	return t->impl->read_pixels(t, opts);
}
static inline void tp_hw_texture_read_pixels_options_get_src_box(const struct tp_hw_texture_read_pixels_options *opts,
		struct tp_hw_texture *t, struct tp_hw_box *box) {
	*box = opts->src_box.width ? opts->src_box : (struct tp_hw_box){0, 0, t->width, t->height};
}
static inline void tp_hw_render_texture_options_get_src_box(const struct tp_hw_render_texture_options *opts,
		struct tp_hw_fbox *box) {
	*box = opts->src_box.width ? opts->src_box :
		(struct tp_hw_fbox){0, 0, opts->texture->width, opts->texture->height};
}
static inline void tp_hw_render_texture_options_get_dst_box(const struct tp_hw_render_texture_options *opts,
		struct tp_hw_box *box) {
	*box = opts->dst_box.width ? opts->dst_box :
		(struct tp_hw_box){0, 0, opts->texture->width, opts->texture->height};
}
static inline float tp_hw_render_texture_options_get_alpha(const struct tp_hw_render_texture_options *opts) {
	return opts->alpha ? *opts->alpha : 1;
}
static inline void tp_hw_render_rect_options_get_box(const struct tp_hw_render_rect_options *opts,
		struct tp_hw_buffer *b, struct tp_hw_box *box) {
	*box = opts->box.width ? opts->box : (struct tp_hw_box){0, 0, b->width, b->height};
}
