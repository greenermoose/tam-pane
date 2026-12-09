/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Direct Mesa EGL/GLES2 renderer (P6 0.7.51): wlr_renderer_impl +
 * buffer/FBO cache + tam-pane accessors for visuals and tests.
 *
 * Mirrors wlroots render/gles2/renderer.c (MIT) in structure:
 * per-buffer GL objects cached behind a wlr_addon, one EGL context
 * made current per operation with save/restore, programs linked
 * once at creation. See arch/renderer.md and UPSTREAM.md.
 */
#include "egl_internal.h"

#include "tam-pane/buffer.h"
#include "tam-pane/renderer.h"

#include <drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <unistd.h>
#include <wlr/render/pass.h>
#include <wlr/types/wlr_buffer.h>

static const char *const vert_src =
	"uniform mat3 proj;\n"
	"uniform mat3 tex_proj;\n"
	"attribute vec2 pos;\n"
	"varying vec2 v_texcoord;\n"
	"void main() {\n"
	"  vec3 pos3 = vec3(pos, 1.0);\n"
	"  gl_Position = vec4(pos3 * proj, 1.0);\n"
	"  v_texcoord = (pos3 * tex_proj).xy;\n"
	"}\n";

static const char *const quad_frag_src =
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"varying vec2 v_texcoord;\n"
	"uniform vec4 color;\n"
	"void main() { gl_FragColor = color; }\n";

static const char *const tex_rgba_frag_src =
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"varying vec2 v_texcoord;\n"
	"uniform sampler2D tex;\n"
	"uniform float alpha;\n"
	"void main() { gl_FragColor = texture2D(tex, v_texcoord) * alpha; }\n";

static const char *const tex_rgbx_frag_src =
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"varying vec2 v_texcoord;\n"
	"uniform sampler2D tex;\n"
	"uniform float alpha;\n"
	"void main() {\n"
	"  gl_FragColor = vec4(texture2D(tex, v_texcoord).rgb, 1.0) * alpha;\n"
	"}\n";

static const char *const tex_ext_frag_src =
	"#extension GL_OES_EGL_image_external : require\n"
	"#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
	"precision highp float;\n"
	"#else\n"
	"precision mediump float;\n"
	"#endif\n"
	"varying vec2 v_texcoord;\n"
	"uniform samplerExternalOES texture0;\n"
	"uniform float alpha;\n"
	"void main() { gl_FragColor = texture2D(texture0, v_texcoord) * alpha; }\n";

static bool check_gl_ext(const char *exts, const char *ext) {
	if (!exts) {
		return false;
	}
	size_t extlen = strlen(ext);
	const char *end = exts + strlen(exts);
	while (exts < end) {
		if (*exts == ' ') {
			exts++;
			continue;
		}
		size_t n = strcspn(exts, " ");
		if (n == extlen && strncmp(ext, exts, n) == 0) {
			return true;
		}
		exts += n;
	}
	return false;
}

static GLuint compile_shader(GLenum type, const GLchar *src) {
	GLuint shader = glCreateShader(type);
	glShaderSource(shader, 1, &src, NULL);
	glCompileShader(shader);
	GLint ok = GL_FALSE;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (ok == GL_FALSE) {
		char log[512];
		GLsizei len = 0;
		glGetShaderInfoLog(shader, (GLsizei)sizeof(log) - 1, &len, log);
		log[len] = '\0';
		tam_log_error("tam egl: shader compile failed: %s", log);
		glDeleteShader(shader);
		return 0;
	}
	return shader;
}

static GLuint link_program(const GLchar *vert, const GLchar *frag) {
	GLuint vs = compile_shader(GL_VERTEX_SHADER, vert);
	if (!vs) {
		return 0;
	}
	GLuint fs = compile_shader(GL_FRAGMENT_SHADER, frag);
	if (!fs) {
		glDeleteShader(vs);
		return 0;
	}
	GLuint prog = glCreateProgram();
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glBindAttribLocation(prog, 0, "pos");
	glLinkProgram(prog);
	glDetachShader(prog, vs);
	glDetachShader(prog, fs);
	glDeleteShader(vs);
	glDeleteShader(fs);
	GLint ok = GL_FALSE;
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (ok == GL_FALSE) {
		char log[512];
		GLsizei len = 0;
		glGetProgramInfoLog(prog, (GLsizei)sizeof(log) - 1, &len, log);
		log[len] = '\0';
		tam_log_error("tam egl: program link failed: %s", log);
		glDeleteProgram(prog);
		return 0;
	}
	return prog;
}

static bool load_tex_shader(struct tp_egl_tex_shader *shader,
		const GLchar *frag) {
	shader->program = link_program(vert_src, frag);
	if (!shader->program) {
		return false;
	}
	shader->proj = glGetUniformLocation(shader->program, "proj");
	shader->tex_proj = glGetUniformLocation(shader->program, "tex_proj");
	shader->tex = glGetUniformLocation(shader->program, "tex");
	if (shader->tex < 0) {
		shader->tex = glGetUniformLocation(shader->program, "texture0");
	}
	shader->alpha = glGetUniformLocation(shader->program, "alpha");
	shader->pos_attrib = glGetAttribLocation(shader->program, "pos");
	/* A pruned location (-1) would silently no-op uniforms or
	 * enable attrib array -1; fail creation instead. */
	if (shader->proj < 0 || shader->tex_proj < 0 || shader->tex < 0 ||
			shader->alpha < 0 || shader->pos_attrib < 0) {
		tam_log_error("tam egl: texture shader locations missing");
		glDeleteProgram(shader->program);
		shader->program = 0;
		return false;
	}
	glUseProgram(shader->program);
	glUniform1i(shader->tex, 0);
	glUseProgram(0);
	return true;
}

/* ---- Per-buffer GL cache ---- */

static void buffer_destroy_impl(struct tp_egl_buffer *buffer,
		bool caller_has_current) {
	struct tp_egl_renderer *renderer = buffer->renderer;
	wl_list_remove(&buffer->link);
	wlr_addon_finish(&buffer->addon);
	if (buffer->cached_texture) {
		/* For DMABUF borrowed wrappers, the GL texture dies with this
		 * buffer below; zero it so an orphaned wrapper never binds a
		 * deleted name. For owned SHM wrappers, the wrapper owns its
		 * own GL texture and must keep it until its last ref drops. */
		if (buffer->cached_texture->dmabuf_borrowed) {
			buffer->cached_texture->tex = 0;
		}
		buffer->cached_texture->buffer = NULL;
		buffer->cached_texture = NULL;
	}
	if (caller_has_current) {
		glDeleteFramebuffers(1, &buffer->fbo);
		glDeleteRenderbuffers(1, &buffer->rbo);
		glDeleteTextures(1, &buffer->tex);
	} else {
		struct tp_saved_ctx prev;
		if (tp_egl_make_current(renderer->egl, &prev)) {
			glDeleteFramebuffers(1, &buffer->fbo);
			glDeleteRenderbuffers(1, &buffer->rbo);
			glDeleteTextures(1, &buffer->tex);
			tp_egl_restore_context(&prev);
		}
	}
	if (buffer->image && buffer->image != EGL_NO_IMAGE_KHR) {
		tp_egl_destroy_image(renderer->egl, buffer->image);
	}
	free(buffer);
}

void tp_buffer_destroy(struct tp_egl_buffer *buffer) {
	buffer_destroy_impl(buffer, false);
}

static void handle_buffer_destroy(struct wlr_addon *addon) {
	struct tp_egl_buffer *buffer = wl_container_of(addon, buffer, addon);
	tp_buffer_destroy(buffer);
}

static const struct wlr_addon_interface buffer_addon_impl = {
	.name = "tp_egl_buffer",
	.destroy = handle_buffer_destroy,
};

struct tp_egl_buffer *tp_buffer_get_or_create(
		struct tp_egl_renderer *renderer, struct wlr_buffer *wlr_buffer) {
	struct wlr_addon *addon = wlr_addon_find(&wlr_buffer->addons,
		&renderer->wlr_renderer, &buffer_addon_impl);
	if (addon) {
		return wl_container_of(addon, (struct tp_egl_buffer *)NULL, addon);
	}
	struct tp_egl_buffer *buffer = calloc(1, sizeof(*buffer));
	if (!buffer) {
		tam_log_error("tam egl: allocation failed");
		return NULL;
	}
	buffer->buffer = wlr_buffer;
	buffer->renderer = renderer;
	/* Resolve once (P6 0.7.56): DMABUF attributes are immutable. */
	struct tp_buffer view;
	tp_buffer_resolve(wlr_buffer, &view);
	if (view.has_dmabuf) {
		buffer->image = tp_egl_create_image_from_dmabuf(renderer->egl,
			&view.dmabuf, &buffer->external_only);
		if (buffer->image == EGL_NO_IMAGE_KHR) {
			free(buffer);
			return NULL;
		}
		buffer->is_data_ptr = false;
	} else {
		void *data = NULL;
		uint32_t format = 0;
		size_t stride = 0;
		if (!wlr_buffer_begin_data_ptr_access(wlr_buffer,
				WLR_BUFFER_DATA_PTR_ACCESS_READ, &data, &format,
				&stride)) {
			free(buffer);
			return NULL;
		}
		wlr_buffer_end_data_ptr_access(wlr_buffer);
		buffer->is_data_ptr = true;
		buffer->data_ptr_format = format;
		buffer->data_ptr_stride = stride;
		buffer->external_only = false;
	}
	wlr_addon_init(&buffer->addon, &wlr_buffer->addons,
		&renderer->wlr_renderer, &buffer_addon_impl);
	wl_list_insert(&renderer->buffers, &buffer->link);
	return buffer;
}

/* Caller must have our EGL context current. */
GLuint tp_buffer_get_fbo(struct tp_egl_buffer *buffer) {
	if (buffer->external_only) {
		tam_log_error("tam egl: DMA-BUF format is external-only");
		return 0;
	}
	if (buffer->fbo) {
		return buffer->fbo;
	}
	struct tp_egl_renderer *renderer = buffer->renderer;
	if (!buffer->is_data_ptr) {
		if (!buffer->rbo) {
			if (!renderer->glEGLImageTargetRenderbufferStorageOES) {
				tam_log_error("tam egl: no OES_image renderbuffer");
				return 0;
			}
			glGenRenderbuffers(1, &buffer->rbo);
			glBindRenderbuffer(GL_RENDERBUFFER, buffer->rbo);
			renderer->glEGLImageTargetRenderbufferStorageOES(
				GL_RENDERBUFFER, buffer->image);
			glBindRenderbuffer(GL_RENDERBUFFER, 0);
		}
		glGenFramebuffers(1, &buffer->fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, buffer->fbo);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			GL_RENDERBUFFER, buffer->rbo);
	} else {
		const struct tp_gl_format *fmt =
			tp_format_from_drm(buffer->data_ptr_format);
		if (!fmt || !tp_format_supported(renderer, fmt)) {
			tam_log_error("tam egl: unsupported SHM target format 0x%08x",
				buffer->data_ptr_format);
			return 0;
		}
		GLint internal = fmt->gl_internalformat ?
			fmt->gl_internalformat : fmt->gl_format;
		glGenTextures(1, &buffer->tex);
		glBindTexture(GL_TEXTURE_2D, buffer->tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexImage2D(GL_TEXTURE_2D, 0, internal, buffer->buffer->width,
			buffer->buffer->height, 0, fmt->gl_format, fmt->gl_type,
			NULL);
		glBindTexture(GL_TEXTURE_2D, 0);
		glGenFramebuffers(1, &buffer->fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, buffer->fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
			GL_TEXTURE_2D, buffer->tex, 0);
	}
	GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	if (status != GL_FRAMEBUFFER_COMPLETE) {
		tam_log_error("tam egl: FBO incomplete");
		glDeleteFramebuffers(1, &buffer->fbo);
		buffer->fbo = 0;
		if (buffer->is_data_ptr && buffer->tex) {
			glDeleteTextures(1, &buffer->tex);
			buffer->tex = 0;
		}
	}
	return buffer->fbo;
}

/* ---- Renderer ops ---- */

static const struct wlr_renderer_impl tp_renderer_impl_obj;

bool tp_renderer_is_ours(struct wlr_renderer *renderer) {
	return renderer && renderer->impl == &tp_renderer_impl_obj;
}

struct tp_egl_renderer *tp_get_renderer(struct wlr_renderer *renderer) {
	if (!tp_renderer_is_ours(renderer)) {
		return NULL;
	}
	return wl_container_of(renderer, (struct tp_egl_renderer *)NULL, wlr_renderer);
}

const struct wlr_renderer_impl *tp_renderer_impl(void) {
	return &tp_renderer_impl_obj;
}

static const struct wlr_drm_format_set *tp_get_texture_formats(
		struct wlr_renderer *wlr_renderer, uint32_t buffer_caps) {
	struct tp_egl_renderer *renderer = tp_get_renderer(wlr_renderer);
	if (!renderer) {
		return NULL;
	}
	if (buffer_caps & WLR_BUFFER_CAP_DMABUF) {
		return &renderer->egl->dmabuf_texture_formats;
	} else if (buffer_caps & WLR_BUFFER_CAP_DATA_PTR) {
		return &renderer->shm_texture_formats;
	}
	return NULL;
}

static const struct wlr_drm_format_set *tp_get_render_formats(
		struct wlr_renderer *wlr_renderer) {
	struct tp_egl_renderer *renderer = tp_get_renderer(wlr_renderer);
	return renderer ? &renderer->egl->dmabuf_render_formats : NULL;
}

static int tp_get_drm_fd(struct wlr_renderer *wlr_renderer) {
	struct tp_egl_renderer *renderer = tp_get_renderer(wlr_renderer);
	if (!renderer) {
		return -1;
	}
	if (renderer->drm_fd < 0) {
		renderer->drm_fd = tp_egl_dup_drm_fd(renderer->egl);
	}
	return renderer->drm_fd;
}

static struct wlr_render_timer *tp_render_timer_create(
		struct wlr_renderer *renderer) {
	(void)renderer;
	/* No GL timer query in 0.7.51; callers handle NULL (presentation
	 * timing falls back to CPU). See arch/renderer.md. */
	return NULL;
}

static void tp_renderer_destroy(struct wlr_renderer *wlr_renderer) {
	struct tp_egl_renderer *renderer = tp_get_renderer(wlr_renderer);
	if (!renderer) {
		free(wlr_renderer);
		return;
	}
	/* One make-current for the whole teardown, as in wlroots. GL
	 * deletes run only when it succeeded; after a GPU reset a
	 * failed make-current must not delete names in a foreign
	 * context (ids can collide). The caller's previous context
	 * is restored at the end unless it was ours. */
	struct tp_saved_ctx prev;
	bool current = tp_egl_make_current(renderer->egl, &prev);
	bool restore_prev = prev.display != EGL_NO_DISPLAY &&
		prev.context != renderer->egl->context;
	struct tp_egl_texture *tex, *tex_tmp;
	wl_list_for_each_safe(tex, tex_tmp, &renderer->textures, link) {
		wl_list_remove(&tex->link);
		/* Detach from the buffer cache before freeing: the buffer
		 * teardown below dereferences cached_texture. */
		if (tex->buffer && tex->buffer->cached_texture == tex) {
			tex->buffer->cached_texture = NULL;
		}
		if (tex->dmabuf_borrowed) {
			/* The GL texture belongs to the buffer cache and is
			 * deleted with the buffer below; never delete it
			 * here (the name may already be gone). Release
			 * one buffer lock per outstanding reference, as
			 * wlroots texture destroy does per wrapper. */
			if (tex->buffer) {
				struct wlr_buffer *buf = tex->buffer->buffer;
				int refs = tex->refcount;
				tex->buffer = NULL;
				for (int i = 0; i < refs; i++) {
					wlr_buffer_unlock(buf);
				}
			}
		} else {
			/* Owned SHM texture: delete its GL objects whatever
			 * the buffer state, or they leak to context end. */
			if (current) {
				glDeleteTextures(1, &tex->tex);
				glDeleteFramebuffers(1, &tex->fbo);
			}
			tex->buffer = NULL;
		}
		free(tex);
	}
	struct tp_egl_buffer *buffer, *buffer_tmp;
	wl_list_for_each_safe(buffer, buffer_tmp, &renderer->buffers, link) {
		buffer_destroy_impl(buffer, current);
	}
	if (current) {
		if (renderer->unit_quad_vbo) {
			glDeleteBuffers(1, &renderer->unit_quad_vbo);
		}
		glDeleteProgram(renderer->shaders.quad.program);
		glDeleteProgram(renderer->shaders.tex_rgba.program);
		glDeleteProgram(renderer->shaders.tex_rgbx.program);
		glDeleteProgram(renderer->shaders.tex_ext.program);
	}
	tp_egl_unset_current(renderer->egl);
	tp_egl_destroy(renderer->egl);
	if (restore_prev) {
		tp_egl_restore_context(&prev);
	}
	wlr_drm_format_set_finish(&renderer->shm_texture_formats);
	if (renderer->drm_fd >= 0) {
		close(renderer->drm_fd);
	}
	free(renderer);
}

static struct wlr_render_pass *tp_begin_pass_trampoline(
		struct wlr_renderer *wlr_renderer, struct wlr_buffer *buffer,
		const struct wlr_buffer_pass_options *options) {
	(void)options;
	struct tp_egl_renderer *renderer = tp_get_renderer(wlr_renderer);
	if (!renderer) {
		return NULL;
	}
	return tp_begin_buffer_pass(renderer, buffer);
}

static const struct wlr_renderer_impl tp_renderer_impl_obj = {
	.destroy = tp_renderer_destroy,
	.get_texture_formats = tp_get_texture_formats,
	.get_render_formats = tp_get_render_formats,
	.get_drm_fd = tp_get_drm_fd,
	.texture_from_buffer = tp_texture_from_buffer_impl,
	.begin_buffer_pass = tp_begin_pass_trampoline,
	.render_timer_create = tp_render_timer_create,
};

/* ---- Creation ---- */

static void load_gl_proc_tolerant(void *slot, const char *name) {
	/* Byte-copy like load_proc in egl_platform.c: ISO C forbids
	 * casting between function and object pointers. */
	__eglMustCastToProperFunctionPointerType fn = eglGetProcAddress(name);
	_Static_assert(sizeof(fn) == sizeof(void *),
		"function and object pointer sizes differ");
	memcpy(slot, &fn, sizeof(fn));
}

struct wlr_renderer *tp_egl_renderer_create(int drm_fd) {
	struct tp_egl *egl = tp_egl_create_with_drm_fd(drm_fd);
	if (!egl) {
		tam_log_error("tam egl: could not initialize EGL");
		return NULL;
	}
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(egl, &prev)) {
		tp_egl_destroy(egl);
		return NULL;
	}
	const char *exts_str = (const char *)glGetString(GL_EXTENSIONS);
	if (!exts_str) {
		tam_log_error("tam egl: failed to get GL_EXTENSIONS");
		tp_egl_restore_context(&prev);
		tp_egl_destroy(egl);
		return NULL;
	}
	struct tp_egl_renderer *renderer = calloc(1, sizeof(*renderer));
	if (!renderer) {
		tp_egl_restore_context(&prev);
		tp_egl_destroy(egl);
		return NULL;
	}
	/* Advertise the data-pointer/SHM targets this renderer accepts
	 * (arch/renderer.md render-target extension), not only DMABUF:
	 * wlroots refuses outputs whose allocator and renderer caps do
	 * not intersect, which broke SHM-only nested outputs once this
	 * renderer became the default (0.7.52). */
	wlr_renderer_init(&renderer->wlr_renderer, &tp_renderer_impl_obj,
		WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_DATA_PTR |
			WLR_BUFFER_CAP_SHM);
	renderer->wlr_renderer.features.output_color_transform = false;
	renderer->wlr_renderer.features.input_color_transform = false;
	renderer->wlr_renderer.features.timeline = false;
	wl_list_init(&renderer->buffers);
	wl_list_init(&renderer->textures);
	renderer->egl = egl;
	renderer->exts_str = exts_str;
	renderer->drm_fd = -1;

	if (!egl->ext_image_dma_buf_import) {
		tam_log_error("tam egl: EGL_EXT_image_dma_buf_import missing");
		goto fail_no_gl;
	}
	if (!check_gl_ext(exts_str, "GL_EXT_texture_format_BGRA8888")) {
		tam_log_error("tam egl: BGRA8888 format not supported by GLES2");
		goto fail_no_gl;
	}
	if (!check_gl_ext(exts_str, "GL_EXT_unpack_subimage")) {
		tam_log_error("tam egl: GL_EXT_unpack_subimage not supported");
		goto fail_no_gl;
	}
	renderer->exts.ext_texture_type_2_10_10_10_rev = check_gl_ext(exts_str,
		"GL_EXT_texture_type_2_10_10_10_REV");
	renderer->exts.oes_texture_half_float_linear = check_gl_ext(exts_str,
		"GL_OES_texture_half_float_linear");
	renderer->exts.ext_texture_norm16 =
		check_gl_ext(exts_str, "GL_EXT_texture_norm16");
	renderer->exts.nv_pack_subimage =
		check_gl_ext(exts_str, "GL_NV_pack_subimage");
	bool has_oes_egl_image_ext =
		check_gl_ext(exts_str, "GL_OES_EGL_image_external");
	bool has_oes_egl_image = check_gl_ext(exts_str, "GL_OES_EGL_image");
	if (has_oes_egl_image_ext || has_oes_egl_image) {
		load_gl_proc_tolerant(&renderer->glEGLImageTargetTexture2DOES,
			"glEGLImageTargetTexture2DOES");
		if (has_oes_egl_image_ext) {
			renderer->exts.oes_egl_image_external =
				renderer->glEGLImageTargetTexture2DOES != NULL;
		}
	}
	if (has_oes_egl_image) {
		load_gl_proc_tolerant(
			&renderer->glEGLImageTargetRenderbufferStorageOES,
			"glEGLImageTargetRenderbufferStorageOES");
		renderer->exts.oes_egl_image =
			renderer->glEGLImageTargetRenderbufferStorageOES != NULL;
	}
	if (check_gl_ext(exts_str, "GL_KHR_robustness")) {
		GLint strategy = 0;
		glGetIntegerv(GL_RESET_NOTIFICATION_STRATEGY_KHR, &strategy);
		if (strategy == GL_LOSE_CONTEXT_ON_RESET_KHR) {
			load_gl_proc_tolerant(&renderer->glGetGraphicsResetStatusKHR,
				"glGetGraphicsResetStatusKHR");
		}
	}

	renderer->shaders.quad.program =
		link_program(vert_src, quad_frag_src);
	if (!renderer->shaders.quad.program) {
		goto fail_programs;
	}
	renderer->shaders.quad.proj =
		glGetUniformLocation(renderer->shaders.quad.program, "proj");
	renderer->shaders.quad.color =
		glGetUniformLocation(renderer->shaders.quad.program, "color");
	renderer->shaders.quad.pos_attrib =
		glGetAttribLocation(renderer->shaders.quad.program, "pos");
	if (renderer->shaders.quad.proj < 0 ||
			renderer->shaders.quad.color < 0 ||
			renderer->shaders.quad.pos_attrib < 0) {
		tam_log_error("tam egl: quad shader locations missing");
		goto fail_programs;
	}
	if (!load_tex_shader(&renderer->shaders.tex_rgba, tex_rgba_frag_src)) {
		goto fail_programs;
	}
	if (!load_tex_shader(&renderer->shaders.tex_rgbx, tex_rgbx_frag_src)) {
		goto fail_programs;
	}
	if (renderer->exts.oes_egl_image_external) {
		if (!load_tex_shader(&renderer->shaders.tex_ext,
				tex_ext_frag_src)) {
			goto fail_programs;
		}
	}
	tp_fill_shm_formats(renderer, &renderer->shm_texture_formats);
	/* Static 32-byte unit-quad VBO for unclipped draws (0.7.58): avoids
	 * Mesa client-side array upload buffer copies on every quad. */
	static const GLfloat unit_quad[8] = {
		0.0f, 0.0f,
		1.0f, 0.0f,
		0.0f, 1.0f,
		1.0f, 1.0f,
	};
	glGenBuffers(1, &renderer->unit_quad_vbo);
	if (renderer->unit_quad_vbo) {
		glBindBuffer(GL_ARRAY_BUFFER, renderer->unit_quad_vbo);
		glBufferData(GL_ARRAY_BUFFER, sizeof(unit_quad), unit_quad,
			GL_STATIC_DRAW);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
	}
	const char *gl_rend = (const char *)glGetString(GL_RENDERER);
	tam_log_info("tam egl: GLES2 renderer (%s)",
		gl_rend ? gl_rend : "unknown");
	tp_egl_restore_context(&prev);
	return &renderer->wlr_renderer;

fail_programs:
	glDeleteProgram(renderer->shaders.quad.program);
	glDeleteProgram(renderer->shaders.tex_rgba.program);
	glDeleteProgram(renderer->shaders.tex_rgbx.program);
	glDeleteProgram(renderer->shaders.tex_ext.program);
fail_no_gl:
	tp_egl_restore_context(&prev);
	tp_egl_destroy(egl);
	free(renderer);
	return NULL;
}

/* ---- Shared accessors (our renderer only; wlroots fallback retired in 0.7.54) ---- */

bool tp_renderer_is_gl2(struct wlr_renderer *renderer) {
	return tp_renderer_is_ours(renderer);
}

bool tp_texture_is_gl2(struct wlr_texture *texture) {
	return tp_texture_is_ours(texture);
}

EGLDisplay tp_renderer_egl_display(struct wlr_renderer *renderer) {
	if (!tp_renderer_is_ours(renderer))
		return EGL_NO_DISPLAY;
	struct tp_egl_renderer *r = tp_get_renderer(renderer);
	return r ? r->egl->display : EGL_NO_DISPLAY;
}

EGLContext tp_renderer_egl_context(struct wlr_renderer *renderer) {
	if (!tp_renderer_is_ours(renderer))
		return EGL_NO_CONTEXT;
	struct tp_egl_renderer *r = tp_get_renderer(renderer);
	return r ? r->egl->context : EGL_NO_CONTEXT;
}

bool tp_renderer_check_ext(struct wlr_renderer *renderer, const char *ext) {
	if (!tp_renderer_is_ours(renderer))
		return false;
	struct tp_egl_renderer *r = tp_get_renderer(renderer);
	return r && check_gl_ext(r->exts_str, ext);
}

bool tp_texture_get_attribs(struct wlr_texture *texture, GLenum *target,
		GLuint *tex, bool *has_alpha) {
	if (!tp_texture_is_ours(texture))
		return false;
	struct tp_egl_texture *t = tp_get_texture(texture);
	if (!t)
		return false;
	/* A borrowed texture whose buffer died had its GL id
	 * deleted and zeroed; never report it. */
	if (t->dmabuf_borrowed && t->tex == 0)
		return false;
	if (target)
		*target = t->target;
	if (tex)
		*tex = t->tex;
	if (has_alpha)
		*has_alpha = t->has_alpha;
	return true;
}

GLuint tp_renderer_get_buffer_fbo(struct wlr_renderer *renderer,
		struct wlr_buffer *buffer) {
	if (!renderer || !buffer || !tp_renderer_is_ours(renderer))
		return 0;
	struct tp_egl_renderer *r = tp_get_renderer(renderer);
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(r->egl, &prev))
		return 0;
	struct tp_egl_buffer *tb = tp_buffer_get_or_create(r, buffer);
	GLuint fbo = tb ? tp_buffer_get_fbo(tb) : 0;
	tp_egl_restore_context(&prev);
	return fbo;
}


bool tp_renderer_readback_buffer(struct wlr_renderer *renderer,
		struct wlr_buffer *buffer) {
	if (!renderer || !buffer || !tp_renderer_is_ours(renderer)) {
		return true;
	}
	struct tp_egl_renderer *r = tp_get_renderer(renderer);
	struct tp_saved_ctx prev;
	if (!tp_egl_make_current(r->egl, &prev)) {
		return false;
	}
	struct tp_egl_buffer *tb = tp_buffer_get_or_create(r, buffer);
	bool ok = true;
	if (!tb) {
		ok = false;
	} else if (tb->is_data_ptr && tb->fbo != 0) {
		ok = tp_buffer_readback_current(tb);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
	}
	tp_egl_restore_context(&prev);
	return ok;
}
