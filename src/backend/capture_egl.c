/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/renderer.h"
#include "egl_internal.h"
#include "tam-pane/wire/capture_egl.h"
#include <drm/drm_fourcc.h>
#include <stdlib.h>
#include "tam-pane/platform/native.h"

struct capture_destination {
	struct tp_hw_buffer base;
	const struct tp_wire_dmabuf *attrs;
};

static void destination_destroy(struct tp_hw_buffer *b) {
	/* Release renderer attachments before this stack wrapper expires. */
	tp_hw_buffer_finish(b);
}

static bool destination_dmabuf(struct tp_hw_buffer *b, struct tp_hw_dmabuf_attributes *out) {
	struct capture_destination *dst = tp_container_of(b, dst, base);
	const struct tp_wire_dmabuf *a = dst->attrs;
	*out = (struct tp_hw_dmabuf_attributes){.width = a->width, .height = a->height,
		.format = a->format, .modifier = a->modifier, .n_planes = a->planes};
	for (unsigned i = 0; i < a->planes; i++) {
		out->fd[i] = a->fd[i];
		out->offset[i] = a->offset[i];
		out->stride[i] = a->stride[i];
	}
	return true;
}

static const struct tp_hw_buffer_impl destination_impl = {
	.destroy = destination_destroy, .get_dmabuf = destination_dmabuf,
};

static struct tp_hw_texture *source_texture(struct tp_capture_egl_sample *s) {
	if (!s->texture)
		s->texture = tp_hw_texture_from_buffer(s->renderer, s->source);
	return s->texture;
}

static const void *read_shm(void *data, size_t *stride) {
	struct tp_capture_egl_sample *s = data;
	void *pixels;
	uint32_t format;
	/* A GBM mapping can still contain stale guest memory after a GPU
	 * draw. Read direct render targets through their EGL framebuffer. */
	if (!tp_renderer_direct_target(s->renderer, s->source) &&
	    tp_hw_buffer_begin_data_ptr_access(s->source, TP_HW_BUFFER_DATA_PTR_ACCESS_READ,
		&pixels, &format, stride)) {
		if (format == s->format) {
			s->mapped = true;
			return pixels;
		}
		tp_hw_buffer_end_data_ptr_access(s->source);
	}
	struct tp_hw_texture *texture = source_texture(s);
	if (!texture)
		return NULL;
	*stride = (size_t)s->source->width * 4;
	uint32_t height = s->source->height;
	if (!height || *stride > SIZE_MAX / height)
		return NULL;
	s->readback = malloc(*stride * height);
	if (!s->readback)
		return NULL;
	if (!tp_hw_texture_read_pixels(texture, &(struct tp_hw_texture_read_pixels_options){
		.data = s->readback, .format = s->format, .stride = *stride}))
		return NULL;
	return s->readback;
}

static bool copy_dmabuf(void *data, const struct tp_wire_dmabuf *dst,
	const struct tp_wire_capture_box *source, const struct tp_wire_capture_box *damage,
	int *fence_fd) {
	struct tp_capture_egl_sample *s = data;
	struct tp_egl_renderer *renderer = tp_get_renderer(s->renderer);
	struct tp_hw_texture *tex = renderer ? source_texture(s) : NULL;
	if (!tex)
		return false;
	struct capture_destination out = {.attrs = dst};
	tp_hw_buffer_init(&out.base, &destination_impl, dst->width, dst->height);
	struct tp_egl_render_pass *pass = tp_egl_begin_pass(s->renderer, &out.base);
	if (!pass) {
		tp_hw_buffer_drop(&out.base);
		return false;
	}
	struct tp_region clip;
	tp_region_init_rect(&clip, damage->x, damage->y, damage->width, damage->height);
	tp_egl_add_texture(pass, &(struct tp_hw_render_texture_options){
		.texture = tex, .blend_mode = TP_HW_RENDER_BLEND_MODE_NONE,
		.filter_mode = TP_HW_SCALE_FILTER_NEAREST,
		.src_box = {source->x, source->y, source->width, source->height},
		.dst_box = {0, 0, dst->width, dst->height},
	}, &clip);
	bool ok = tp_egl_capture_submit(pass, fence_fd);
	tp_region_fini(&clip);
	tp_hw_buffer_drop(&out.base);
	return ok;
}

static void *pin_source(void *data) {
	struct tp_capture_egl_sample *s = data;
	return tp_hw_buffer_lock(s->source);
}

static void unpin_source(void *data) {
	tp_hw_buffer_unlock(data);
}

struct tp_wire_capture_sample tp_capture_egl_sample_init(struct tp_capture_egl_sample *s,
	struct tp_hw_renderer *renderer, struct tp_hw_buffer *source, enum tp_wire_capture_mode mode,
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
		tp_hw_buffer_end_data_ptr_access(s->source);
	if (s->texture)
		tp_hw_texture_destroy(s->texture);
	free(s->readback);
}
