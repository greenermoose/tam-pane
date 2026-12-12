/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Render pass for the direct renderer (P6 0.7.51): immediate-mode
 * rect/texture draws between begin and submit, mirroring wlroots
 * render/gles2/pass.c (MIT) with our own matrix helpers and a
 * heap-side vertex batch (32 quads) instead of a 4 KiB stack array.
 * Data-pointer targets are rendered into a GL texture and read
 * back into the buffer on submit. See arch/renderer.md.
 */
#include "egl_internal.h"

#include "region_wlr.h"
#include "tam-pane/renderer.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-protocol.h>
#include <wlr/util/box.h>
#else
#include "tam-pane/platform/native.h"
#endif

#define TP_MAX_QUADS 32

struct tp_egl_render_pass {
#ifndef TP_NATIVE_PRODUCTION
	struct tp_hw_render_pass base;
#endif
	struct tp_egl_buffer *buffer;
	float projection[9];
	struct tp_saved_ctx prev_ctx;
	GLuint active_program;
	int blend_state; /* -1 unknown, 0 disabled, 1 enabled */
	GLenum active_target;
	GLuint active_tex;
	bool logged_foreign;
	bool logged_timeline;
	bool invalid;
	float verts[TP_MAX_QUADS * 6 * 2];
};

/* ---- 3x3 matrices (wlroots util/matrix.c shapes, rewritten) ---- */

static void mat_identity(float mat[9]) {
	static const float identity[9] = {
		1.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f,
		0.0f, 0.0f, 1.0f,
	};
	memcpy(mat, identity, sizeof(identity));
}

static void mat_multiply(float mat[9], const float a[9], const float b[9]) {
	float product[9];
	product[0] = a[0] * b[0] + a[1] * b[3] + a[2] * b[6];
	product[1] = a[0] * b[1] + a[1] * b[4] + a[2] * b[7];
	product[2] = a[0] * b[2] + a[1] * b[5] + a[2] * b[8];
	product[3] = a[3] * b[0] + a[4] * b[3] + a[5] * b[6];
	product[4] = a[3] * b[1] + a[4] * b[4] + a[5] * b[7];
	product[5] = a[3] * b[2] + a[4] * b[5] + a[5] * b[8];
	product[6] = a[6] * b[0] + a[7] * b[3] + a[8] * b[6];
	product[7] = a[6] * b[1] + a[7] * b[4] + a[8] * b[7];
	product[8] = a[6] * b[2] + a[7] * b[5] + a[8] * b[8];
	memcpy(mat, product, sizeof(product));
}

static void mat_translate(float mat[9], float x, float y) {
	float translate[9] = {
		1.0f, 0.0f, x,
		0.0f, 1.0f, y,
		0.0f, 0.0f, 1.0f,
	};
	mat_multiply(mat, mat, translate);
}

static void mat_scale(float mat[9], float x, float y) {
	float scale[9] = {
		x, 0.0f, 0.0f,
		0.0f, y, 0.0f,
		0.0f, 0.0f, 1.0f,
	};
	mat_multiply(mat, mat, scale);
}

static const float tp_transforms[][9] = {
	[WL_OUTPUT_TRANSFORM_NORMAL] = {
		1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_90] = {
		0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_180] = {
		-1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_270] = {
		0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_FLIPPED] = {
		-1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_FLIPPED_90] = {
		0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_FLIPPED_180] = {
		1.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f},
	[WL_OUTPUT_TRANSFORM_FLIPPED_270] = {
		0.0f, -1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f},
};

static void mat_transform(float mat[9], enum tp_hw_output_transform transform) {
	mat_multiply(mat, mat, tp_transforms[transform]);
}

static void mat_projection(float mat[9], int width, int height) {
	memset(mat, 0, sizeof(float) * 9);
	mat[0] = 2.0f / (float)width;
	mat[4] = 2.0f / (float)height;
	mat[2] = -1.0f;
	mat[5] = -1.0f;
	mat[8] = 1.0f;
}

static enum tp_hw_output_transform transform_invert(
		enum tp_hw_output_transform transform) {
	if ((transform & WL_OUTPUT_TRANSFORM_90) &&
			!(transform & WL_OUTPUT_TRANSFORM_FLIPPED)) {
		transform ^= WL_OUTPUT_TRANSFORM_180;
	}
	return transform;
}

static void set_proj_matrix(GLint loc, const float proj[9],
		const struct tp_hw_box *box) {
	/* Closed form of proj * translate(x, y) * scale(w, h) since proj is
	 * diagonal + translation (4 muls, 2 adds vs 81 muls, 54 adds). */
	float gl_matrix[9] = {
		proj[0] * (float)box->width, 0.0f, proj[0] * (float)box->x + proj[2],
		0.0f, proj[4] * (float)box->height, proj[4] * (float)box->y + proj[5],
		0.0f, 0.0f, 1.0f,
	};
	glUniformMatrix3fv(loc, 1, GL_FALSE, gl_matrix);
}

static void set_tex_matrix(GLint loc, enum tp_hw_output_transform transform,
		const struct tp_hw_fbox *box) {
	float tex_matrix[9];
	mat_identity(tex_matrix);
	mat_translate(tex_matrix, (float)box->x, (float)box->y);
	mat_scale(tex_matrix, (float)box->width, (float)box->height);
	mat_translate(tex_matrix, 0.5f, 0.5f);
	if (transform & WL_OUTPUT_TRANSFORM_90) {
		mat_transform(tex_matrix, transform_invert(transform));
	} else {
		mat_transform(tex_matrix, transform);
	}
	mat_translate(tex_matrix, -0.5f, -0.5f);
	glUniformMatrix3fv(loc, 1, GL_FALSE, tex_matrix);
}

static void setup_blending(struct tp_egl_render_pass *pass,
		enum tp_hw_render_blend_mode mode) {
	int want = (mode == TP_HW_RENDER_BLEND_MODE_PREMULTIPLIED) ? 1 : 0;
	if (pass->blend_state == want)
		return;
	pass->blend_state = want;
	if (want) {
		glEnable(GL_BLEND);
	} else {
		glDisable(GL_BLEND);
	}
}

static void use_program_cached(struct tp_egl_render_pass *pass,
		GLuint program) {
	if (pass->active_program == program)
		return;
	pass->active_program = program;
	glUseProgram(program);
}

static void bind_texture_cached(struct tp_egl_render_pass *pass,
		GLenum target, GLuint tex) {
	if (pass->active_target == target && pass->active_tex == tex)
		return;
	pass->active_target = target;
	pass->active_tex = tex;
	glBindTexture(target, tex);
}

static void render_clipped(struct tp_egl_render_pass *pass,
		const struct tp_hw_box *box, struct tp_render_clip clip, GLint attrib) {
	if (box->width <= 0 || box->height <= 0 || (clip.enabled && !clip.count))
		return;
	struct tp_region draw;
	tp_region_init_rect(&draw, box->x, box->y, box->width, box->height);
	if (tp_region_empty(&draw))
		return;
	struct tp_box32 bounds = *tp_region_extents(&draw);
	struct tp_box32 first = clip.enabled ? tp_render_clip_box(clip, 0) : bounds;
	struct tp_egl_renderer *renderer = pass->buffer->renderer;
	if ((!clip.enabled || (clip.count == 1 && first.x1 <= bounds.x1 &&
			first.y1 <= bounds.y1 && first.x2 >= bounds.x2 && first.y2 >= bounds.y2)) &&
			renderer->unit_quad_vbo) {
		glBindBuffer(GL_ARRAY_BUFFER, renderer->unit_quad_vbo);
		glEnableVertexAttribArray((GLuint)attrib);
		glVertexAttribPointer((GLuint)attrib, 2, GL_FLOAT, GL_FALSE, 0, NULL);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glDisableVertexAttribArray((GLuint)attrib);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
		return;
	}

	float inv_w = 1.0f / (float)box->width;
	float inv_h = 1.0f / (float)box->height;
	glEnableVertexAttribArray((GLuint)attrib);
	size_t count = clip.enabled ? clip.count : 1;
	size_t used = 0;
	for (size_t i = 0; i < count; i++) {
		struct tp_box32 rect = clip.enabled ? tp_render_clip_box(clip, i) : bounds;
		if (tp_clip_box(&rect, bounds)) {
			float x1 = (float)(rect.x1 - box->x) * inv_w;
			float y1 = (float)(rect.y1 - box->y) * inv_h;
			float x2 = (float)(rect.x2 - box->x) * inv_w;
			float y2 = (float)(rect.y2 - box->y) * inv_h;
			const float verts[] = {x1, y1, x2, y1, x1, y2, x2, y1, x2, y2, x1, y2};
			memcpy(pass->verts + used * 12, verts, sizeof(verts));
			used++;
		}
		if (used && (used == TP_MAX_QUADS || i + 1 == count)) {
			glVertexAttribPointer((GLuint)attrib, 2, GL_FLOAT, GL_FALSE, 0, pass->verts);
			glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(used * 6));
			used = 0;
		}
	}
	glDisableVertexAttribArray((GLuint)attrib);
}

#ifndef TP_NATIVE_PRODUCTION
static const struct wlr_render_pass_impl tp_pass_impl;

static struct tp_egl_render_pass *get_pass(struct tp_hw_render_pass *wlr_pass) {
	if (!wlr_pass || wlr_pass->impl != &tp_pass_impl) {
		return NULL;
	}
	return tp_container_of(wlr_pass, (struct tp_egl_render_pass *)NULL, base);
}
#endif

static void add_texture(struct tp_egl_render_pass *pass,
		const struct tp_hw_render_texture_options *options, struct tp_render_clip clip) {
	if (!pass || !options->texture) {
		return;
	}
	struct tp_egl_texture *texture = tp_get_texture(options->texture);
	struct tp_egl_renderer *renderer = pass->buffer->renderer;
	if (!texture || texture->tex == 0) {
		if (!texture && !pass->logged_foreign) {
			pass->logged_foreign = true;
			tam_log_warn("tam egl: foreign texture skipped in pass");
		}
		return;
	}
#ifndef TP_NATIVE_PRODUCTION
	if (options->wait_timeline && !pass->logged_timeline) {
		pass->logged_timeline = true;
		tam_log_debug("tam egl: wait timeline ignored (no syncobj)");
	}
#endif
	const struct tp_egl_tex_shader *shader = NULL;
	switch (texture->target) {
	case GL_TEXTURE_2D:
		shader = texture->has_alpha ? &renderer->shaders.tex_rgba :
			&renderer->shaders.tex_rgbx;
		break;
	case GL_TEXTURE_EXTERNAL_OES:
		if (!renderer->shaders.tex_ext.program) {
			return;
		}
		shader = &renderer->shaders.tex_ext;
		break;
	default:
		return;
	}
	struct tp_hw_box dst_box;
	struct tp_hw_fbox src_fbox;
	tp_hw_render_texture_options_get_src_box(options, &src_fbox);
	tp_hw_render_texture_options_get_dst_box(options, &dst_box);
	float alpha = tp_hw_render_texture_options_get_alpha(options);
	if (options->texture->width > 0) {
		src_fbox.x /= (double)options->texture->width;
		src_fbox.width /= (double)options->texture->width;
	}
	if (options->texture->height > 0) {
		src_fbox.y /= (double)options->texture->height;
		src_fbox.height /= (double)options->texture->height;
	}
	setup_blending(pass, !texture->has_alpha && alpha == 1.0f ?
		TP_HW_RENDER_BLEND_MODE_NONE : options->blend_mode);
	use_program_cached(pass, shader->program);
	bind_texture_cached(pass, texture->target, texture->tex);
	GLenum filter = options->filter_mode == TP_HW_SCALE_FILTER_NEAREST ?
		GL_NEAREST : GL_LINEAR;
	if (texture->last_filter != filter) {
		glTexParameteri(texture->target, GL_TEXTURE_MIN_FILTER, filter);
		glTexParameteri(texture->target, GL_TEXTURE_MAG_FILTER, filter);
		texture->last_filter = filter;
	}
	glUniform1f(shader->alpha, alpha);
	set_proj_matrix(shader->proj, pass->projection, &dst_box);
	set_tex_matrix(shader->tex_proj, options->transform, &src_fbox);
	render_clipped(pass, &dst_box, clip, shader->pos_attrib);
}

static void add_rect(struct tp_egl_render_pass *pass,
		const struct tp_hw_render_rect_options *options, struct tp_render_clip clip) {
	if (!pass) {
		return;
	}
	struct tp_egl_renderer *renderer = pass->buffer->renderer;
	struct tp_hw_box box;
	tp_hw_render_rect_options_get_box(options, pass->buffer->buffer, &box);
	const struct tp_hw_render_color *color = &options->color;
	enum tp_hw_render_blend_mode blend_mode = color->a == 1.0f ?
		TP_HW_RENDER_BLEND_MODE_NONE : options->blend_mode;
	struct tp_hw_buffer *tp_hw_buffer = pass->buffer->buffer;
	if (blend_mode == TP_HW_RENDER_BLEND_MODE_NONE && !clip.enabled &&
			box.x == 0 && box.y == 0 &&
			box.width == tp_hw_buffer->width &&
			box.height == tp_hw_buffer->height) {
		glClearColor(color->r, color->g, color->b, color->a);
		glClear(GL_COLOR_BUFFER_BIT);
		return;
	}
	setup_blending(pass, blend_mode);
	use_program_cached(pass, renderer->shaders.quad.program);
	set_proj_matrix(renderer->shaders.quad.proj, pass->projection, &box);
	glUniform4f(renderer->shaders.quad.color, color->r, color->g,
		color->b, color->a);
	render_clipped(pass, &box, clip,
		renderer->shaders.quad.pos_attrib);
}

#ifndef TP_NATIVE_PRODUCTION
static void pass_add_texture(struct tp_hw_render_pass *pass,
	const struct tp_hw_render_texture_options *options) {
#ifdef TP_NATIVE_PRODUCTION
	/* wlroots reaches this bridge only to clear a buffer before modeset. */
	get_pass(pass)->invalid = true;
#else
	add_texture(get_pass(pass), options, tp_render_clip_wlr(options->clip));
#endif
}

static void pass_add_rect_options(struct tp_hw_render_pass *pass,
	const struct tp_hw_render_rect_options *options) {
#ifdef TP_NATIVE_PRODUCTION
	struct tp_egl_render_pass *egl_pass = get_pass(pass);
	if (options->clip) {
		egl_pass->invalid = true;
		return;
	}
	tp_egl_add_rect(egl_pass, options, NULL);
#else
	add_rect(get_pass(pass), options, tp_render_clip_wlr(options->clip));
#endif
}
#endif

void tp_egl_add_texture(struct tp_egl_render_pass *pass,
	const struct tp_hw_render_texture_options *options, const struct tp_region *clip) {
	add_texture(pass, options, tp_render_clip_native(clip));
}

void tp_egl_add_rect(struct tp_egl_render_pass *pass,
	const struct tp_hw_render_rect_options *options, const struct tp_region *clip) {
	add_rect(pass, options, tp_render_clip_native(clip));
}

bool tp_buffer_readback_current(struct tp_egl_buffer *tb) {
	const struct tp_gl_format *fmt = tp_format_from_drm(tb->data_ptr_format);
	if (!fmt) {
		return false;
	}
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	if (!tp_hw_buffer_begin_data_ptr_access(tb->buffer,
			TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &format, &stride)) {
		return false;
	}
	bool ok = false;
	size_t row_bytes = (size_t)tb->buffer->width * (size_t)fmt->bpp;
	if (format == tb->data_ptr_format && stride >= row_bytes) {
		glBindFramebuffer(GL_FRAMEBUFFER, tb->fbo);
		glFinish();
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glGetError();
		if (stride == row_bytes) {
			glReadPixels(0, 0, tb->buffer->width, tb->buffer->height,
				fmt->gl_format, fmt->gl_type, data);
		} else if (tb->renderer->exts.nv_pack_subimage &&
				stride % (size_t)fmt->bpp == 0 &&
				stride / (size_t)fmt->bpp <= (size_t)INT32_MAX) {
			glPixelStorei(GL_PACK_ROW_LENGTH_NV,
				(GLint)(stride / (size_t)fmt->bpp));
			glReadPixels(0, 0, tb->buffer->width, tb->buffer->height,
				fmt->gl_format, fmt->gl_type, data);
			glPixelStorei(GL_PACK_ROW_LENGTH_NV, 0);
		} else {
			for (int32_t y = 0; y < tb->buffer->height; y++) {
				glReadPixels(0, y, tb->buffer->width, 1, fmt->gl_format,
					fmt->gl_type,
					(unsigned char *)data + (size_t)y * stride);
			}
		}
		ok = glGetError() == GL_NO_ERROR;
	}
	tp_hw_buffer_end_data_ptr_access(tb->buffer);
	return ok;
}

static void capture_fence(struct tp_egl *egl, int *fd) {
	if (!egl->fence_checked) {
		egl->fence_checked = true;
		const char *exts = eglQueryString(egl->display, EGL_EXTENSIONS);
		if (exts && strstr(exts, "EGL_ANDROID_native_fence_sync")) {
			egl->create_sync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
			egl->destroy_sync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
			egl->dup_fence = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)
				eglGetProcAddress("eglDupNativeFenceFDANDROID");
		}
	}
	*fd = -1;
	if (egl->create_sync && egl->destroy_sync && egl->dup_fence) {
		const EGLint attrs[] = {EGL_NONE};
		EGLSyncKHR sync = egl->create_sync(egl->display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
		if (sync != EGL_NO_SYNC_KHR) {
			glFlush();
			*fd = egl->dup_fence(egl->display, sync);
			egl->destroy_sync(egl->display, sync);
		}
	}
	if (*fd < 0)
		glFinish();
}

static bool submit(struct tp_egl_render_pass *pass, int *fence_fd) {
	if (!pass) {
		return false;
	}
	if (pass->active_tex != 0) {
		glBindTexture(pass->active_target, 0);
	}
	if (pass->active_program != 0) {
		glUseProgram(0);
	}
	bool ok = true;
	if (pass->buffer->is_data_ptr) {
		ok = tp_buffer_readback_current(pass->buffer);
		if (!ok) {
			tam_log_error("tam egl: SHM readback on submit failed");
		}
	}
	if (fence_fd) {
		capture_fence(pass->buffer->renderer->egl, fence_fd);
		ok = glGetError() == GL_NO_ERROR && ok;
	} else
		glFlush();
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	tp_egl_restore_context(&pass->prev_ctx);
	tp_hw_buffer_unlock(pass->buffer->buffer);
	ok = ok && !pass->invalid;
	free(pass);
	return ok;
}

bool tp_egl_submit_pass(struct tp_egl_render_pass *pass) {
	return submit(pass, NULL);
}

#ifndef TP_NATIVE_PRODUCTION
static bool pass_submit(struct tp_hw_render_pass *pass) {
	return tp_egl_submit_pass(get_pass(pass));
}
#endif

bool tp_egl_capture_submit(struct tp_egl_render_pass *pass, int *fence_fd) {
	return submit(pass, fence_fd);
}

#ifndef TP_NATIVE_PRODUCTION
static const struct wlr_render_pass_impl tp_pass_impl = {
	.submit = pass_submit,
	.add_texture = pass_add_texture,
	.add_rect = pass_add_rect_options,
};
#endif

struct tp_egl_render_pass *tp_egl_begin_pass(
		struct tp_hw_renderer *tp_hw_renderer, struct tp_hw_buffer *tp_hw_buffer) {
	struct tp_egl_renderer *renderer = tp_get_renderer(tp_hw_renderer);
	if (!renderer)
		return NULL;
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(renderer->egl, &prev)) {
		return NULL;
	}
	if (renderer->glGetGraphicsResetStatusKHR) {
		GLenum status = renderer->glGetGraphicsResetStatusKHR();
		if (status != GL_NO_ERROR) {
			tam_log_warn("tam egl: GPU reset (%u)", (unsigned)status);
			tp_egl_restore_context(&prev);
			tp_signal_emit_mutable(&renderer->tp_hw_renderer.events.lost,
				NULL);
			return NULL;
		}
	}
	struct tp_egl_buffer *buffer =
		tp_buffer_get_or_create(renderer, tp_hw_buffer);
	if (!buffer) {
		tp_egl_restore_context(&prev);
		return NULL;
	}
	GLuint fbo = tp_buffer_get_fbo(buffer);
	if (!fbo) {
		tp_egl_restore_context(&prev);
		return NULL;
	}
	struct tp_egl_render_pass *pass = calloc(1, sizeof(*pass));
	if (!pass) {
		tp_egl_restore_context(&prev);
		return NULL;
	}
	tp_hw_buffer_lock(tp_hw_buffer);
	pass->buffer = buffer;
	pass->prev_ctx = prev;
	pass->blend_state = -1;
	mat_projection(pass->projection, tp_hw_buffer->width, tp_hw_buffer->height);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
	glViewport(0, 0, tp_hw_buffer->width, tp_hw_buffer->height);
	glActiveTexture(GL_TEXTURE0);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_SCISSOR_TEST);
	return pass;
}

#ifndef TP_NATIVE_PRODUCTION
struct tp_hw_render_pass *tp_egl_begin_legacy_pass(
		struct tp_hw_renderer *renderer, struct tp_hw_buffer *buffer,
		const struct tp_hw_buffer_pass_options *options) {
	struct tp_egl_render_pass *pass = tp_egl_begin_pass(renderer, buffer);
	if (!pass)
		return NULL;
	wlr_render_pass_init(&pass->base, &tp_pass_impl);
	return &pass->base;
}
#endif
