/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/renderer.h"
#include "egl_internal.h"
#include "tam-pane/wire/capture_egl.h"
#include <drm_fourcc.h>
#include <stdlib.h>
#include <wlr/interfaces/wlr_buffer.h>

struct capture_destination {
	struct wlr_buffer base;
	const struct tp_wire_dmabuf *attrs;
};

static void destination_destroy(struct wlr_buffer *b) {
	/* The wrapper is stack-owned and all users are scoped to one pass. */
}

static bool destination_dmabuf(struct wlr_buffer *b, struct wlr_dmabuf_attributes *out) {
	struct capture_destination *dst = wl_container_of(b, dst, base);
	const struct tp_wire_dmabuf *a = dst->attrs;
	*out = (struct wlr_dmabuf_attributes){.width = a->width, .height = a->height,
		.format = a->format, .modifier = a->modifier, .n_planes = a->planes};
	for (unsigned i = 0; i < a->planes; i++) {
		out->fd[i] = a->fd[i];
		out->offset[i] = a->offset[i];
		out->stride[i] = a->stride[i];
	}
	return true;
}

static const struct wlr_buffer_impl destination_impl = {
	.destroy = destination_destroy, .get_dmabuf = destination_dmabuf,
};

static struct wlr_texture *source_texture(struct tp_capture_egl_sample *s) {
	if (!s->texture)
		s->texture = wlr_texture_from_buffer(s->renderer, s->source);
	return s->texture;
}

static const void *read_shm(void *data, size_t *stride) {
	struct tp_capture_egl_sample *s = data;
	void *pixels;
	uint32_t format;
	if (wlr_buffer_begin_data_ptr_access(s->source, WLR_BUFFER_DATA_PTR_ACCESS_READ,
		&pixels, &format, stride)) {
		if (format == s->format) {
			s->mapped = true;
			return pixels;
		}
		wlr_buffer_end_data_ptr_access(s->source);
	}
	struct wlr_texture *texture = source_texture(s);
	if (!texture)
		return NULL;
	*stride = (size_t)s->source->width * 4;
	uint32_t height = s->source->height;
	if (!height || *stride > SIZE_MAX / height)
		return NULL;
	s->readback = malloc(*stride * height);
	if (!s->readback)
		return NULL;
	if (!wlr_texture_read_pixels(texture, &(struct wlr_texture_read_pixels_options){
		.data = s->readback, .format = s->format, .stride = *stride}))
		return NULL;
	return s->readback;
}

static bool copy_dmabuf(void *data, const struct tp_wire_dmabuf *dst,
	const struct tp_wire_capture_box *source, const struct tp_wire_capture_box *damage,
	int *fence_fd) {
	struct tp_capture_egl_sample *s = data;
	struct tp_egl_renderer *renderer = tp_get_renderer(s->renderer);
	struct wlr_texture *tex = renderer ? source_texture(s) : NULL;
	if (!tex)
		return false;
	struct capture_destination out = {.attrs = dst};
	wlr_buffer_init(&out.base, &destination_impl, dst->width, dst->height);
	struct tp_egl_render_pass *pass = tp_egl_begin_pass(s->renderer, &out.base);
	if (!pass) {
		wlr_buffer_drop(&out.base);
		return false;
	}
	struct tp_region clip;
	tp_region_init_rect(&clip, damage->x, damage->y, damage->width, damage->height);
	tp_egl_add_texture(pass, &(struct wlr_render_texture_options){
		.texture = tex, .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
		.filter_mode = WLR_SCALE_FILTER_NEAREST,
		.src_box = {source->x, source->y, source->width, source->height},
		.dst_box = {0, 0, dst->width, dst->height},
	}, &clip);
	bool ok = tp_egl_capture_submit(pass, fence_fd);
	tp_region_fini(&clip);
	wlr_buffer_drop(&out.base);
	return ok;
}

static void *pin_source(void *data) {
	struct tp_capture_egl_sample *s = data;
	return wlr_buffer_lock(s->source);
}

static void unpin_source(void *data) {
	wlr_buffer_unlock(data);
}

struct tp_wire_capture_sample tp_capture_egl_sample_init(struct tp_capture_egl_sample *s,
	struct wlr_renderer *renderer, struct wlr_buffer *source, enum tp_wire_capture_mode mode,
	struct timespec timestamp) {
	*s = (struct tp_capture_egl_sample){.renderer = renderer, .source = source,
		.format = mode == TP_WIRE_CAPTURE_CURSOR ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888};
	return (struct tp_wire_capture_sample){.width = source->width, .height = source->height,
		.timestamp = timestamp, .data = s,
		.read_shm = read_shm, .copy_dmabuf = copy_dmabuf,
		.pin = pin_source, .unpin = unpin_source};
}

void tp_capture_egl_sample_finish(struct tp_capture_egl_sample *s) {
	if (s->mapped)
		wlr_buffer_end_data_ptr_access(s->source);
	if (s->texture)
		wlr_texture_destroy(s->texture);
	free(s->readback);
}
