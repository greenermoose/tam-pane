/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Renderer selection (P6 0.7.54): the direct Mesa EGL/GLES2 renderer
 * from src/backend/egl_*.c is unconditional. "tam" (the explicit
 * wlroots GLES2 fallback) was retired here; "wlr" was retired in
 * 0.7.8. This file keeps its name for the ops seam the unit tests
 * drive; it no longer constructs any wlroots renderer. */
#include "tam-pane/renderer.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend.h>
#include <wlr/render/wlr_renderer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* ---- Production ops wrapping the backend DRM fd lookup ---- */

static int prod_get_drm_fd(void *ctx, struct tp_hw_backend *backend) {
	(void)ctx;
	if (!backend)
		return -1;
	return tp_hw_backend_get_drm_fd(backend);
}

static struct tp_hw_renderer *prod_egl_create_with_drm_fd(void *ctx,
	int drm_fd) {
	(void)ctx;
	return tp_egl_renderer_create(drm_fd);
}

static const struct tp_egl_ops tp_egl_prod_ops = {
	.get_drm_fd = prod_get_drm_fd,
	.egl_create_with_drm_fd = prod_egl_create_with_drm_fd,
};

/* ---- Env validation and compositor entry point ---- */

bool tp_renderer_env_use_egl(void) {
	const char *choice = getenv("TAM_PANE_RENDERER");
	/* Unset or empty selects the direct renderer (0.7.52 default
	 * flip; unconditional since 0.7.54). */
	if (!choice || !*choice || strcmp(choice, "tam-egl") == 0)
		return true;
	return false;
}

bool tp_renderer_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_RENDERER");
	if (!choice || !*choice || strcmp(choice, "tam-egl") == 0)
		return true;
	if (strcmp(choice, "tam") == 0) {
		tam_log_error("TAM_PANE_RENDERER=tam was retired in P6 0.7.54; "
			"tam-pane uses its direct Mesa EGL/GLES2 renderer");
		return false;
	}
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_RENDERER=wlr was retired in P6 0.7.8; "
			"tam-pane uses its direct Mesa EGL/GLES2 renderer");
		return false;
	}
	tam_log_error("unknown TAM_PANE_RENDERER='%s' (expected 'tam-egl')",
		choice);
	return false;
}

struct tp_hw_renderer *tp_renderer_create_with_ops(struct tp_hw_backend *backend,
	const struct tp_egl_ops *ops, void *ops_ctx) {
	if (!backend || !ops || !ops->get_drm_fd ||
			!ops->egl_create_with_drm_fd)
		return NULL;
	if (!tp_renderer_env_valid(NULL))
		return NULL;
	int drm_fd = ops->get_drm_fd(ops_ctx, backend);
	struct tp_hw_renderer *r = ops->egl_create_with_drm_fd(ops_ctx, drm_fd);
	if (!r) {
		tam_log_error("tam egl renderer: failed on DRM fd %d", drm_fd);
		return NULL;
	}
	tam_log_info("renderer: tam egl (direct Mesa EGL/GLES2)");
	return r;
}

struct tp_hw_renderer *tp_renderer_create(struct tp_hw_backend *backend) {
	return tp_renderer_create_with_ops(backend, &tp_egl_prod_ops, NULL);
}
