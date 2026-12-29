/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "visuals_private.h"

static const char *VERT_TEX_SRC =
	"attribute vec2 a_pos;\n"
	"attribute vec2 a_uv;\n"
	"varying vec2 v_uv;\n"
	"void main() {\n"
	"    v_uv = a_uv;\n"
	"    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
	"}\n";

static const char *VERT_POS_SRC =
	"attribute vec2 a_pos;\n"
	"void main() {\n"
	"    gl_Position = vec4(a_pos, 0.0, 1.0);\n"
	"}\n";

static const char *FRAG_TEX_2D_SRC =
	"precision mediump float;\n"
	"varying vec2 v_uv;\n"
	"uniform sampler2D u_tex;\n"
	"uniform float u_alpha;\n"
	"uniform float u_clip_enabled;\n"
	"uniform vec2 u_clip_center;\n"
	"uniform vec2 u_clip_half;\n"
	"uniform float u_clip_radius;\n"
	"float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
	"    vec2 q = abs(p) - b + vec2(r);\n"
	"    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
	"}\n"
	"void main() {\n"
	"    vec4 col = texture2D(u_tex, v_uv) * u_alpha;\n"
	"    if (u_clip_enabled > 0.5 && u_clip_radius > 0.0) {\n"
	"        float d = sdRoundedBox(gl_FragCoord.xy - u_clip_center,\n"
	"                               u_clip_half, u_clip_radius);\n"
	"        float cov = 1.0 - smoothstep(-0.5, 0.5, d);\n"
	"        if (cov <= 0.001) discard;\n"
	"        col *= cov;\n"
	"    }\n"
	"    gl_FragColor = col;\n"
	"}\n";

static const char *FRAG_TEX_EXT_SRC =
	"#extension GL_OES_EGL_image_external : require\n"
	"precision mediump float;\n"
	"varying vec2 v_uv;\n"
	"uniform samplerExternalOES u_tex;\n"
	"uniform float u_alpha;\n"
	"uniform float u_clip_enabled;\n"
	"uniform vec2 u_clip_center;\n"
	"uniform vec2 u_clip_half;\n"
	"uniform float u_clip_radius;\n"
	"float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
	"    vec2 q = abs(p) - b + vec2(r);\n"
	"    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
	"}\n"
	"void main() {\n"
	"    vec4 col = texture2D(u_tex, v_uv) * u_alpha;\n"
	"    if (u_clip_enabled > 0.5 && u_clip_radius > 0.0) {\n"
	"        float d = sdRoundedBox(gl_FragCoord.xy - u_clip_center,\n"
	"                               u_clip_half, u_clip_radius);\n"
	"        float cov = 1.0 - smoothstep(-0.5, 0.5, d);\n"
	"        if (cov <= 0.001) discard;\n"
	"        col *= cov;\n"
	"    }\n"
	"    gl_FragColor = col;\n"
	"}\n";

static const char *FRAG_RECT_SRC =
	"precision mediump float;\n"
	"uniform vec4 u_color;\n"
	"uniform float u_ring_enabled;\n"
	"uniform vec2 u_center;\n"
	"uniform vec2 u_outer_half;\n"
	"uniform float u_outer_radius;\n"
	"uniform vec2 u_inner_half;\n"
	"uniform float u_inner_radius;\n"
	"float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
	"    vec2 q = abs(p) - b + vec2(r);\n"
	"    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
	"}\n"
	"void main() {\n"
	"    if (u_ring_enabled < 0.5) {\n"
	"        gl_FragColor = u_color;\n"
	"        return;\n"
	"    }\n"
	"    vec2 p = gl_FragCoord.xy - u_center;\n"
	"    float dout = sdRoundedBox(p, u_outer_half, u_outer_radius);\n"
	"    float din = sdRoundedBox(p, u_inner_half, u_inner_radius);\n"
	"    float cov = (1.0 - smoothstep(-0.5, 0.5, dout)) *\n"
	"                smoothstep(-0.5, 0.5, din);\n"
	"    if (cov <= 0.001) discard;\n"
	"    gl_FragColor = u_color * cov;\n"
	"}\n";

static const char *FRAG_SHADOW_SRC =
	"precision mediump float;\n"
	"uniform vec4 u_color;\n"
	"uniform vec2 u_center;\n"
	"uniform vec2 u_half;\n"
	"uniform float u_radius;\n"
	"uniform float u_blur;\n"
	"float sdRoundedBox(vec2 p, vec2 b, float r) {\n"
	"    vec2 q = abs(p) - b + vec2(r);\n"
	"    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
	"}\n"
	"void main() {\n"
	"    float d = sdRoundedBox(gl_FragCoord.xy - u_center, u_half, u_radius);\n"
	"    float t = clamp(d / max(u_blur, 1.0), 0.0, 1.0);\n"
	"    float falloff = (1.0 - t) * (1.0 - t);\n"
	"    if (d < 0.0) falloff = 1.0;\n"
	"    if (falloff <= 0.001) discard;\n"
	"    gl_FragColor = u_color * falloff;\n"
	"}\n";

static const char *FRAG_BLUR_DOWN_SRC =
	"precision mediump float;\n"
	"varying vec2 v_uv;\n"
	"uniform sampler2D u_tex;\n"
	"uniform vec2 u_halfpixel;\n"
	"uniform float u_offset;\n"
	"uniform vec2 u_uv_max;\n"
	"vec4 tap(vec2 uv) {\n"
	"    return texture2D(u_tex, clamp(uv, vec2(0.0), u_uv_max));\n"
	"}\n"
	"void main() {\n"
	"    vec2 off = u_halfpixel * u_offset;\n"
	"    vec4 sum = tap(v_uv) * 4.0;\n"
	"    sum += tap(v_uv - off);\n"
	"    sum += tap(v_uv + off);\n"
	"    sum += tap(v_uv + vec2(off.x, -off.y));\n"
	"    sum += tap(v_uv - vec2(off.x, -off.y));\n"
	"    gl_FragColor = vec4((sum / 8.0).rgb, 1.0);\n"
	"}\n";

static const char *FRAG_BLUR_UP_SRC =
	"precision mediump float;\n"
	"varying vec2 v_uv;\n"
	"uniform sampler2D u_tex;\n"
	"uniform vec2 u_halfpixel;\n"
	"uniform float u_offset;\n"
	"uniform vec2 u_uv_max;\n"
	"vec4 tap(vec2 uv) {\n"
	"    return texture2D(u_tex, clamp(uv, vec2(0.0), u_uv_max));\n"
	"}\n"
	"void main() {\n"
	"    vec2 off = u_halfpixel * u_offset;\n"
	"    vec4 sum = tap(v_uv + vec2(-off.x * 2.0, 0.0));\n"
	"    sum += tap(v_uv + vec2(-off.x, off.y)) * 2.0;\n"
	"    sum += tap(v_uv + vec2(0.0, off.y * 2.0));\n"
	"    sum += tap(v_uv + vec2(off.x, off.y)) * 2.0;\n"
	"    sum += tap(v_uv + vec2(off.x * 2.0, 0.0));\n"
	"    sum += tap(v_uv + vec2(off.x, -off.y)) * 2.0;\n"
	"    sum += tap(v_uv + vec2(0.0, -off.y * 2.0));\n"
	"    sum += tap(v_uv + vec2(-off.x, -off.y)) * 2.0;\n"
	"    gl_FragColor = vec4((sum / 12.0).rgb, 1.0);\n"
	"}\n";

/* ---- EGL context helpers ---- */

bool tp_visuals_egl_enter(struct tp_server *s, struct tp_egl_saved *saved) {
	EGLDisplay dpy = tp_renderer_egl_display(s->renderer);
	EGLContext ctx = tp_renderer_egl_context(s->renderer);
	if (dpy == EGL_NO_DISPLAY || ctx == EGL_NO_CONTEXT)
		return false;

	saved->dpy = eglGetCurrentDisplay();
	saved->draw = eglGetCurrentSurface(EGL_DRAW);
	saved->read = eglGetCurrentSurface(EGL_READ);
	saved->ctx = eglGetCurrentContext();

	if (!eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx))
		return false;
	return true;
}

void tp_visuals_egl_leave(struct tp_server *s,
						  const struct tp_egl_saved *saved) {
	if (saved->dpy != EGL_NO_DISPLAY && saved->ctx != EGL_NO_CONTEXT) {
		eglMakeCurrent(saved->dpy, saved->draw, saved->read, saved->ctx);
		return;
	}
	EGLDisplay dpy = tp_renderer_egl_display(s->renderer);
	if (dpy != EGL_NO_DISPLAY)
		eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

/* ---- Shader compilation ---- */

static GLuint compile_shader(GLenum type, const char *src) {
	GLuint sh = glCreateShader(type);
	if (!sh)
		return 0;
	glShaderSource(sh, 1, &src, NULL);
	glCompileShader(sh);
	GLint ok = 0;
	glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[256] = {0};
		glGetShaderInfoLog(sh, (GLsizei)sizeof(log) - 1, NULL, log);
		tam_log_error("visuals: shader compile failed: %s", log);
		glDeleteShader(sh);
		return 0;
	}
	return sh;
}

static GLuint link_program(const char *vs_src, const char *fs_src) {
	GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
	if (!vs)
		return 0;
	GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
	if (!fs) {
		glDeleteShader(vs);
		return 0;
	}
	GLuint prog = glCreateProgram();
	if (!prog) {
		glDeleteShader(vs);
		glDeleteShader(fs);
		return 0;
	}
	glAttachShader(prog, vs);
	glAttachShader(prog, fs);
	glLinkProgram(prog);
	glDeleteShader(vs);
	glDeleteShader(fs);

	GLint ok = 0;
	glGetProgramiv(prog, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[256] = {0};
		glGetProgramInfoLog(prog, (GLsizei)sizeof(log) - 1, NULL, log);
		tam_log_error("visuals: program link failed: %s", log);
		glDeleteProgram(prog);
		return 0;
	}
	return prog;
}

static bool init_tex_prog(struct tp_tex_prog *p, const char *fs_src) {
	p->id = link_program(VERT_TEX_SRC, fs_src);
	if (!p->id)
		return false;
	p->a_pos = glGetAttribLocation(p->id, "a_pos");
	p->a_uv = glGetAttribLocation(p->id, "a_uv");
	p->u_tex = glGetUniformLocation(p->id, "u_tex");
	p->u_alpha = glGetUniformLocation(p->id, "u_alpha");
	p->u_clip_enabled = glGetUniformLocation(p->id, "u_clip_enabled");
	p->u_clip_center = glGetUniformLocation(p->id, "u_clip_center");
	p->u_clip_half = glGetUniformLocation(p->id, "u_clip_half");
	p->u_clip_radius = glGetUniformLocation(p->id, "u_clip_radius");
	return true;
}

static bool init_blur_prog(struct tp_blur_prog *p, const char *fs_src) {
	p->id = link_program(VERT_TEX_SRC, fs_src);
	if (!p->id)
		return false;
	p->a_pos = glGetAttribLocation(p->id, "a_pos");
	p->a_uv = glGetAttribLocation(p->id, "a_uv");
	p->u_tex = glGetUniformLocation(p->id, "u_tex");
	p->u_halfpixel = glGetUniformLocation(p->id, "u_halfpixel");
	p->u_offset = glGetUniformLocation(p->id, "u_offset");
	p->u_uv_max = glGetUniformLocation(p->id, "u_uv_max");
	return true;
}

void tp_fx_destroy_blur_fbos(struct tp_visuals *v) {
	for (int i = 0; i < TP_BLUR_MAX_LEVELS; i++) {
		if (v->blur_fbo[i])
			glDeleteFramebuffers(1, &v->blur_fbo[i]);
		if (v->blur_tex[i])
			glDeleteTextures(1, &v->blur_tex[i]);
		v->blur_fbo[i] = 0;
		v->blur_tex[i] = 0;
		v->blur_w[i] = 0;
		v->blur_h[i] = 0;
	}
	v->blur_levels = 0;
	v->blur_fb_w = 0;
	v->blur_fb_h = 0;
}

bool tp_fx_ensure_blur_fbos(struct tp_visuals *v, int fb_w, int fb_h,
							 int passes) {
	int need = passes + 1;
	if (need < 2)
		need = 2;
	if (need > TP_BLUR_MAX_LEVELS)
		need = TP_BLUR_MAX_LEVELS;
	if (v->blur_levels >= need && v->blur_fb_w == fb_w && v->blur_fb_h == fb_h)
		return true;

	tp_fx_destroy_blur_fbos(v);

	int w = fb_w > 0 ? fb_w : 1;
	int h = fb_h > 0 ? fb_h : 1;
	for (int i = 0; i < need; i++) {
		GLuint tex = 0, fbo = 0;
		glGenTextures(1, &tex);
		glBindTexture(GL_TEXTURE_2D, tex);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA,
					 GL_UNSIGNED_BYTE, NULL);

		glGenFramebuffers(1, &fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
							   GL_TEXTURE_2D, tex, 0);
		GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		v->blur_tex[i] = tex;
		v->blur_fbo[i] = fbo;
		v->blur_w[i] = w;
		v->blur_h[i] = h;
		if (status != GL_FRAMEBUFFER_COMPLETE) {
			tam_log_warn("visuals: blur FBO level %d incomplete (0x%x)", i,
						 (unsigned)status);
			glBindTexture(GL_TEXTURE_2D, 0);
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			tp_fx_destroy_blur_fbos(v);
			return false;
		}
		w = w > 1 ? (w + 1) / 2 : 1;
		h = h > 1 ? (h + 1) / 2 : 1;
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	v->blur_levels = need;
	v->blur_fb_w = fb_w;
	v->blur_fb_h = fb_h;
	return true;
}

void tp_fx_destroy_gl_programs(struct tp_visuals *v) {
	tp_fx_destroy_blur_fbos(v);
	tp_visuals_anim_clear_gl(v);
	if (v->tex_2d.id)
		glDeleteProgram(v->tex_2d.id);
	if (v->tex_ext.id)
		glDeleteProgram(v->tex_ext.id);
	if (v->rect.id)
		glDeleteProgram(v->rect.id);
	if (v->shadow.id)
		glDeleteProgram(v->shadow.id);
	if (v->blur_down.id)
		glDeleteProgram(v->blur_down.id);
	if (v->blur_up.id)
		glDeleteProgram(v->blur_up.id);
	v->tex_2d.id = 0;
	v->tex_ext.id = 0;
	v->rect.id = 0;
	v->shadow.id = 0;
	v->blur_down.id = 0;
	v->blur_up.id = 0;
	v->gl_ready = false;
}

bool tp_visuals_ensure_gl_ready(struct tp_server *s, struct tp_visuals *v) {
	if (v->gl_ready)
		return true;
	if (v->gl_failed)
		return false;

	if (!init_tex_prog(&v->tex_2d, FRAG_TEX_2D_SRC))
		goto fail;

	v->ext_oes_supported =
		tp_renderer_check_ext(s->renderer, "GL_OES_EGL_image_external");
	if (v->ext_oes_supported) {
		if (!init_tex_prog(&v->tex_ext, FRAG_TEX_EXT_SRC))
			v->ext_oes_supported = false;
	}

	v->rect.id = link_program(VERT_POS_SRC, FRAG_RECT_SRC);
	if (!v->rect.id)
		goto fail;
	v->rect.a_pos = glGetAttribLocation(v->rect.id, "a_pos");
	v->rect.u_color = glGetUniformLocation(v->rect.id, "u_color");
	v->rect.u_ring_enabled = glGetUniformLocation(v->rect.id, "u_ring_enabled");
	v->rect.u_center = glGetUniformLocation(v->rect.id, "u_center");
	v->rect.u_outer_half = glGetUniformLocation(v->rect.id, "u_outer_half");
	v->rect.u_outer_radius = glGetUniformLocation(v->rect.id, "u_outer_radius");
	v->rect.u_inner_half = glGetUniformLocation(v->rect.id, "u_inner_half");
	v->rect.u_inner_radius = glGetUniformLocation(v->rect.id, "u_inner_radius");

	v->shadow.id = link_program(VERT_POS_SRC, FRAG_SHADOW_SRC);
	if (!v->shadow.id)
		goto fail;
	v->shadow.a_pos = glGetAttribLocation(v->shadow.id, "a_pos");
	v->shadow.u_color = glGetUniformLocation(v->shadow.id, "u_color");
	v->shadow.u_center = glGetUniformLocation(v->shadow.id, "u_center");
	v->shadow.u_half = glGetUniformLocation(v->shadow.id, "u_half");
	v->shadow.u_radius = glGetUniformLocation(v->shadow.id, "u_radius");
	v->shadow.u_blur = glGetUniformLocation(v->shadow.id, "u_blur");

	if (!init_blur_prog(&v->blur_down, FRAG_BLUR_DOWN_SRC))
		goto fail;
	if (!init_blur_prog(&v->blur_up, FRAG_BLUR_UP_SRC))
		goto fail;

	v->gl_ready = true;
	return true;

fail:
	tp_fx_destroy_gl_programs(v);
	v->gl_failed = true;
	return false;
}
