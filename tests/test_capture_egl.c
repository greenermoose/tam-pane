/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/allocator.h"
#include "tam-pane/renderer.h"
#include "tam-pane/wire/capture_egl.h"
#include <assert.h>
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <gbm.h>
#include <glob.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>

enum { SW = 8, SH = 6, DW = 4, DH = 3 };

static int render_node(void) {
	glob_t nodes = {0};
	int fd = -1;
	if (glob("/dev/dri/renderD*", 0, NULL, &nodes) == 0)
		for (size_t i = 0; i < nodes.gl_pathc && fd < 0; i++)
			fd = open(nodes.gl_pathv[i], O_RDWR | O_CLOEXEC);
	globfree(&nodes);
	return fd;
}

static uint32_t color(int x, int y) {
	return 0xff000000 | (x + 7) * 0x030401 | (y + 4) * 0x101001;
}

static void fill(struct wlr_buffer *src, bool change) {
	void *mapping;
	uint32_t format;
	size_t stride;
	assert(wlr_buffer_begin_data_ptr_access(src, WLR_BUFFER_DATA_PTR_ACCESS_WRITE,
		&mapping, &format, &stride));
	assert(format == DRM_FORMAT_XRGB8888 && stride >= 4 * SW);
	for (int y = 0; y < SH; y++) {
		uint32_t *row = (void *)((char *)mapping + y * stride);
		for (int x = 0; x < SW; x++)
			row[x] = color(x, y) ^ (change ? 0x00ffffffu : 0);
	}
	wlr_buffer_end_data_ptr_access(src);
}

static void verify(struct wlr_renderer *renderer, struct wlr_buffer *dst, bool partial) {
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, dst);
	assert(texture);
	uint32_t pixels[DW * DH];
	assert(wlr_texture_read_pixels(texture, &(struct wlr_texture_read_pixels_options){
		.data = pixels, .format = DRM_FORMAT_XRGB8888, .stride = DW * 4}));
	for (int y = 0; y < DH; y++)
		for (int x = 0; x < DW; x++) {
			uint32_t expected = color(x + 2, y + 1);
			if (partial && x >= 1 && x < 3 && y == 1)
				expected ^= 0x00ffffff;
			assert((pixels[y * DW + x] & 0x00ffffff) == (expected & 0x00ffffff));
		}
	wlr_texture_destroy(texture);
}

int main(void) {
	int fd = render_node();
	if (fd < 0) {
		fputs("capture EGL test requires an accessible DRM render node\n", stderr);
		return 77;
	}
	struct wlr_renderer *renderer = tp_egl_renderer_create(fd);
	struct wlr_allocator *gpu = tp_gbm_allocator_create(fd, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
	struct wlr_allocator *shm = tp_shm_allocator_create();
	assert(renderer && gpu && shm);
	uint64_t linear = DRM_FORMAT_MOD_LINEAR;
	const struct wlr_drm_format format = {
		.format = DRM_FORMAT_XRGB8888, .len = 1, .capacity = 1, .modifiers = &linear,
	};
	struct wlr_buffer *src = wlr_allocator_create_buffer(shm, SW, SH, &format);
	struct wlr_buffer *dst = wlr_allocator_create_buffer(gpu, DW, DH, &format);
	assert(src && dst);
	struct wlr_dmabuf_attributes attrs;
	assert(wlr_buffer_get_dmabuf(dst, &attrs));
	struct tp_wire_dmabuf target = {.width = DW, .height = DH, .format = attrs.format,
		.modifier = attrs.modifier, .planes = attrs.n_planes};
	for (unsigned i = 0; i < target.planes; i++) {
		target.fd[i] = attrs.fd[i];
		target.offset[i] = attrs.offset[i];
		target.stride[i] = attrs.stride[i];
	}
	for (unsigned i = 0; i < 2; i++) {
		fill(src, i != 0);
		struct tp_capture_egl_sample sample_data;
		struct tp_wire_capture_sample sample = tp_capture_egl_sample_init(&sample_data,
			renderer, src, TP_WIRE_CAPTURE_CONTENT, (struct timespec){0});
		struct tp_wire_capture_box source = {2, 1, DW, DH};
		struct tp_wire_capture_box damage = i ? (struct tp_wire_capture_box){1, 1, 2, 1} :
			(struct tp_wire_capture_box){0, 0, DW, DH};
		int fence = -1;
		assert(sample.copy_dmabuf(sample.data, &target, &source, &damage, &fence));
		tp_capture_egl_sample_finish(&sample_data);
		if (fence >= 0) {
			struct pollfd p = {fence, POLLIN, 0};
			struct sync_file_info info = {0};
			assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN));
			assert(ioctl(fence, SYNC_IOC_FILE_INFO, &info) == 0 && info.status == 1);
			close(fence);
		}
		verify(renderer, dst, i != 0);
	}
	wlr_buffer_drop(dst);
	wlr_buffer_drop(src);
	wlr_allocator_destroy(shm);
	wlr_allocator_destroy(gpu);
	wlr_renderer_destroy(renderer);
	close(fd);
	puts("EGL capture: real GBM DMA-BUF import, cropped GPU copy, and clipped update passed");
	return 0;
}
