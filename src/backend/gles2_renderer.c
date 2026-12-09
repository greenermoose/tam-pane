/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Renderer selection (P6 0.7.6; direct EGL added in 0.7.51,
 * default in 0.7.52).
 *
 * unset/"tam-egl" (default): direct Mesa EGL/GLES2 renderer from
 * src/backend/egl_*.c.
 * "tam": explicit Mesa GLES2 selection through wlroots, accepted
 * as a fallback until the 0.7.54 symbol retirement.
 * "wlr" was retired in 0.7.8. */
#include "tam-pane/renderer.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/backend.h>
#include <wlr/render/gles2.h>
#include <wlr/render/wlr_renderer.h>

/* ---- Production ops wrapping wlroots constructors ---- */

static int prod_get_drm_fd(void *ctx, struct wlr_backend *backend) {
	(void)ctx;
	if (!backend)
		return -1;
	return wlr_backend_get_drm_fd(backend);
}

static struct wlr_renderer *prod_gles2_create_with_drm_fd(void *ctx,
	int drm_fd) {
	(void)ctx;
	return wlr_gles2_renderer_create_with_drm_fd(drm_fd);
}

static struct wlr_renderer *prod_autocreate(void *ctx,
	struct wlr_backend *backend) {
	(void)ctx;
	return wlr_renderer_autocreate(backend);
}

static struct wlr_renderer *prod_egl_create_with_drm_fd(void *ctx,
	int drm_fd) {
	(void)ctx;
	return tp_egl_renderer_create(drm_fd);
}

static const struct tp_egl_ops tp_egl_prod_ops = {
	.get_drm_fd = prod_get_drm_fd,
	.gles2_create_with_drm_fd = prod_gles2_create_with_drm_fd,
	.autocreate = prod_autocreate,
	.egl_create_with_drm_fd = prod_egl_create_with_drm_fd,
};

/* ---- Env validation and compositor entry point ---- */

bool tp_renderer_env_use_egl(void) {
	const char *choice = getenv("TAM_PANE_RENDERER");
	/* Unset or empty selects the direct renderer (0.7.52 default
	 * flip after bosgame hardware acceptance). */
	if (!choice || !*choice || strcmp(choice, "tam-egl") == 0)
		return true;
	return false;
}

bool tp_renderer_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_RENDERER");
	if (!choice || !*choice || strcmp(choice, "tam") == 0 ||
			strcmp(choice, "tam-egl") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_RENDERER=wlr was retired in P6 0.7.8; "
			"tam-pane uses explicit Mesa GLES2 renderer selection");
		return false;
	}
	tam_log_error("unknown TAM_PANE_RENDERER='%s' (expected 'tam' or 'tam-egl')",
		choice);
	return false;
}

struct wlr_renderer *tp_renderer_create_with_ops(struct wlr_backend *backend,
	const struct tp_egl_ops *ops, void *ops_ctx) {
	if (!backend || !ops || !ops->get_drm_fd ||
		!ops->gles2_create_with_drm_fd || !ops->autocreate)
		return NULL;
	if (!tp_renderer_env_valid(NULL))
		return NULL;
	if (tp_renderer_env_use_egl()) {
		if (!ops->egl_create_with_drm_fd)
			return NULL;
		int drm_fd = ops->get_drm_fd(ops_ctx, backend);
		struct wlr_renderer *r =
			ops->egl_create_with_drm_fd(ops_ctx, drm_fd);
		if (!r) {
			tam_log_error("tam egl renderer: failed on DRM fd %d",
				drm_fd);
			return NULL;
		}
		tam_log_info("renderer: tam egl (direct Mesa EGL/GLES2)");
		return r;
	}
	int drm_fd = ops->get_drm_fd(ops_ctx, backend);
	if (drm_fd >= 0) {
		struct wlr_renderer *r =
			ops->gles2_create_with_drm_fd(ops_ctx, drm_fd);
		if (r) {
			tam_log_info("renderer: tam gles2 (explicit, drm fd)");
			return r;
		}
		tam_log_error("tam gles2 renderer: failed on DRM fd %d", drm_fd);
		return NULL;
	}
	tam_log_info("renderer: tam autocreate fallback (non-DRM backend)");
	return ops->autocreate(ops_ctx, backend);
}

struct wlr_renderer *tp_renderer_create(struct wlr_backend *backend) {
	return tp_renderer_create_with_ops(backend, &tp_egl_prod_ops, NULL);
}
