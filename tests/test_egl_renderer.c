/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/gles2_renderer.c via tp_egl_ops. */
#include "check.h"
#include "tam-pane/renderer.h"
#include <stdlib.h>
#include <string.h>
#include <wlr/backend.h>
#include <wlr/render/wlr_renderer.h>

struct fake_egl {
	int drm_fd;
	int get_calls;
	int gles2_calls;
	int last_gles2_fd;
	int autocreate_calls;
	struct wlr_backend *last_backend;
	bool fail_gles2;
};

static struct fake_egl *fake_of(void *ctx) {
	return ctx;
}

static int fake_get_drm_fd(void *ctx, struct wlr_backend *backend) {
	struct fake_egl *f = fake_of(ctx);
	f->get_calls++;
	f->last_backend = backend;
	return f->drm_fd;
}

static struct wlr_renderer *fake_gles2_create(void *ctx, int drm_fd) {
	struct fake_egl *f = fake_of(ctx);
	f->gles2_calls++;
	f->last_gles2_fd = drm_fd;
	if (f->fail_gles2)
		return NULL;
	return (struct wlr_renderer *)0x1001;
}

static struct wlr_renderer *fake_autocreate(void *ctx,
	struct wlr_backend *backend) {
	struct fake_egl *f = fake_of(ctx);
	f->autocreate_calls++;
	f->last_backend = backend;
	return (struct wlr_renderer *)0x1002;
}

static const struct tp_egl_ops fake_ops = {
	.get_drm_fd = fake_get_drm_fd,
	.gles2_create_with_drm_fd = fake_gles2_create,
	.autocreate = fake_autocreate,
};

static struct wlr_backend *fake_backend(void) {
	return (struct wlr_backend *)0x2001;
}

static void test_env_validation(void) {
	bool use_tam = true;

	unsetenv("TAM_PANE_RENDERER");
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_RENDERER", "", 1);
	use_tam = false;
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_RENDERER", "tam", 1);
	use_tam = false;
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_RENDERER", "wlr", 1);
	use_tam = true;
	CHECK(tp_renderer_env_valid(&use_tam) && !use_tam);

	setenv("TAM_PANE_RENDERER", "bogus", 1);
	use_tam = true;
	CHECK(!tp_renderer_env_valid(&use_tam));

	setenv("TAM_PANE_RENDERER", "WLR", 1);
	CHECK(!tp_renderer_env_valid(NULL));

	unsetenv("TAM_PANE_RENDERER");
}

static void test_wlr_path_uses_autocreate(void) {
	struct fake_egl f = { .drm_fd = 7 };
	struct wlr_backend *backend = fake_backend();

	setenv("TAM_PANE_RENDERER", "wlr", 1);
	struct wlr_renderer *r =
		tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1002);
	CHECK(f.autocreate_calls == 1 && f.last_backend == backend);
	CHECK(f.get_calls == 0 && f.gles2_calls == 0);

	unsetenv("TAM_PANE_RENDERER");
	memset(&f, 0, sizeof(f));
	f.drm_fd = 7;
	r = tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1001);
	CHECK(f.get_calls == 1 && f.last_backend == backend);
	CHECK(f.gles2_calls == 1 && f.last_gles2_fd == 7);
	CHECK(f.autocreate_calls == 0);

	unsetenv("TAM_PANE_RENDERER");
}

static void test_tam_path_selects_gles2_on_drm(void) {
	struct fake_egl f = { .drm_fd = 9 };
	struct wlr_backend *backend = fake_backend();

	setenv("TAM_PANE_RENDERER", "tam", 1);
	struct wlr_renderer *r =
		tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1001);
	CHECK(f.get_calls == 1 && f.last_backend == backend);
	CHECK(f.gles2_calls == 1 && f.last_gles2_fd == 9);
	CHECK(f.autocreate_calls == 0);

	unsetenv("TAM_PANE_RENDERER");
}

static void test_tam_path_falls_back_without_drm_fd(void) {
	struct fake_egl f = { .drm_fd = -1 };
	struct wlr_backend *backend = fake_backend();

	setenv("TAM_PANE_RENDERER", "tam", 1);
	struct wlr_renderer *r =
		tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1002);
	CHECK(f.get_calls == 1);
	CHECK(f.gles2_calls == 0);
	CHECK(f.autocreate_calls == 1 && f.last_backend == backend);

	unsetenv("TAM_PANE_RENDERER");
}

static void test_failures_return_null(void) {
	struct fake_egl f = { .drm_fd = 11, .fail_gles2 = true };
	struct wlr_backend *backend = fake_backend();

	/* Invalid env calls no constructors. */
	setenv("TAM_PANE_RENDERER", "bogus", 1);
	CHECK(tp_renderer_create_with_ops(backend, &fake_ops, &f) == NULL);
	CHECK(f.get_calls == 0 && f.gles2_calls == 0 &&
		f.autocreate_calls == 0);

	/* GLES2 constructor failure propagates NULL. */
	setenv("TAM_PANE_RENDERER", "tam", 1);
	CHECK(tp_renderer_create_with_ops(backend, &fake_ops, &f) == NULL);
	CHECK(f.gles2_calls == 1 && f.autocreate_calls == 0);

	/* NULL backend and NULL ops are refused. */
	CHECK(tp_renderer_create_with_ops(NULL, &fake_ops, &f) == NULL);
	CHECK(tp_renderer_create_with_ops(backend, NULL, &f) == NULL);

	struct tp_egl_ops partial = fake_ops;
	partial.gles2_create_with_drm_fd = NULL;
	CHECK(tp_renderer_create_with_ops(backend, &partial, &f) == NULL);

	unsetenv("TAM_PANE_RENDERER");
}

int main(void) {
	test_env_validation();
	test_wlr_path_uses_autocreate();
	test_tam_path_selects_gles2_on_drm();
	test_tam_path_falls_back_without_drm_fd();
	test_failures_return_null();
	CHECK_DONE("test_egl_renderer");
}
