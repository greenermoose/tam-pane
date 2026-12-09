/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_RENDERER_H
#define TAM_PANE_RENDERER_H

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <stdbool.h>

struct wlr_backend;
struct wlr_buffer;
struct wlr_renderer;
struct wlr_texture;

/* Injectable renderer-construction seam for hardware-free unit tests. */
struct tp_egl_ops {
	int (*get_drm_fd)(void *ctx, struct wlr_backend *backend);
	struct wlr_renderer *(*gles2_create_with_drm_fd)(void *ctx, int drm_fd);
	struct wlr_renderer *(*autocreate)(void *ctx,
		struct wlr_backend *backend);
	/* P6 0.7.51: direct Mesa EGL/GLES2 renderer (src/backend/egl_*.c). */
	struct wlr_renderer *(*egl_create_with_drm_fd)(void *ctx, int drm_fd);
};

/* Validate TAM_PANE_RENDERER ("tam-egl" default, "tam" fallback,
 * or unset; rejects retired "wlr" and unknown values with a
 * diagnostic). */
bool tp_renderer_env_valid(bool *out_use_tam);

/* True when TAM_PANE_RENDERER selects the direct EGL renderer:
 * "tam-egl", unset, or empty (default since 0.7.52). */
bool tp_renderer_env_use_egl(void);

/* Create a renderer: the direct Mesa EGL/GLES2 renderer from the
 * backend DRM fd (surfaceless when there is none) by default;
 * explicit wlroots GLES2 selection on DRM sessions only under
 * TAM_PANE_RENDERER=tam (fallback until 0.7.54), with
 * wlr_renderer_autocreate only for non-DRM (headless/nested test)
 * backends on that path. Returns NULL on error. */
struct wlr_renderer *tp_renderer_create(struct wlr_backend *backend);

/* Injectable-ops variant for deterministic unit testing without GPU hardware. */
struct wlr_renderer *tp_renderer_create_with_ops(struct wlr_backend *backend,
	const struct tp_egl_ops *ops, void *ops_ctx);

/* ---- Renderer/texture accessors shared by the wlroots and tam paths ---- */

/* True for the direct EGL renderer from src/backend/egl_*.c. */
bool tp_renderer_is_ours(struct wlr_renderer *renderer);

/* True for our renderer or wlroots' GLES2 renderer (visuals gate). */
bool tp_renderer_is_gl2(struct wlr_renderer *renderer);

/* True for textures from our renderer or wlroots' GLES2 renderer. */
bool tp_texture_is_gl2(struct wlr_texture *texture);

/* EGL display/context behind a GL renderer; EGL_NO_DISPLAY /
 * EGL_NO_CONTEXT when the renderer has none. */
EGLDisplay tp_renderer_egl_display(struct wlr_renderer *renderer);
EGLContext tp_renderer_egl_context(struct wlr_renderer *renderer);

/* GL extension check on either GL renderer. False otherwise. */
bool tp_renderer_check_ext(struct wlr_renderer *renderer, const char *ext);

/* Texture attribs (target, GL texture, has_alpha) on either GL texture.
 * Returns false for non-GL textures. */
bool tp_texture_get_attribs(struct wlr_texture *texture, GLenum *target,
	GLuint *tex, bool *has_alpha);

/* Framebuffer object for a render-target buffer on either GL renderer,
 * or 0 when unavailable. */
GLuint tp_renderer_get_buffer_fbo(struct wlr_renderer *renderer,
	struct wlr_buffer *buffer);

/* Flush a data-pointer (SHM) render target's pixels back to the buffer
 * after direct-GL draws into its FBO (visuals.c). DMABUF targets and
 * foreign renderers need nothing and succeed trivially. False when the
 * readback submit fails. */
bool tp_renderer_readback_buffer(struct wlr_renderer *renderer,
	struct wlr_buffer *buffer);

/* Direct Mesa EGL/GLES2 renderer construction (src/backend/egl_renderer.c).
 * drm_fd may be -1, selecting a surfaceless display for tests. */
struct wlr_renderer *tp_egl_renderer_create(int drm_fd);

#endif
