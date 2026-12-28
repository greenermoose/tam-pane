/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The EGL display stays open while a renderer uses it, and is closed after
 * the last one (B62). Recovery from a graphics reset creates the new renderer
 * before it destroys the old one, and both get the same display.
 *
 * Runs without a device, and also on the first render node if there is one. */
#include "../src/backend/egl_internal.h"
#include "tam-pane/allocator.h"
#include "tam-pane/region.h"
#include "tam-pane/renderer.h"
#include "check.h"
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <unistd.h>

#define SIZE 16

static bool is_open(EGLDisplay display) {
	return eglQueryString(display, EGL_VERSION) != NULL;
}

/* Fill a buffer in ordinary memory with the renderer and read it back. */
static bool draws(struct tp_hw_renderer *renderer, float r, float g,
	uint32_t want) {
	uint64_t mods[] = {DRM_FORMAT_MOD_LINEAR};
	struct tp_hw_drm_format format = {
		.format = DRM_FORMAT_XRGB8888, .len = 1, .capacity = 1, .modifiers = mods,
	};
	struct tp_hw_allocator *allocator = tp_shm_allocator_create();
	struct tp_hw_buffer *buffer = allocator ?
		tp_hw_allocator_create_buffer(allocator, SIZE, SIZE, &format) : NULL;
	struct tp_egl_render_pass *pass = buffer ?
		tp_egl_begin_pass(renderer, buffer) : NULL;
	bool ok = false;
	if (pass) {
		struct tp_region clip;
		tp_region_init_rect(&clip, 0, 0, SIZE, SIZE);
		tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
			.box = {.width = SIZE, .height = SIZE},
			.color = {.r = r, .g = g, .b = 0, .a = 1},
		}, &clip);
		tp_region_fini(&clip);
		ok = tp_egl_submit_pass(pass);
	}
	void *data;
	uint32_t fourcc;
	size_t stride;
	if (ok && tp_hw_buffer_begin_data_ptr_access(buffer,
			TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &fourcc, &stride)) {
		const uint32_t *last = (const uint32_t *)((const char *)data +
			(SIZE - 1) * stride) + SIZE - 1;
		ok = (*(const uint32_t *)data & 0xffffff) == want &&
			(*last & 0xffffff) == want;
		tp_hw_buffer_end_data_ptr_access(buffer);
	} else {
		ok = false;
	}
	if (buffer)
		tp_hw_buffer_drop(buffer);
	if (allocator)
		tp_hw_allocator_destroy(allocator);
	return ok;
}

static void check_replacing(int drm_fd) {
	struct tp_hw_renderer *old = tp_egl_renderer_create(drm_fd);
	CHECK(old != NULL);
	if (!old)
		return;
	EGLDisplay display = tp_get_renderer(old)->egl->display;
	CHECK(is_open(display));
	CHECK(draws(old, 1, 0, 0xff0000));

	/* Replace it twice, as two resets would. */
	for (int i = 0; i < 2; i++) {
		struct tp_hw_renderer *new = tp_egl_renderer_create(drm_fd);
		CHECK(new != NULL);
		if (!new)
			break;
		CHECK(tp_get_renderer(new)->egl->display == display);
		tp_hw_renderer_destroy(old);
		CHECK(is_open(display));
		CHECK(draws(new, 0, 1, 0x00ff00));
		old = new;
	}
	tp_hw_renderer_destroy(old);
	CHECK(!is_open(display));
}

int main(void) {
	/* Again after closing: the display must open a second time. */
	check_replacing(-1);
	check_replacing(-1);

	int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	if (fd >= 0) {
		check_replacing(fd);
		check_replacing(fd);
		close(fd);
	} else {
		printf("test_egl_display: no render node to open, checked without one\n");
	}
	CHECK_DONE("test_egl_display");
}
