/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Software drawing into a real display buffer (arch/renderer.md, "Software
 * renderers draw in ordinary memory").
 *
 * Showing a buffer registers it with the display driver, which closes the GEM
 * handle that GBM maps it by. A copy that depends on that handle works for a
 * buffer's first frame and fails for every later one, and the screen freezes.
 * So draw, register the buffer as showing it does, then draw again.
 *
 * Nothing is shown and no display control is needed. The test needs a display
 * card with a working GBM EGL display, and reports a skip without one. */
#include "../src/backend/egl_internal.h"
#include "tam-pane/allocator.h"
#include "tam-pane/region.h"
#include "tam-pane/renderer.h"
#include "check.h"
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <gbm.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <tam_kms.h>
#include <unistd.h>

#define W 320
#define H 200
#define RED 0xff0000u
#define GREEN 0x00ff00u

/* A display-only adapter can allocate a scanout buffer but lack a
 * working EGL display. Probe Mesa independently so a renderer failure
 * on a usable card still fails the test. */
static bool has_egl_display(int card) {
	struct gbm_device *gbm = gbm_create_device(card);
	if (!gbm)
		return false;
	EGLDisplay display = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	bool ok = display != EGL_NO_DISPLAY && eglInitialize(display, NULL, NULL);
	if (ok)
		eglTerminate(display);
	gbm_device_destroy(gbm);
	return ok;
}

static int open_card(void) {
	for (int i = 0; i < 8; i++) {
		char path[32];
		snprintf(path, sizeof(path), "/dev/dri/card%d", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (has_egl_display(fd))
			return fd;
		close(fd);
	}
	return -1;
}

static struct tp_hw_buffer *make_buffer(int card,
	struct tp_hw_allocator **allocator) {
	uint64_t mods[] = {DRM_FORMAT_MOD_INVALID};
	struct tp_hw_drm_format format = {
		.format = DRM_FORMAT_XRGB8888, .len = 1, .capacity = 1, .modifiers = mods,
	};
	*allocator = tp_gbm_allocator_create(card,
		GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
	return *allocator ?
		tp_hw_allocator_create_buffer(*allocator, W, H, &format) : NULL;
}

/* Fill x, y, w, h. alpha below 1 blends, which reads the target. */
static bool fill(struct tp_hw_renderer *renderer, struct tp_hw_buffer *buffer,
	int x, int y, int w, int h, float r, float g, float alpha) {
	struct tp_egl_render_pass *pass = tp_egl_begin_pass(renderer, buffer);
	if (!pass)
		return false;
	struct tp_region clip;
	tp_region_init_rect(&clip, x, y, (unsigned)w, (unsigned)h);
	tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
		.box = {.width = W, .height = H},
		.color = {.r = r * alpha, .g = g * alpha, .b = 0, .a = alpha},
		.blend_mode = TP_HW_RENDER_BLEND_MODE_PREMULTIPLIED,
	}, &clip);
	tp_region_fini(&clip);
	return tp_egl_submit_pass(pass);
}

/* What the display would show, read through a mapping of our own. */
static uint32_t shown(struct tp_hw_buffer *buffer, int x, int y) {
	struct tp_hw_dmabuf_attributes dma;
	if (!tp_hw_buffer_get_dmabuf(buffer, &dma))
		return 0xffffffffu;
	size_t size = dma.offset[0] + (size_t)dma.stride[0] * H;
	unsigned char *map = mmap(NULL, size, PROT_READ, MAP_SHARED, dma.fd[0], 0);
	if (map == MAP_FAILED)
		return 0xffffffffu;
	uint32_t pixel;
	memcpy(&pixel, map + dma.offset[0] + (size_t)dma.stride[0] * (size_t)y +
		(size_t)x * 4, sizeof(pixel));
	munmap(map, size);
	return pixel & 0xffffffu;
}

static bool register_buffer(int card, struct tp_hw_buffer *buffer,
	struct tam_kms_fb *fb) {
	struct tp_hw_dmabuf_attributes dma;
	if (!tp_hw_buffer_get_dmabuf(buffer, &dma))
		return false;
	struct tam_kms_dmabuf kms = {
		.width = W, .height = H, .fourcc = dma.format, .num_planes = 1,
		.fds = {dma.fd[0]}, .strides = {dma.stride[0]},
		.offsets = {dma.offset[0]},
	};
	struct tam_kms_error err = {0};
	return tam_kms_fb_import_dmabuf(card, &kms, fb, &err) == TAM_KMS_OK;
}

static void check_drawing(int card, bool want_shadow) {
	struct tp_hw_renderer *renderer = tp_egl_renderer_create(card);
	CHECK(renderer != NULL);
	if (!renderer)
		return;
	struct tp_egl_renderer *egl = tp_get_renderer(renderer);
	CHECK(egl->use_shadow == want_shadow);

	struct tp_hw_allocator *allocator;
	struct tp_hw_buffer *buffer = make_buffer(card, &allocator);
	CHECK(buffer != NULL);
	if (buffer) {
		CHECK(fill(renderer, buffer, 0, 0, W, H, 1, 0, 1));
		struct tp_egl_buffer *target = tp_buffer_get_or_create(egl, buffer);
		CHECK(target && (target->shadow_fbo != 0) == want_shadow);
		CHECK(tp_renderer_direct_target(renderer, buffer) == !want_shadow);
		if (want_shadow) {
			CHECK(shown(buffer, 0, 0) == RED);
			CHECK(shown(buffer, W - 1, H - 1) == RED);

			struct tam_kms_fb fb = {0};
			CHECK(register_buffer(card, buffer, &fb));

			/* Only the drawn rectangle changes, edges included. */
			CHECK(fill(renderer, buffer, 40, 50, 60, 30, 0, 1, 1));
			CHECK(shown(buffer, 40, 50) == GREEN);
			CHECK(shown(buffer, 99, 79) == GREEN);
			CHECK(shown(buffer, 39, 50) == RED);
			CHECK(shown(buffer, 100, 79) == RED);
			CHECK(shown(buffer, 40, 49) == RED);
			CHECK(shown(buffer, 99, 80) == RED);

			/* Blending sees the earlier frames. */
			CHECK(fill(renderer, buffer, 0, 0, W, H, 0, 1, 0.5f));
			CHECK(shown(buffer, 50, 60) == GREEN);
			uint32_t mixed = shown(buffer, 200, 150);
			CHECK((mixed >> 16) >= 0x7e && (mixed >> 16) <= 0x81);
			CHECK(((mixed >> 8) & 0xff) >= 0x7e && ((mixed >> 8) & 0xff) <= 0x81);

			struct tam_kms_error err = {0};
			tam_kms_fb_destroy(card, &fb, &err);
		}
		tp_hw_buffer_drop(buffer);
	}
	if (allocator)
		tp_hw_allocator_destroy(allocator);
	tp_hw_renderer_destroy(renderer);
}

int main(void) {
	/* Before the first EGL call, which reads them once. */
	setenv("MESA_LOADER_DRIVER_OVERRIDE", "kms_swrast", 1);
	setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
	setenv("GALLIUM_DRIVER", "llvmpipe", 1);
	unsetenv("TAM_PANE_SHADOW");

	int card = open_card();
	if (card < 0) {
		printf("test_shadow_target: skipped, no accessible GBM EGL display\n");
		return 0;
	}
	struct tp_hw_allocator *allocator;
	struct tp_hw_buffer *probe = make_buffer(card, &allocator);
	if (!probe) {
		printf("test_shadow_target: skipped, no software display buffer\n");
		if (allocator)
			tp_hw_allocator_destroy(allocator);
		close(card);
		return 0;
	}

	check_drawing(card, true);
	setenv("TAM_PANE_SHADOW", "0", 1);
	check_drawing(card, false);
	/* Kept until EGL has loaded the graphics driver too. The driver loses 256
	 * bytes of its own each time its last user goes and it is unloaded. */
	tp_hw_buffer_drop(probe);
	tp_hw_allocator_destroy(allocator);
	close(card);
	CHECK_DONE("test_shadow_target");
}
