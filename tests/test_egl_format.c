/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pure tests for the DRM-to-GL format table (src/backend/egl_format.c). */
#include "check.h"
#include "../src/backend/egl_internal.h"

#include <drm/drm_fourcc.h>
#include <string.h>

static void test_from_drm(void) {
	const struct tp_gl_format *fmt;

	fmt = tp_format_from_drm(DRM_FORMAT_ARGB8888);
	CHECK(fmt != NULL);
	CHECK(fmt && fmt->bpp == 4 && fmt->has_alpha);
	CHECK(fmt && fmt->gl_format == GL_BGRA_EXT);
	CHECK(fmt && fmt->gl_type == GL_UNSIGNED_BYTE);

	fmt = tp_format_from_drm(DRM_FORMAT_XRGB8888);
	CHECK(fmt && fmt->bpp == 4 && !fmt->has_alpha);
	CHECK(fmt && fmt->gl_format == GL_BGRA_EXT);

	fmt = tp_format_from_drm(DRM_FORMAT_RGB565);
	CHECK(fmt && fmt->bpp == 2 && !fmt->has_alpha);

	fmt = tp_format_from_drm(DRM_FORMAT_BGR888);
	CHECK(fmt && fmt->bpp == 3 && !fmt->has_alpha);

	fmt = tp_format_from_drm(DRM_FORMAT_ABGR2101010);
	CHECK(fmt && fmt->bpp == 4 && fmt->has_alpha);

	/* Video and unknown formats stay unsupported for upload. */
	CHECK(tp_format_from_drm(DRM_FORMAT_NV12) == NULL);
	CHECK(tp_format_from_drm(0) == NULL);
}

static void test_from_gl(void) {
	const struct tp_gl_format *fmt;

	fmt = tp_format_from_gl(GL_BGRA_EXT, GL_UNSIGNED_BYTE, true);
	CHECK(fmt && fmt->drm_format == DRM_FORMAT_ARGB8888);
	fmt = tp_format_from_gl(GL_BGRA_EXT, GL_UNSIGNED_BYTE, false);
	CHECK(fmt && fmt->drm_format == DRM_FORMAT_XRGB8888);
	fmt = tp_format_from_gl(GL_RGBA, GL_UNSIGNED_BYTE, true);
	CHECK(fmt && fmt->drm_format == DRM_FORMAT_ABGR8888);
	fmt = tp_format_from_gl(GL_RGBA, GL_UNSIGNED_BYTE, false);
	CHECK(fmt && fmt->drm_format == DRM_FORMAT_XBGR8888);
	CHECK(tp_format_from_gl(GL_RGBA, GL_UNSIGNED_SHORT, true) == NULL ||
		tp_format_from_gl(GL_RGBA, GL_UNSIGNED_SHORT, true)->drm_format ==
			DRM_FORMAT_ABGR16161616);
}

static void test_stride(void) {
	const struct tp_gl_format *fmt = tp_format_from_drm(DRM_FORMAT_XRGB8888);
	CHECK(fmt != NULL);
	CHECK(tp_format_check_stride(fmt, 400, 100));
	CHECK(tp_format_check_stride(fmt, 800, 100));
	CHECK(!tp_format_check_stride(fmt, 399, 100));
	CHECK(!tp_format_check_stride(fmt, 0, 100));
	CHECK(!tp_format_check_stride(NULL, 400, 100));
	/* 0.7.52 audit: wlroots min-stride overflow guard. */
	CHECK(!tp_format_check_stride(fmt, 400, 0));
	CHECK(!tp_format_check_stride(fmt, (size_t)-1,
		(uint32_t)INT32_MAX / 4 + 1));
}

static void test_shm_formats(void) {
	struct tp_egl_renderer renderer;
	memset(&renderer, 0, sizeof(renderer));
	struct tp_hw_drm_format_set set;
	memset(&set, 0, sizeof(set));
	tp_fill_shm_formats(&renderer, &set);
	CHECK(set.len > 0);
	CHECK(tp_hw_drm_format_set_has(&set, DRM_FORMAT_XRGB8888,
		DRM_FORMAT_MOD_INVALID));
	CHECK(tp_hw_drm_format_set_has(&set, DRM_FORMAT_XRGB8888,
		DRM_FORMAT_MOD_LINEAR));
	/* 2_10_10_10 needs its extension; absent here, excluded. */
	CHECK(!tp_hw_drm_format_set_has(&set, DRM_FORMAT_ABGR2101010,
		DRM_FORMAT_MOD_INVALID));
	tp_hw_drm_format_set_finish(&set);
}

int main(void) {
	test_from_drm();
	test_from_gl();
	test_stride();
	test_shm_formats();
	CHECK_DONE("test_egl_format");
}
