/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_RENDERER_H
#define TAM_PANE_RENDERER_H

#include <stdbool.h>

struct wlr_backend;
struct wlr_renderer;

/* Injectable renderer-construction seam for hardware-free unit tests. */
struct tp_egl_ops {
	int (*get_drm_fd)(void *ctx, struct wlr_backend *backend);
	struct wlr_renderer *(*gles2_create_with_drm_fd)(void *ctx, int drm_fd);
	struct wlr_renderer *(*autocreate)(void *ctx,
		struct wlr_backend *backend);
};

/* Validate TAM_PANE_RENDERER (unset/""/"wlr" -> wlr default; "tam" ->
 * explicit Mesa GLES2 selection). Returns false and logs on unknown values. */
bool tp_renderer_env_valid(bool *out_use_tam);

/* Create a renderer: TAM_PANE_RENDERER=wlr (default) uses
 * wlr_renderer_autocreate; "tam" selects Mesa GLES2 explicitly from the
 * backend DRM fd, falling back to wlr_renderer_autocreate only for
 * non-DRM (headless/nested test) backends until they are replaced.
 * Returns NULL on error. */
struct wlr_renderer *tp_renderer_create(struct wlr_backend *backend);

/* Injectable-ops variant for deterministic unit testing without GPU hardware. */
struct wlr_renderer *tp_renderer_create_with_ops(struct wlr_backend *backend,
	const struct tp_egl_ops *ops, void *ops_ctx);

#endif
