/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/gles2_renderer.c via tp_egl_ops. */
#include "check.h"
#include "../src/backend/egl_internal.h"
#include "tam-pane/renderer.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/backend.h>
#include <wlr/render/wlr_renderer.h>

struct fake_egl {
	int drm_fd;
	int get_calls;
	int gles2_calls;
	int last_gles2_fd;
	int autocreate_calls;
	struct wlr_backend *last_backend;
	int egl_calls;
	int last_egl_fd;
	bool fail_gles2;
	bool fail_egl;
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

static struct wlr_renderer *fake_egl_create(void *ctx, int drm_fd) {
	struct fake_egl *f = fake_of(ctx);
	f->egl_calls++;
	f->last_egl_fd = drm_fd;
	if (f->fail_egl) {
		return NULL;
	}
	return (struct wlr_renderer *)0x1003;
}

static const struct tp_egl_ops fake_ops = {
	.get_drm_fd = fake_get_drm_fd,
	.gles2_create_with_drm_fd = fake_gles2_create,
	.autocreate = fake_autocreate,
	.egl_create_with_drm_fd = fake_egl_create,
};

static struct wlr_backend *fake_backend(void) {
	return (struct wlr_backend *)0x2001;
}

static void test_env_validation(void) {
	bool use_tam = true;

	/* 0.7.52 default flip: unset and empty select tam-egl. */
	unsetenv("TAM_PANE_RENDERER");
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);
	CHECK(tp_renderer_env_use_egl());

	setenv("TAM_PANE_RENDERER", "", 1);
	use_tam = false;
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);
	CHECK(tp_renderer_env_use_egl());

	setenv("TAM_PANE_RENDERER", "tam", 1);
	use_tam = false;
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);
	CHECK(!tp_renderer_env_use_egl());

	setenv("TAM_PANE_RENDERER", "tam-egl", 1);
	use_tam = false;
	CHECK(tp_renderer_env_valid(&use_tam) && use_tam);
	CHECK(tp_renderer_env_use_egl());

	setenv("TAM_PANE_RENDERER", "wlr", 1);
	use_tam = true;
	CHECK(!tp_renderer_env_valid(&use_tam));

	setenv("TAM_PANE_RENDERER", "bogus", 1);
	use_tam = true;
	CHECK(!tp_renderer_env_valid(&use_tam));

	setenv("TAM_PANE_RENDERER", "WLR", 1);
	CHECK(!tp_renderer_env_valid(NULL));

	CHECK(!tp_renderer_env_use_egl());
	unsetenv("TAM_PANE_RENDERER");
}

static void test_retired_wlr_path_rejected(void) {
	struct fake_egl f = { .drm_fd = 7 };
	struct wlr_backend *backend = fake_backend();

	setenv("TAM_PANE_RENDERER", "wlr", 1);
	CHECK(tp_renderer_create_with_ops(backend, &fake_ops, &f) == NULL);
	CHECK(f.get_calls == 0 && f.gles2_calls == 0 &&
		f.autocreate_calls == 0);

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

static void test_egl_path_dispatches_direct(void) {
	struct fake_egl f = { .drm_fd = 13 };
	struct wlr_backend *backend = fake_backend();

	setenv("TAM_PANE_RENDERER", "tam-egl", 1);
	struct wlr_renderer *r =
		tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1003);
	CHECK(f.egl_calls == 1 && f.last_egl_fd == 13);
	CHECK(f.gles2_calls == 0 && f.autocreate_calls == 0);

	f.drm_fd = -1;
	r = tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1003);
	CHECK(f.egl_calls == 2 && f.last_egl_fd == -1);
	CHECK(f.autocreate_calls == 0);

	f.fail_egl = true;
	CHECK(tp_renderer_create_with_ops(backend, &fake_ops, &f) == NULL);
	CHECK(f.egl_calls == 3);

	struct tp_egl_ops partial = fake_ops;
	partial.egl_create_with_drm_fd = NULL;
	int before = f.egl_calls;
	CHECK(tp_renderer_create_with_ops(backend, &partial, &f) == NULL);
	CHECK(f.egl_calls == before);

	unsetenv("TAM_PANE_RENDERER");
}

static void touch_at(const char *path) {
	FILE *f = fopen(path, "w");
	if (f)
		fclose(f);
}

static void test_dri_siblings(void) {
	/* 0.7.52 audit: cardN <-> renderDN comes from sysfs siblings,
	 * never from name arithmetic (render nodes start at 128). */
	char root[128];
	snprintf(root, sizeof(root), "/tmp/tam-pane-dri-%ld", (long)getpid());
	char dir[256];
	snprintf(dir, sizeof(dir), "%s/card2/device/drm", root);
	CHECK(mkdir(root, 0700) == 0 || errno == EEXIST);
	char sub[256];
	snprintf(sub, sizeof(sub), "%s/card2", root);
	mkdir(sub, 0700);
	snprintf(sub, sizeof(sub), "%s/card2/device", root);
	mkdir(sub, 0700);
	CHECK(mkdir(dir, 0700) == 0);
	char entry[512];
	snprintf(entry, sizeof(entry), "%s/card2", dir);
	touch_at(entry);
	snprintf(entry, sizeof(entry), "%s/renderD129", dir);
	touch_at(entry);
	snprintf(entry, sizeof(entry), "%s/controlD64", dir);
	touch_at(entry);
	/* Real sysfs: the renderD129 class entry resolves to the same
	 * device directory as card2, so it lists the same siblings. */
	char linkpath[256];
	snprintf(linkpath, sizeof(linkpath), "%s/renderD129", root);
	CHECK(symlink("card2", linkpath) == 0);

	char **paths = NULL;
	int count = tp_dri_sibling_paths(root, "card2", &paths);
	CHECK(count == 2);
	bool have_card = false, have_render = false;
	for (int i = 0; i < count; i++) {
		have_card = have_card ||
			strcmp(paths[i], "/dev/dri/card2") == 0;
		have_render = have_render ||
			strcmp(paths[i], "/dev/dri/renderD129") == 0;
		free(paths[i]);
	}
	free(paths);
	CHECK(have_card && have_render);

	/* Starting from the render node finds the same device. */
	paths = NULL;
	count = tp_dri_sibling_paths(root, "/dev/dri/renderD129", &paths);
	CHECK(count == 2);
	for (int i = 0; i < count; i++)
		free(paths[i]);
	free(paths);

	/* Unknown node: no paths, no crash. */
	paths = NULL;
	CHECK(tp_dri_sibling_paths(root, "card9", &paths) == 0 && !paths);

	snprintf(entry, sizeof(entry), "%s/card2", dir);
	unlink(entry);
	snprintf(entry, sizeof(entry), "%s/renderD129", dir);
	unlink(entry);
	snprintf(entry, sizeof(entry), "%s/controlD64", dir);
	unlink(entry);
	unlink(linkpath);
	rmdir(dir);
	snprintf(sub, sizeof(sub), "%s/card2/device", root);
	rmdir(sub);
	snprintf(sub, sizeof(sub), "%s/card2", root);
	rmdir(sub);
	rmdir(root);
}

static void test_default_selects_egl(void) {
	/* 0.7.52: unset env dispatches to the direct renderer. */
	struct fake_egl f = { .drm_fd = 17 };
	struct wlr_backend *backend = fake_backend();

	unsetenv("TAM_PANE_RENDERER");
	struct wlr_renderer *r =
		tp_renderer_create_with_ops(backend, &fake_ops, &f);
	CHECK(r == (struct wlr_renderer *)0x1003);
	CHECK(f.egl_calls == 1 && f.last_egl_fd == 17);
	CHECK(f.gles2_calls == 0 && f.autocreate_calls == 0);
}

int main(void) {
	test_dri_siblings();
	test_default_selects_egl();
	test_env_validation();
	test_retired_wlr_path_rejected();
	test_tam_path_selects_gles2_on_drm();
	test_tam_path_falls_back_without_drm_fd();
	test_failures_return_null();
	test_egl_path_dispatches_direct();
	CHECK_DONE("test_egl_renderer");
}
