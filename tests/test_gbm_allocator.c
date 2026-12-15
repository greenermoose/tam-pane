/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/gbm_allocator.c via tp_gbm_ops. */
#include "check.h"
#include "tam-pane/allocator.h"
#include "tam-pane/platform/storage.h"
#include <drm/drm_fourcc.h>
#include <gbm.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

struct fake_bo {
	uint32_t width;
	uint32_t height;
	uint32_t format;
	uint32_t flags;
	uint64_t modifier;
	int n_planes;
	uint32_t stride[TP_HW_DMABUF_MAX_PLANES];
	uint32_t offset[TP_HW_DMABUF_MAX_PLANES];
	int fd[TP_HW_DMABUF_MAX_PLANES];
	int legacy_fd;
	bool destroyed;
	uint8_t *map_mem;
	bool mapped;
	bool fail_map;
	int unmap_calls;
};

struct fake_gbm {
	int next_fd;
	int dup_calls;
	int close_calls;
	int open_fds[64];
	size_t open_fd_count;

	int device_create_calls;
	int device_destroy_calls;
	bool device_alive;
	bool fail_device_create;

	int bo_create_calls;
	int bo_create_mod_calls;
	int bo_destroy_calls;
	int bo_destroy_before_dev_destroy;
	bool fail_bo_create;
	bool fail_bo_create_mod;

	uint32_t last_flags;
	uint64_t last_mods[16];
	unsigned int last_mod_count;

	int plane_count;
	uint64_t return_modifier;
	int fail_plane_fd_at; /* -1 = never fail */
	bool allow_legacy_fd;

	struct fake_bo bos[16];
	size_t bo_count;
};

static void track_open_fd(struct fake_gbm *f, int fd) {
	if (f->open_fd_count < 64)
		f->open_fds[f->open_fd_count++] = fd;
}

static void track_close_fd(struct fake_gbm *f, int fd) {
	f->close_calls++;
	for (size_t i = 0; i < f->open_fd_count; ++i) {
		if (f->open_fds[i] == fd) {
			f->open_fds[i] = f->open_fds[--f->open_fd_count];
			return;
		}
	}
}

static int mock_dup_fd(void *ctx, int fd) {
	struct fake_gbm *f = ctx;
	(void)fd;
	f->dup_calls++;
	int out = f->next_fd++;
	track_open_fd(f, out);
	return out;
}

static void mock_close_fd(void *ctx, int fd) {
	struct fake_gbm *f = ctx;
	track_close_fd(f, fd);
}

static struct gbm_device *mock_device_create(void *ctx, int fd) {
	struct fake_gbm *f = ctx;
	(void)fd;
	f->device_create_calls++;
	if (f->fail_device_create)
		return NULL;
	f->device_alive = true;
	return (struct gbm_device *)f;
}

static void mock_device_destroy(void *ctx, struct gbm_device *gbm) {
	struct fake_gbm *f = ctx;
	(void)gbm;
	f->device_destroy_calls++;
	f->device_alive = false;
}

static struct gbm_bo *alloc_fake_bo(struct fake_gbm *f, uint32_t width,
	uint32_t height, uint32_t format, uint32_t flags, uint64_t mod) {
	if (f->bo_count >= 16)
		return NULL;
	struct fake_bo *bo = &f->bos[f->bo_count++];
	memset(bo, 0, sizeof(*bo));
	bo->width = width;
	bo->height = height;
	bo->format = format;
	bo->flags = flags;
	bo->modifier = mod;
	bo->n_planes = f->plane_count;
	for (int i = 0; i < TP_HW_DMABUF_MAX_PLANES; ++i) {
		bo->stride[i] = width * 4u + (uint32_t)i * 64u;
		bo->offset[i] = (uint32_t)i * 4096u;
		bo->fd[i] = -1;
	}
	bo->legacy_fd = -1;
	return (struct gbm_bo *)bo;
}

static struct gbm_bo *mock_bo_create(void *ctx, struct gbm_device *gbm,
	uint32_t width, uint32_t height, uint32_t format, uint32_t flags) {
	struct fake_gbm *f = ctx;
	(void)gbm;
	f->bo_create_calls++;
	f->last_flags = flags;
	if (f->fail_bo_create)
		return NULL;
	return alloc_fake_bo(f, width, height, format, flags, DRM_FORMAT_MOD_INVALID);
}

static struct gbm_bo *mock_bo_create_with_modifiers2(void *ctx,
	struct gbm_device *gbm, uint32_t width, uint32_t height, uint32_t format,
	const uint64_t *modifiers, unsigned int count, uint32_t flags) {
	struct fake_gbm *f = ctx;
	(void)gbm;
	f->bo_create_mod_calls++;
	f->last_flags = flags;
	f->last_mod_count = count;
	for (unsigned int i = 0; i < count && i < 16; ++i)
		f->last_mods[i] = modifiers[i];
	if (f->fail_bo_create_mod)
		return NULL;
	uint64_t chosen = f->return_modifier ? f->return_modifier :
		(count > 0 ? modifiers[0] : DRM_FORMAT_MOD_LINEAR);
	return alloc_fake_bo(f, width, height, format, flags, chosen);
}

static void mock_bo_destroy(void *ctx, struct gbm_bo *gbm_bo) {
	struct fake_gbm *f = ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	f->bo_destroy_calls++;
	if (f->device_alive)
		f->bo_destroy_before_dev_destroy++;
	bo->destroyed = true;
	free(bo->map_mem);
	bo->map_mem = NULL;
}

static int mock_bo_get_plane_count(void *ctx, struct gbm_bo *gbm_bo) {
	(void)ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	return bo->n_planes;
}

static uint64_t mock_bo_get_modifier(void *ctx, struct gbm_bo *gbm_bo) {
	(void)ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	return bo->modifier;
}

static uint32_t mock_bo_get_stride_for_plane(void *ctx, struct gbm_bo *gbm_bo,
	int plane) {
	(void)ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	return bo->stride[plane];
}

static uint32_t mock_bo_get_offset(void *ctx, struct gbm_bo *gbm_bo,
	int plane) {
	(void)ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	return bo->offset[plane];
}

static int mock_bo_get_fd_for_plane(void *ctx, struct gbm_bo *gbm_bo,
	int plane) {
	struct fake_gbm *f = ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	if (f->fail_plane_fd_at >= 0 && plane == f->fail_plane_fd_at)
		return -1;
	int fd = f->next_fd++;
	bo->fd[plane] = fd;
	track_open_fd(f, fd);
	return fd;
}

static int mock_bo_get_fd(void *ctx, struct gbm_bo *gbm_bo) {
	struct fake_gbm *f = ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	if (!f->allow_legacy_fd)
		return -1;
	int fd = f->next_fd++;
	bo->legacy_fd = fd;
	track_open_fd(f, fd);
	return fd;
}

static void *mock_bo_map(void *ctx, struct gbm_bo *gbm_bo, uint32_t x,
	uint32_t y, uint32_t width, uint32_t height, uint32_t flags,
	uint32_t *stride, void **map_data) {
	(void)ctx;
	(void)x;
	(void)y;
	(void)flags;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	if (bo->fail_map || bo->mapped)
		return NULL;
	if (width == 0 || height == 0 || width > 256 || height > 256)
		return NULL;
	if (!bo->map_mem) {
		bo->map_mem = calloc((size_t)width * height, 4);
		if (!bo->map_mem)
			return NULL;
	}
	bo->mapped = true;
	if (stride)
		*stride = width * 4u;
	if (map_data)
		*map_data = bo->map_mem;
	return bo->map_mem;
}

static void mock_bo_unmap(void *ctx, struct gbm_bo *gbm_bo, void *map_data) {
	(void)ctx;
	struct fake_bo *bo = (struct fake_bo *)gbm_bo;
	(void)map_data;
	bo->mapped = false;
	bo->unmap_calls++;
}

static const struct tp_gbm_ops mock_ops = {
	.dup_fd = mock_dup_fd,
	.close_fd = mock_close_fd,
	.device_create = mock_device_create,
	.device_destroy = mock_device_destroy,
	.bo_create = mock_bo_create,
	.bo_create_with_modifiers2 = mock_bo_create_with_modifiers2,
	.bo_destroy = mock_bo_destroy,
	.bo_get_plane_count = mock_bo_get_plane_count,
	.bo_get_modifier = mock_bo_get_modifier,
	.bo_get_stride_for_plane = mock_bo_get_stride_for_plane,
	.bo_get_offset = mock_bo_get_offset,
	.bo_get_fd_for_plane = mock_bo_get_fd_for_plane,
	.bo_get_fd = mock_bo_get_fd,
	.bo_map = mock_bo_map,
	.bo_unmap = mock_bo_unmap,
};

static void init_fake(struct fake_gbm *f) {
	memset(f, 0, sizeof(*f));
	f->next_fd = 100;
	f->plane_count = 1;
	f->fail_plane_fd_at = -1;
}

static void test_env_validation(void) {
	bool use_tam = false;

	unsetenv("TAM_PANE_ALLOCATOR");
	CHECK(tp_allocator_env_valid(&use_tam) == true);
	CHECK(use_tam == true);

	setenv("TAM_PANE_ALLOCATOR", "", 1);
	use_tam = false;
	CHECK(tp_allocator_env_valid(&use_tam) == true);
	CHECK(use_tam == true);

	setenv("TAM_PANE_ALLOCATOR", "wlr", 1);
	use_tam = true;
	CHECK(tp_allocator_env_valid(&use_tam) == false);
	CHECK(use_tam == false);

	setenv("TAM_PANE_ALLOCATOR", "tam", 1);
	use_tam = false;
	CHECK(tp_allocator_env_valid(&use_tam) == true);
	CHECK(use_tam == true);

	setenv("TAM_PANE_ALLOCATOR", "bogus", 1);
	use_tam = true;
	CHECK(tp_allocator_env_valid(&use_tam) == false);
	CHECK(use_tam == false);

	unsetenv("TAM_PANE_ALLOCATOR");
}

static void test_explicit_modifiers_and_multiplane(void) {
	struct fake_gbm f;
	init_fake(&f);
	f.plane_count = 2;
	f.return_modifier = 0x0200000000000001ULL;

	uint32_t usage = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING;
	struct tp_hw_allocator *alloc = tp_gbm_allocator_create_with_ops(
		7, usage, &mock_ops, &f);
	CHECK(alloc != NULL);
	CHECK(tp_allocator_is_tam(alloc));
	CHECK(alloc->buffer_caps == TP_HW_BUFFER_CAP_DMABUF);

	uint64_t mods[] = {
		DRM_FORMAT_MOD_INVALID,
		0x0200000000000001ULL,
		DRM_FORMAT_MOD_LINEAR,
	};
	struct tp_hw_drm_format fmt = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 3,
		.modifiers = mods,
	};

	struct tp_hw_buffer *buf = tp_hw_allocator_create_buffer(alloc, 1920, 1080, &fmt);
	CHECK(buf != NULL);
	CHECK(f.bo_create_mod_calls == 1);
	CHECK(f.bo_create_calls == 0);
	/* DRM_FORMAT_MOD_INVALID must be stripped before calling GBM. */
	CHECK(f.last_mod_count == 2);
	CHECK(f.last_mods[0] == 0x0200000000000001ULL);
	CHECK(f.last_mods[1] == DRM_FORMAT_MOD_LINEAR);
	CHECK(f.last_flags == usage);

	struct tp_hw_dmabuf_attributes attribs;
	CHECK(tp_hw_buffer_get_dmabuf(buf, &attribs));
	CHECK(attribs.width == 1920);
	CHECK(attribs.height == 1080);
	CHECK(attribs.format == DRM_FORMAT_XRGB8888);
	CHECK(attribs.modifier == 0x0200000000000001ULL);
	CHECK(attribs.n_planes == 2);
	CHECK(attribs.stride[0] == 1920u * 4u);
	CHECK(attribs.stride[1] == 1920u * 4u + 64u);
	CHECK(attribs.offset[0] == 0u);
	CHECK(attribs.offset[1] == 4096u);
	CHECK(attribs.fd[0] >= 100);
	CHECK(attribs.fd[1] >= 100);

	tp_hw_buffer_drop(buf);
	tp_hw_allocator_destroy(alloc);
	CHECK(f.bo_destroy_calls == 1);
	CHECK(f.device_destroy_calls == 1);
	CHECK(f.open_fd_count == 0);
}

static void test_modifier_fallbacks(void) {
	struct fake_gbm f;
	init_fake(&f);
	f.fail_bo_create_mod = true;

	struct tp_hw_allocator *alloc = tp_gbm_allocator_create_with_ops(
		7, GBM_BO_USE_RENDERING, &mock_ops, &f);
	CHECK(alloc != NULL);

	/* 1. Explicit-only without INVALID or LINEAR -> must fail (no silent implicit). */
	uint64_t mod_only[] = {0x0100000000000001ULL};
	struct tp_hw_drm_format fmt_strict = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 1,
		.modifiers = mod_only,
	};
	CHECK(tp_hw_allocator_create_buffer(alloc, 640, 480, &fmt_strict) == NULL);
	CHECK(f.bo_create_mod_calls == 1);
	CHECK(f.bo_create_calls == 0);

	/* 2. Explicit + INVALID -> falls back to implicit bo_create (MOD_INVALID). */
	uint64_t mod_with_inv[] = {0x0100000000000001ULL, DRM_FORMAT_MOD_INVALID};
	struct tp_hw_drm_format fmt_inv = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 2,
		.modifiers = mod_with_inv,
	};
	struct tp_hw_buffer *b_inv = tp_hw_allocator_create_buffer(alloc, 640, 480, &fmt_inv);
	CHECK(b_inv != NULL);
	struct tp_hw_dmabuf_attributes a_inv;
	CHECK(tp_hw_buffer_get_dmabuf(b_inv, &a_inv));
	CHECK(a_inv.modifier == DRM_FORMAT_MOD_INVALID);
	CHECK(f.last_flags == GBM_BO_USE_RENDERING);
	tp_hw_buffer_drop(b_inv);

	/* 3. LINEAR allowed (no INVALID) -> falls back to GBM_BO_USE_LINEAR. */
	uint64_t mod_lin[] = {DRM_FORMAT_MOD_LINEAR};
	struct tp_hw_drm_format fmt_lin = {
		.format = DRM_FORMAT_ARGB8888,
		.len = 1,
		.modifiers = mod_lin,
	};
	struct tp_hw_buffer *b_lin = tp_hw_allocator_create_buffer(alloc, 320, 240, &fmt_lin);
	CHECK(b_lin != NULL);
	struct tp_hw_dmabuf_attributes a_lin;
	CHECK(tp_hw_buffer_get_dmabuf(b_lin, &a_lin));
	CHECK(a_lin.modifier == DRM_FORMAT_MOD_LINEAR);
	CHECK(f.last_flags == (GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR));
	tp_hw_buffer_drop(b_lin);

	/* 4. Empty modifier list -> implicit bo_create (MOD_INVALID). */
	struct tp_hw_drm_format fmt_empty = {
		.format = DRM_FORMAT_XRGB8888,
		.len = 0,
		.modifiers = NULL,
	};
	struct tp_hw_buffer *b_empty = tp_hw_allocator_create_buffer(alloc, 128, 128, &fmt_empty);
	CHECK(b_empty != NULL);
	struct tp_hw_dmabuf_attributes a_empty;
	CHECK(tp_hw_buffer_get_dmabuf(b_empty, &a_empty));
	CHECK(a_empty.modifier == DRM_FORMAT_MOD_INVALID);
	tp_hw_buffer_drop(b_empty);

	tp_hw_allocator_destroy(alloc);
	CHECK(f.open_fd_count == 0);
}

static void test_fd_export_fallback_and_error_cleanup(void) {
	struct fake_gbm f;
	init_fake(&f);
	f.plane_count = 1;
	f.fail_plane_fd_at = 0;
	f.allow_legacy_fd = true;

	struct tp_hw_allocator *alloc = tp_gbm_allocator_create_with_ops(
		7, GBM_BO_USE_RENDERING, &mock_ops, &f);
	CHECK(alloc != NULL);

	struct tp_hw_drm_format fmt = {.format = DRM_FORMAT_XRGB8888};
	struct tp_hw_buffer *b = tp_hw_allocator_create_buffer(alloc, 64, 64, &fmt);
	CHECK(b != NULL);
	struct tp_hw_dmabuf_attributes attribs;
	CHECK(tp_hw_buffer_get_dmabuf(b, &attribs));
	CHECK(attribs.n_planes == 1);
	CHECK(attribs.fd[0] >= 100);
	tp_hw_buffer_drop(b);

	/* Multi-plane failure on plane 1 must close plane 0 fd and destroy BO. */
	f.plane_count = 2;
	f.fail_plane_fd_at = 1;
	f.allow_legacy_fd = false;
	CHECK(tp_hw_allocator_create_buffer(alloc, 64, 64, &fmt) == NULL);
	CHECK(f.bo_destroy_calls == 2);
	/* Only the allocator's dup'd DRM fd should still be open. */
	CHECK(f.open_fd_count == 1);

	/* Invalid dimensions and invalid plane counts. */
	CHECK(tp_hw_allocator_create_buffer(alloc, 0, 64, &fmt) == NULL);
	CHECK(tp_hw_allocator_create_buffer(alloc, 64, -1, &fmt) == NULL);
	CHECK(tp_hw_allocator_create_buffer(alloc, 64, 64, NULL) == NULL);
	f.plane_count = 0;
	CHECK(tp_hw_allocator_create_buffer(alloc, 64, 64, &fmt) == NULL);
	f.plane_count = TP_HW_DMABUF_MAX_PLANES + 1;
	CHECK(tp_hw_allocator_create_buffer(alloc, 64, 64, &fmt) == NULL);

	tp_hw_allocator_destroy(alloc);
	CHECK(f.open_fd_count == 0);

	/* Device creation failure cleans up dup'd fd cleanly. */
	init_fake(&f);
	f.fail_device_create = true;
	CHECK(tp_gbm_allocator_create_with_ops(7, GBM_BO_USE_RENDERING, &mock_ops, &f) == NULL);
	CHECK(f.open_fd_count == 0);
}

static void test_refcounted_lifetime_outlives_allocator(void) {
	struct fake_gbm f;
	init_fake(&f);

	struct tp_hw_allocator *alloc = tp_gbm_allocator_create_with_ops(
		7, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING, &mock_ops, &f);
	CHECK(alloc != NULL);

	struct tp_hw_drm_format fmt = {.format = DRM_FORMAT_XRGB8888};
	struct tp_hw_buffer *b1 = tp_hw_allocator_create_buffer(alloc, 800, 600, &fmt);
	struct tp_hw_buffer *b2 = tp_hw_allocator_create_buffer(alloc, 800, 600, &fmt);
	CHECK(b1 != NULL && b2 != NULL);

	/* Destroy allocator first (simulating GPU reset recovery). */
	tp_hw_allocator_destroy(alloc);
	CHECK(f.device_alive == true);
	CHECK(f.device_destroy_calls == 0);

	/* Buffers remain valid and still expose DMABUF attributes. */
	struct tp_hw_dmabuf_attributes a1, a2;
	CHECK(tp_hw_buffer_get_dmabuf(b1, &a1));
	CHECK(tp_hw_buffer_get_dmabuf(b2, &a2));

	tp_hw_buffer_drop(b1);
	CHECK(f.device_alive == true);
	CHECK(f.device_destroy_calls == 0);

	tp_hw_buffer_drop(b2);
	CHECK(f.bo_destroy_calls == 2);
	CHECK(f.bo_destroy_before_dev_destroy == 2);
	CHECK(f.device_alive == false);
	CHECK(f.device_destroy_calls == 1);
	CHECK(f.open_fd_count == 0);
}

static void test_data_ptr_map(void) {
	struct fake_gbm f;
	init_fake(&f);
	f.plane_count = 1;

	struct tp_hw_allocator *alloc = tp_gbm_allocator_create_with_ops(
		7, GBM_BO_USE_RENDERING, &mock_ops, &f);
	CHECK(alloc != NULL);

	struct tp_hw_drm_format fmt = {.format = DRM_FORMAT_ARGB8888};
	struct tp_hw_buffer *b = tp_hw_allocator_create_buffer(alloc, 16, 16, &fmt);
	CHECK(b != NULL);

	/* Write then read back across an unmap/remap pair. */
	void *data = NULL;
	uint32_t data_format = 0;
	size_t data_stride = 0;
	CHECK(tp_hw_buffer_begin_data_ptr_access(b,
		TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &data_format,
		&data_stride));
	CHECK(data != NULL);
	CHECK(data_format == DRM_FORMAT_ARGB8888);
	CHECK(data_stride == 16u * 4u);
	memset(data, 0x5a, 16u * 16u * 4u);
	tp_hw_buffer_end_data_ptr_access(b);

	CHECK(tp_hw_buffer_begin_data_ptr_access(b,
		TP_HW_BUFFER_DATA_PTR_ACCESS_READ, &data, &data_format,
		&data_stride));
	CHECK(data != NULL);
	CHECK(((uint8_t *)data)[0] == 0x5a);
	CHECK(((uint8_t *)data)[16u * 16u * 4u - 1] == 0x5a);
	tp_hw_buffer_end_data_ptr_access(b);

	/* Flagless access is refused. (Pairing misuse — nested begin or
	 * stray end — aborts in wlroots' own wrapper, so only the impl
	 * guards it; see buffer_begin_data_ptr_access.) */
	CHECK(!tp_hw_buffer_begin_data_ptr_access(b, 0, &data, &data_format,
		&data_stride));

	/* Driver map failure propagates and leaves no mapping behind. */
	tp_hw_buffer_drop(b);
	b = tp_hw_allocator_create_buffer(alloc, 16, 16, &fmt);
	CHECK(b != NULL);
	f.bos[f.bo_count - 1].fail_map = true;
	CHECK(!tp_hw_buffer_begin_data_ptr_access(b,
		TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &data_format,
		&data_stride));
	tp_hw_buffer_drop(b);

	/* Multi-plane buffers stay GPU-only. */
	f.plane_count = 2;
	f.allow_legacy_fd = false;
	struct tp_hw_buffer *mp = tp_hw_allocator_create_buffer(alloc, 16, 16,
		&fmt);
	CHECK(mp != NULL);
	CHECK(!tp_hw_buffer_begin_data_ptr_access(mp,
		TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &data_format,
		&data_stride));
	tp_hw_buffer_drop(mp);

	tp_hw_allocator_destroy(alloc);
	CHECK(f.open_fd_count == 0);
}

static void test_shm_allocator(void) {
	struct tp_hw_allocator *alloc = tp_shm_allocator_create();
	CHECK(alloc != NULL);
	CHECK(alloc->buffer_caps & TP_HW_BUFFER_CAP_SHM);
	CHECK(alloc->buffer_caps & TP_HW_BUFFER_CAP_DATA_PTR);
	struct tp_hw_drm_format fmt = {.format = DRM_FORMAT_XRGB8888};
	struct tp_hw_buffer *b = tp_hw_allocator_create_buffer(alloc, 64, 32, &fmt);
	CHECK(b != NULL);
	CHECK(b->width == 64 && b->height == 32);

	struct tp_hw_shm_attributes shm = {0};
	CHECK(tp_hw_buffer_get_shm(b, &shm));
	CHECK(shm.fd >= 0);
	CHECK(shm.format == DRM_FORMAT_XRGB8888);
	CHECK(shm.stride == 64 * 4);
	CHECK(shm.offset == 0);

	/* Data-pointer and fd views alias the same storage. */
	void *data = NULL;
	uint32_t data_format = 0;
	size_t data_stride = 0;
	CHECK(tp_hw_buffer_begin_data_ptr_access(b,
		TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &data, &data_format,
		&data_stride));
	CHECK(data_format == DRM_FORMAT_XRGB8888);
	CHECK(data_stride == (size_t)shm.stride);
	memset(data, 0xa5, (size_t)shm.stride * 32u);
	tp_hw_buffer_end_data_ptr_access(b);
	uint8_t *via_fd = mmap(NULL, (size_t)shm.stride * 32u,
		PROT_READ, MAP_SHARED, shm.fd, 0);
	CHECK(via_fd != MAP_FAILED);
	if (via_fd != MAP_FAILED) {
		CHECK(via_fd[0] == 0xa5);
		CHECK(via_fd[(size_t)shm.stride * 32u - 1] == 0xa5);
		munmap(via_fd, (size_t)shm.stride * 32u);
	}
	tp_hw_buffer_drop(b);

	/* 3-byte format stride and unsupported format refusal. */
	struct tp_hw_drm_format fmt3 = {.format = DRM_FORMAT_BGR888};
	struct tp_hw_buffer *b3 = tp_hw_allocator_create_buffer(alloc, 10, 4, &fmt3);
	CHECK(b3 != NULL);
	struct tp_hw_shm_attributes shm3 = {0};
	CHECK(tp_hw_buffer_get_shm(b3, &shm3));
	CHECK(shm3.stride == 30);
	tp_hw_buffer_drop(b3);
	struct tp_hw_drm_format bad = {.format = DRM_FORMAT_NV12};
	CHECK(tp_hw_allocator_create_buffer(alloc, 16, 16, &bad) == NULL);
	CHECK(tp_hw_allocator_create_buffer(alloc, 0, 16, &fmt) == NULL);
	CHECK(tp_hw_allocator_create_buffer(alloc, 16, -1, &fmt) == NULL);
	tp_hw_allocator_destroy(alloc);
}

int main(void) {
	test_env_validation();
	test_explicit_modifiers_and_multiplane();
	test_modifier_fallbacks();
	test_fd_export_fallback_and_error_cleanup();
	test_refcounted_lifetime_outlives_allocator();
	test_data_ptr_map();
	test_shm_allocator();
	CHECK_DONE("test_gbm_allocator");
}
