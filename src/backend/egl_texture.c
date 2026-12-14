/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Texture import, update, and readback for the direct renderer
 * (P6 0.7.51). Mirrors wlroots render/gles2/texture.c (MIT):
 * DMABUF textures borrow the per-buffer GL texture, data-pointer
 * textures own an uploaded copy. Our addition is the per-buffer
 * wrapper cache with refcounting, so paint stops creating and
 * destroying a texture object per frame. See arch/renderer.md.
 */
#include "egl_internal.h"
#include "region_wlr.h"

#include "tam-pane/buffer.h"

#include <drm/drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/render/dmabuf.h>
#else
#include "tam-pane/platform/native.h"
#endif

static const struct tp_hw_texture_impl tp_texture_impl_obj;

bool tp_texture_is_ours(struct tp_hw_texture *texture) {
	return texture && texture->impl == &tp_texture_impl_obj;
}

struct tp_egl_texture *tp_get_texture(struct tp_hw_texture *texture) {
	if (!tp_texture_is_ours(texture)) {
		return NULL;
	}
	return tp_container_of(texture, (struct tp_egl_texture *)NULL, tp_hw_texture);
}

const struct tp_hw_texture_impl *tp_texture_impl(void) {
	return &tp_texture_impl_obj;
}

static struct tp_egl_texture *texture_create(
		struct tp_egl_renderer *renderer, uint32_t width, uint32_t height) {
	struct tp_egl_texture *texture = calloc(1, sizeof(*texture));
	if (!texture) {
		tam_log_error("tam egl: texture allocation failed");
		return NULL;
	}
	tp_hw_texture_init(&texture->tp_hw_texture, &renderer->tp_hw_renderer,
		&tp_texture_impl_obj, width, height);
	texture->renderer = renderer;
	texture->refcount = 1;
	tp_list_insert(&renderer->textures, &texture->link);
	return texture;
}

void tp_texture_free_gl(struct tp_egl_texture *texture) {
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(texture->renderer->egl, &prev)) {
		/* The GL names leak until context destroy; zero the
		 * fields so no caller can reuse the dead ids. */
		tam_log_warn("tam egl: cannot make current to delete texture GL");
		texture->tex = 0;
		texture->fbo = 0;
		return;
	}
	glDeleteTextures(1, &texture->tex);
	glDeleteFramebuffers(1, &texture->fbo);
	texture->tex = 0;
	texture->fbo = 0;
	tp_egl_restore_context(&prev);
}

static void texture_handle_destroy(struct tp_hw_texture *tp_hw_texture) {
	struct tp_egl_texture *texture = tp_get_texture(tp_hw_texture);
	if (!texture) {
		return;
	}
	struct tp_egl_buffer *tb = texture->buffer;
	bool borrowed = texture->dmabuf_borrowed;
	texture->refcount--;
	if (texture->refcount > 0) {
		if (borrowed && tb) {
			tp_hw_buffer_unlock(tb->buffer);
		}
		return;
	}
	tp_list_remove(&texture->link);
	if (tb && tb->cached_texture == texture) {
		tb->cached_texture = NULL;
	}
	if (borrowed) {
		struct tp_hw_buffer *buf = tb ? tb->buffer : NULL;
		texture->buffer = NULL;
		free(texture);
		if (buf) {
			tp_hw_buffer_unlock(buf);
		}
		return;
	}
	texture->buffer = NULL;
	tp_texture_free_gl(texture);
	free(texture);
}

/* Upload damage rects from a data-pointer buffer into a mutable
 * texture. damage NULL means the whole texture. Caller holds no GL
 * current requirement; we make current and restore. */
static bool upload_damage(struct tp_egl_texture *texture,
		struct tp_hw_buffer *buffer, struct tp_render_clip damage) {
	if (texture->drm_format == DRM_FORMAT_INVALID) {
		return false;
	}
	const struct tp_gl_format *fmt = tp_format_from_drm(texture->drm_format);
	if (!fmt) {
		return false;
	}
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	if (!tp_hw_buffer_begin_data_ptr_access(buffer,
			TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
		return false;
	}
	bool ok = false;
	if (format == texture->drm_format &&
			(uint32_t)buffer->width == texture->tp_hw_texture.width &&
			(uint32_t)buffer->height == texture->tp_hw_texture.height &&
			tp_format_check_stride(fmt, stride, buffer->width) &&
			stride % (size_t)fmt->bpp == 0 &&
			stride / (size_t)fmt->bpp <= (size_t)INT32_MAX) {
		struct tp_saved_ctx prev;
		if (tp_egl_make_current(texture->renderer->egl, &prev)) {
			struct tp_box32 bounds = {0, 0, buffer->width, buffer->height};
			glGetError();
			glBindTexture(GL_TEXTURE_2D, texture->tex);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glPixelStorei(GL_UNPACK_ROW_LENGTH_EXT,
				(GLint)(stride / (size_t)fmt->bpp));
			size_t count = damage.enabled ? damage.count : 1;
			for (size_t i = 0; i < count; i++) {
				struct tp_box32 rect = damage.enabled ? tp_render_clip_box(damage, i) : bounds;
				if (!tp_clip_box(&rect, bounds))
					continue;
				glPixelStorei(GL_UNPACK_SKIP_PIXELS_EXT, rect.x1);
				glPixelStorei(GL_UNPACK_SKIP_ROWS_EXT, rect.y1);
				glTexSubImage2D(GL_TEXTURE_2D, 0, rect.x1,
					rect.y1, rect.x2 - rect.x1,
					rect.y2 - rect.y1, fmt->gl_format,
					fmt->gl_type, data);
			}
			glPixelStorei(GL_UNPACK_ROW_LENGTH_EXT, 0);
			glPixelStorei(GL_UNPACK_SKIP_PIXELS_EXT, 0);
			glPixelStorei(GL_UNPACK_SKIP_ROWS_EXT, 0);
			glBindTexture(GL_TEXTURE_2D, 0);
			ok = glGetError() == GL_NO_ERROR;
			tp_egl_restore_context(&prev);
		}
	}
	tp_hw_buffer_end_data_ptr_access(buffer);
	return ok;
}

bool tp_egl_texture_upload(struct tp_hw_texture *tp_hw_texture,
		struct tp_hw_buffer *buffer, const struct tp_region *damage) {
	struct tp_egl_texture *texture = tp_get_texture(tp_hw_texture);
	return texture && upload_damage(texture, buffer, tp_render_clip_native(damage));
}

#ifndef TP_NATIVE_PRODUCTION
static bool texture_update_from_buffer(struct tp_hw_texture *tp_hw_texture,
		struct tp_hw_buffer *buffer, const pixman_region32_t *damage) {
	struct tp_egl_texture *texture = tp_get_texture(tp_hw_texture);
	if (!texture) {
		return false;
	}
	return upload_damage(texture, buffer, tp_render_clip_wlr(damage));
}
#endif

static bool texture_bind_fbo(struct tp_egl_texture *texture) {
	if (texture->dmabuf_borrowed) {
		if (!texture->buffer || texture->buffer->external_only) {
			return false;
		}
		GLuint fbo = tp_buffer_get_fbo(texture->buffer);
		if (!fbo) {
			return false;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		return true;
	}
	if (!texture->fbo) {
		glGenFramebuffers(1, &texture->fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, texture->fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			texture->target, texture->tex, 0);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) !=
				GL_FRAMEBUFFER_COMPLETE) {
			tam_log_error("tam egl: texture FBO incomplete");
			glDeleteFramebuffers(1, &texture->fbo);
			texture->fbo = 0;
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			return false;
		}
	} else {
		glBindFramebuffer(GL_FRAMEBUFFER, texture->fbo);
	}
	return true;
}

static bool texture_read_pixels(struct tp_hw_texture *tp_hw_texture,
		const struct tp_hw_texture_read_pixels_options *options) {
	struct tp_egl_texture *texture = tp_get_texture(tp_hw_texture);
	if (!texture) {
		return false;
	}
	const struct tp_gl_format *fmt = tp_format_from_drm(options->format);
	if (!fmt || !tp_format_supported(texture->renderer, fmt)) {
		tam_log_error("tam egl: readback format unsupported");
		return false;
	}
	struct tp_hw_box src;
	tp_hw_texture_read_pixels_options_get_src_box(options, tp_hw_texture, &src);
	if (src.width <= 0 || src.height <= 0 ||
			(uint64_t)options->dst_x + src.width > options->stride / fmt->bpp)
		return false;
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(texture->renderer->egl, &prev)) {
		return false;
	}
	bool ok = false;
	if (texture_bind_fbo(texture)) {
		glFinish();
		glGetError();
#ifndef TP_NATIVE_PRODUCTION
		unsigned char *p =
			(unsigned char *)wlr_texture_read_pixel_options_get_data(
				options);
#else
		unsigned char *p = (unsigned char *)options->data +
			(size_t)options->stride * options->dst_y + (size_t)options->dst_x * fmt->bpp;
#endif
		size_t min_stride = (size_t)src.width * (size_t)fmt->bpp;
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		if (min_stride == options->stride && options->dst_x == 0) {
			glReadPixels(src.x, src.y, src.width, src.height,
				fmt->gl_format, fmt->gl_type, p);
		} else if (texture->renderer->exts.nv_pack_subimage &&
				options->stride % (size_t)fmt->bpp == 0 &&
				options->stride / (size_t)fmt->bpp <= (size_t)INT32_MAX) {
			glPixelStorei(GL_PACK_ROW_LENGTH_NV,
				(GLint)(options->stride / (size_t)fmt->bpp));
			glReadPixels(src.x, src.y, src.width, src.height,
				fmt->gl_format, fmt->gl_type, p);
			glPixelStorei(GL_PACK_ROW_LENGTH_NV, 0);
		} else {
			for (int32_t i = 0; i < src.height; i++) {
				glReadPixels(src.x, src.y + i, src.width, 1,
					fmt->gl_format, fmt->gl_type,
					p + (size_t)i * options->stride);
			}
		}
		ok = glGetError() == GL_NO_ERROR;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	tp_egl_restore_context(&prev);
	return ok;
}

static uint32_t texture_preferred_read_format(
		struct tp_hw_texture *tp_hw_texture) {
	struct tp_egl_texture *texture = tp_get_texture(tp_hw_texture);
	if (!texture) {
		return DRM_FORMAT_INVALID;
	}
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(texture->renderer->egl, &prev)) {
		return DRM_FORMAT_INVALID;
	}
	uint32_t result = DRM_FORMAT_INVALID;
	if (texture_bind_fbo(texture)) {
		result = DRM_FORMAT_ABGR8888;
		GLint gl_format = -1, gl_type = -1, alpha_size = -1;
		glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &gl_format);
		glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &gl_type);
		glGetIntegerv(GL_ALPHA_BITS, &alpha_size);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		const struct tp_gl_format *fmt = tp_format_from_gl(gl_format,
			gl_type, alpha_size > 0);
		if (fmt) {
			result = fmt->drm_format;
		}
	}
	tp_egl_restore_context(&prev);
	return result;
}

static const struct tp_hw_texture_impl tp_texture_impl_obj = {
#ifndef TP_NATIVE_PRODUCTION
	.update_from_buffer = texture_update_from_buffer,
#endif
	.read_pixels = texture_read_pixels,
	.preferred_read_format = texture_preferred_read_format,
	.destroy = texture_handle_destroy,
};

static bool format_has_alpha(uint32_t drm_format) {
	const struct tp_gl_format *fmt = tp_format_from_drm(drm_format);
	/* Wlroots parity: alpha comes from the DRM format's opaque
	 * list, and every opaque format is in the GL table above, so
	 * formats outside the table (video planes on the external
	 * shader path) report alpha rather than forcing opaque. */
	return fmt ? fmt->has_alpha : true;
}

/* Point the buffer's GL texture at its EGLImage. Caller holds current. */
static bool buffer_target_image(struct tp_egl_renderer *renderer,
		struct tp_egl_buffer *buffer, GLenum target) {
	if (!renderer->glEGLImageTargetTexture2DOES) {
		return false;
	}
	bool fresh = buffer->tex == 0;
	if (fresh) {
		glGenTextures(1, &buffer->tex);
	}
	bool invalid = fresh || !buffer->external_only;
	if (!invalid) {
		/* Cached external image: nothing to re-point. Clear (do
		 * not test) any stale error from unrelated earlier GL
		 * work, or a valid texture would fail spuriously. */
		glGetError();
		return true;
	}
	glGetError();
	glBindTexture(target, buffer->tex);
	glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	renderer->glEGLImageTargetTexture2DOES(target, buffer->image);
	glBindTexture(target, 0);
	if (glGetError() != GL_NO_ERROR) {
		if (fresh) {
			glDeleteTextures(1, &buffer->tex);
			buffer->tex = 0;
		}
		return false;
	}
	return true;
}

static struct tp_hw_texture *texture_from_dmabuf_cached(
		struct tp_egl_renderer *renderer, struct tp_egl_buffer *buffer) {
	struct tp_egl_texture *texture = buffer->cached_texture;
	bool created = false;
	if (!texture) {
		struct tp_buffer view;
		if (!tp_buffer_resolve(buffer->buffer, &view) || !view.has_dmabuf) {
			return NULL;
		}
		texture = texture_create(renderer, (uint32_t)view.dmabuf.width,
			(uint32_t)view.dmabuf.height);
		if (!texture) {
			return NULL;
		}
		texture->dmabuf_borrowed = true;
		texture->buffer = buffer;
		texture->target = buffer->external_only ?
			GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D;
		texture->drm_format = DRM_FORMAT_INVALID;
		texture->has_alpha = format_has_alpha(view.dmabuf.format);
		buffer->cached_texture = texture;
		created = true;
	} else {
		texture->refcount++;
	}
	/* Fast path: cached external-only texture is already bound to its
	 * EGLImage — skip the eglMakeCurrent/restore roundtrip. */
	if (!(buffer->tex != 0 && buffer->external_only)) {
		struct tp_saved_ctx prev;
		bool ok = false;
		if (tp_egl_make_current(renderer->egl, &prev)) {
			ok = buffer_target_image(renderer, buffer, texture->target);
			tp_egl_restore_context(&prev);
		}
		if (!ok) {
			if (created) {
				buffer->cached_texture = NULL;
				tp_list_remove(&texture->link);
				free(texture);
			} else {
				texture->refcount--;
			}
			return NULL;
		}
	}
	texture->tex = buffer->tex;
	tp_hw_buffer_lock(buffer->buffer);
	return &texture->tp_hw_texture;
}

static struct tp_hw_texture *texture_from_data_cached(
		struct tp_egl_renderer *renderer, struct tp_egl_buffer *buffer) {
	struct tp_egl_texture *texture = buffer->cached_texture;
	if (!texture) {
		texture = texture_create(renderer, (uint32_t)buffer->buffer->width,
			(uint32_t)buffer->buffer->height);
		if (!texture) {
			return NULL;
		}
		texture->buffer = buffer;
		texture->target = GL_TEXTURE_2D;
		texture->drm_format = buffer->data_ptr_format;
		texture->has_alpha = format_has_alpha(buffer->data_ptr_format);
		const struct tp_gl_format *fmt =
			tp_format_from_drm(buffer->data_ptr_format);
		if (!fmt || !tp_format_supported(renderer, fmt)) {
			tp_list_remove(&texture->link);
			free(texture);
			return NULL;
		}
		void *data = NULL;
		uint32_t format = 0;
		size_t stride = 0;
		if (!tp_hw_buffer_begin_data_ptr_access(buffer->buffer,
				TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &format, &stride)) {
			tp_list_remove(&texture->link);
			free(texture);
			return NULL;
		}
		bool ok = false;
		if (format == texture->drm_format &&
				tp_format_check_stride(fmt, stride, buffer->buffer->width) &&
				stride % (size_t)fmt->bpp == 0 &&
				stride / (size_t)fmt->bpp <= (size_t)INT32_MAX) {
			struct tp_saved_ctx prev;
			if (tp_egl_make_current(renderer->egl, &prev)) {
				glGetError();
				glGenTextures(1, &texture->tex);
				glBindTexture(GL_TEXTURE_2D, texture->tex);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
					GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
					GL_CLAMP_TO_EDGE);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
				glPixelStorei(GL_UNPACK_ROW_LENGTH_EXT,
					(GLint)(stride / (size_t)fmt->bpp));
				GLint internal = fmt->gl_internalformat ?
					fmt->gl_internalformat : fmt->gl_format;
				glTexImage2D(GL_TEXTURE_2D, 0, internal,
					texture->tp_hw_texture.width,
					texture->tp_hw_texture.height, 0, fmt->gl_format,
					fmt->gl_type, data);
				glPixelStorei(GL_UNPACK_ROW_LENGTH_EXT, 0);
				glBindTexture(GL_TEXTURE_2D, 0);
				ok = glGetError() == GL_NO_ERROR;
				if (!ok) {
					glDeleteTextures(1, &texture->tex);
					texture->tex = 0;
				}
				tp_egl_restore_context(&prev);
			}
		}
		tp_hw_buffer_end_data_ptr_access(buffer->buffer);
		if (!ok) {
			tp_list_remove(&texture->link);
			free(texture);
			return NULL;
		}
		buffer->cached_texture = texture;
		return &texture->tp_hw_texture;
	}
	texture->refcount++;
	/* Refresh contents: hits re-upload so a reused buffer never
	 * paints stale pixels. */
	if (!upload_damage(texture, buffer->buffer, (struct tp_render_clip){0})) {
		texture->refcount--;
		return NULL;
	}
	return &texture->tp_hw_texture;
}

struct tp_hw_texture *tp_texture_from_buffer_impl(
		struct tp_hw_renderer *tp_hw_renderer, struct tp_hw_buffer *buffer) {
	struct tp_egl_renderer *renderer = tp_get_renderer(tp_hw_renderer);
	if (!renderer || !buffer) {
		return NULL;
	}
	struct tp_egl_buffer *tb = tp_buffer_get_or_create(renderer, buffer);
	if (!tb) {
		return NULL;
	}
	if (!tb->is_data_ptr) {
		return texture_from_dmabuf_cached(renderer, tb);
	}
	return texture_from_data_cached(renderer, tb);
}
