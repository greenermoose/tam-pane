/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_RENDERER_H
#define TAM_PANE_RENDERER_H

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdbool.h>

struct tp_hw_backend;
struct tp_hw_buffer;
struct tp_hw_renderer;
struct tp_hw_texture;

/* Injectable renderer-construction seam for hardware-free unit tests. */
struct tp_egl_ops {
	int (*get_drm_fd)(void *ctx, struct tp_hw_backend *backend);
	/* Direct Mesa EGL/GLES2 renderer (src/backend/egl_*.c). */
	struct tp_hw_renderer *(*egl_create_with_drm_fd)(void *ctx, int drm_fd);
};

/* Validate TAM_PANE_RENDERER (unset/empty/"tam-egl" only; rejects
 * retired "tam" (0.7.54) and "wlr" (0.7.8) and unknown values with a
 * diagnostic). */
bool tp_renderer_env_valid(bool *out_use_tam);

/* True when TAM_PANE_RENDERER selects the direct EGL renderer:
 * "tam-egl", unset, or empty (default since 0.7.52). */
bool tp_renderer_env_use_egl(void);

/* Create the direct Mesa EGL/GLES2 renderer from the backend DRM fd
 * (surfaceless when there is none). Returns NULL on error. */
struct tp_hw_renderer *tp_renderer_create(struct tp_hw_backend *backend);

/* Injectable-ops variant for deterministic unit testing without GPU hardware. */
struct tp_hw_renderer *tp_renderer_create_with_ops(struct tp_hw_backend *backend,
	const struct tp_egl_ops *ops, void *ops_ctx);

/* ---- Renderer/texture accessors (our renderer only since 0.7.54) ---- */

/* True for the direct EGL renderer from src/backend/egl_*.c. */
bool tp_renderer_is_ours(struct tp_hw_renderer *renderer);

/* True for our direct EGL renderer (visuals gate). */
bool tp_renderer_is_gl2(struct tp_hw_renderer *renderer);

/* Whether the last draw went straight to a DMA-BUF framebuffer. */
bool tp_renderer_direct_target(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer);

/* True for textures from our renderer. */
bool tp_texture_is_gl2(struct tp_hw_texture *texture);

/* EGL display/context behind a GL renderer; EGL_NO_DISPLAY /
 * EGL_NO_CONTEXT when the renderer has none. */
EGLDisplay tp_renderer_egl_display(struct tp_hw_renderer *renderer);
EGLContext tp_renderer_egl_context(struct tp_hw_renderer *renderer);

/* GL extension check on our renderer. False otherwise. */
bool tp_renderer_check_ext(struct tp_hw_renderer *renderer, const char *ext);

/* Texture attribs (target, GL texture, has_alpha) on our textures.
 * Returns false for other textures. */
bool tp_texture_get_attribs(struct tp_hw_texture *texture, GLenum *target,
	GLuint *tex, bool *has_alpha);

/* Framebuffer object for a render-target buffer on our renderer,
 * or 0 when unavailable. */
GLuint tp_renderer_get_buffer_fbo(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer);

/* Flush a data-pointer (SHM) render target's pixels back to the buffer
 * after direct-GL draws into its FBO (visuals.c). DMABUF targets and
 * foreign renderers need nothing and succeed trivially. False when the
 * readback submit fails. */
bool tp_renderer_readback_buffer(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer);

/* Direct Mesa EGL/GLES2 renderer construction (src/backend/egl_renderer.c).
 * drm_fd may be -1, selecting a surfaceless display for tests. */
struct tp_hw_renderer *tp_egl_renderer_create(int drm_fd);

struct tp_region;
bool tp_egl_texture_upload(struct tp_hw_texture *texture, struct tp_hw_buffer *buffer,
	const struct tp_region *damage);
struct tp_egl_render_pass;
/* A successful begin holds buffer until submit, which consumes the pass. */
struct tp_egl_render_pass *tp_egl_begin_pass(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer);
bool tp_egl_submit_pass(struct tp_egl_render_pass *pass);

struct tp_hw_render_rect_options;
struct tp_hw_render_texture_options;

/* Native clips for the compositor's own EGL passes. The wlroots option
 * fields supply the draw parameters. Their ABI clip field is unused here. */
void tp_egl_add_rect(struct tp_egl_render_pass *pass,
	const struct tp_hw_render_rect_options *options, const struct tp_region *clip);
void tp_egl_add_texture(struct tp_egl_render_pass *pass,
	const struct tp_hw_render_texture_options *options, const struct tp_region *clip);

#endif
