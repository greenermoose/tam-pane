/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DRM-to-GL pixel format table and stride rules (P6 0.7.51).
 *
 * Table contents mirror wlroots render/gles2/pixel_format.c (MIT);
 * the stride/alpha rules are restated for these formats only instead
 * of carrying wlroots' generated format-info table. All formats here
 * are packed with one pixel per block. See UPSTREAM.md.
 */
#include "egl_internal.h"

#include <drm/drm_fourcc.h>

static const struct tp_gl_format tp_formats[] = {
	{
		.drm_format = DRM_FORMAT_ARGB8888,
		.gl_format = GL_BGRA_EXT,
		.gl_type = GL_UNSIGNED_BYTE,
		.bpp = 4,
		.has_alpha = true,
	},
	{
		.drm_format = DRM_FORMAT_XRGB8888,
		.gl_format = GL_BGRA_EXT,
		.gl_type = GL_UNSIGNED_BYTE,
		.bpp = 4,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_XBGR8888,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_BYTE,
		.bpp = 4,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_ABGR8888,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_BYTE,
		.bpp = 4,
		.has_alpha = true,
	},
	{
		.drm_format = DRM_FORMAT_BGR888,
		.gl_format = GL_RGB,
		.gl_type = GL_UNSIGNED_BYTE,
		.bpp = 3,
		.has_alpha = false,
	},
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	{
		.drm_format = DRM_FORMAT_RGBX4444,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT_4_4_4_4,
		.bpp = 2,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_RGBA4444,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT_4_4_4_4,
		.bpp = 2,
		.has_alpha = true,
	},
	{
		.drm_format = DRM_FORMAT_RGBX5551,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT_5_5_5_1,
		.bpp = 2,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_RGBA5551,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT_5_5_5_1,
		.bpp = 2,
		.has_alpha = true,
	},
	{
		.drm_format = DRM_FORMAT_RGB565,
		.gl_format = GL_RGB,
		.gl_type = GL_UNSIGNED_SHORT_5_6_5,
		.bpp = 2,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_XBGR2101010,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_INT_2_10_10_10_REV_EXT,
		.bpp = 4,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_ABGR2101010,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_INT_2_10_10_10_REV_EXT,
		.bpp = 4,
		.has_alpha = true,
	},
#ifdef DRM_FORMAT_BGR161616F
	{
		.drm_format = DRM_FORMAT_BGR161616F,
		.gl_format = GL_RGB,
		.gl_type = GL_HALF_FLOAT_OES,
		.bpp = 6,
		.has_alpha = false,
	},
#endif
	{
		.drm_format = DRM_FORMAT_XBGR16161616F,
		.gl_format = GL_RGBA,
		.gl_type = GL_HALF_FLOAT_OES,
		.bpp = 8,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_ABGR16161616F,
		.gl_format = GL_RGBA,
		.gl_type = GL_HALF_FLOAT_OES,
		.bpp = 8,
		.has_alpha = true,
	},
#ifdef DRM_FORMAT_BGR161616
	{
		.drm_format = DRM_FORMAT_BGR161616,
		.gl_internalformat = GL_RGB16_EXT,
		.gl_format = GL_RGB,
		.gl_type = GL_UNSIGNED_SHORT,
		.bpp = 6,
		.has_alpha = false,
	},
#endif
	{
		.drm_format = DRM_FORMAT_XBGR16161616,
		.gl_internalformat = GL_RGBA16_EXT,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT,
		.bpp = 8,
		.has_alpha = false,
	},
	{
		.drm_format = DRM_FORMAT_ABGR16161616,
		.gl_internalformat = GL_RGBA16_EXT,
		.gl_format = GL_RGBA,
		.gl_type = GL_UNSIGNED_SHORT,
		.bpp = 8,
		.has_alpha = true,
	},
#endif /* little-endian only formats (GL types need LE host) */
};

const struct tp_gl_format *tp_format_from_drm(uint32_t drm_format) {
	for (size_t i = 0; i < sizeof(tp_formats) / sizeof(tp_formats[0]); i++) {
		if (tp_formats[i].drm_format == drm_format) {
			return &tp_formats[i];
		}
	}
	return NULL;
}

const struct tp_gl_format *tp_format_from_gl(GLint gl_format, GLint gl_type,
		bool has_alpha) {
	for (size_t i = 0; i < sizeof(tp_formats) / sizeof(tp_formats[0]); i++) {
		if (tp_formats[i].gl_format != gl_format ||
				tp_formats[i].gl_type != gl_type) {
			continue;
		}
		if (tp_formats[i].has_alpha != has_alpha) {
			continue;
		}
		return &tp_formats[i];
	}
	return NULL;
}

bool tp_format_supported(struct tp_egl_renderer *renderer,
		const struct tp_gl_format *format) {
	if (format->gl_type == GL_UNSIGNED_INT_2_10_10_10_REV_EXT &&
			!renderer->exts.ext_texture_type_2_10_10_10_rev) {
		return false;
	}
	if (format->gl_type == GL_HALF_FLOAT_OES &&
			!renderer->exts.oes_texture_half_float_linear) {
		return false;
	}
	if (format->gl_type == GL_UNSIGNED_SHORT &&
			!renderer->exts.ext_texture_norm16) {
		return false;
	}
	/* BGRA8888 support is verified at renderer creation, as in wlroots. */
	return true;
}

void tp_fill_shm_formats(struct tp_egl_renderer *renderer,
		struct tp_hw_drm_format_set *out) {
	for (size_t i = 0; i < sizeof(tp_formats) / sizeof(tp_formats[0]); i++) {
		if (!tp_format_supported(renderer, &tp_formats[i])) {
			continue;
		}
		tp_hw_drm_format_set_add(out, tp_formats[i].drm_format,
			DRM_FORMAT_MOD_INVALID);
		tp_hw_drm_format_set_add(out, tp_formats[i].drm_format,
			DRM_FORMAT_MOD_LINEAR);
	}
}

bool tp_format_check_stride(const struct tp_gl_format *format, size_t stride,
		uint32_t width) {
	if (!format || format->bpp <= 0 || width == 0) {
		return false;
	}
	/* Mirror wlroots' min-stride overflow guard: widths past what a
	 * signed GL coordinate can address are invalid, not just wide. */
	if (width > (uint32_t)INT32_MAX / (uint32_t)format->bpp) {
		return false;
	}
	return stride >= (size_t)width * (size_t)format->bpp;
}
