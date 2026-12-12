/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_ALLOCATOR_H
#define TAM_PANE_ALLOCATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct gbm_bo;
struct gbm_device;
struct tp_hw_allocator;
struct tp_hw_backend;
struct tp_hw_renderer;

/* Injectable Mesa libgbm operations seam for hardware-free unit tests. */
struct tp_gbm_ops {
	int (*dup_fd)(void *ctx, int fd);
	void (*close_fd)(void *ctx, int fd);
	struct gbm_device *(*device_create)(void *ctx, int fd);
	void (*device_destroy)(void *ctx, struct gbm_device *gbm);
	struct gbm_bo *(*bo_create)(void *ctx, struct gbm_device *gbm,
		uint32_t width, uint32_t height, uint32_t format, uint32_t flags);
	struct gbm_bo *(*bo_create_with_modifiers2)(void *ctx,
		struct gbm_device *gbm, uint32_t width, uint32_t height,
		uint32_t format, const uint64_t *modifiers, unsigned int count,
		uint32_t flags);
	void (*bo_destroy)(void *ctx, struct gbm_bo *bo);
	int (*bo_get_plane_count)(void *ctx, struct gbm_bo *bo);
	uint64_t (*bo_get_modifier)(void *ctx, struct gbm_bo *bo);
	uint32_t (*bo_get_stride_for_plane)(void *ctx, struct gbm_bo *bo, int plane);
	uint32_t (*bo_get_offset)(void *ctx, struct gbm_bo *bo, int plane);
	int (*bo_get_fd_for_plane)(void *ctx, struct gbm_bo *bo, int plane);
	int (*bo_get_fd)(void *ctx, struct gbm_bo *bo);
	void *(*bo_map)(void *ctx, struct gbm_bo *bo, uint32_t x,
		uint32_t y, uint32_t width, uint32_t height, uint32_t flags,
		uint32_t *stride, void **map_data);
	void (*bo_unmap)(void *ctx, struct gbm_bo *bo, void *map_data);
};

/* Validate TAM_PANE_ALLOCATOR (unset/""/"tam" -> true; "wlr" retired in 0.7.5).
 * Returns false and logs an error on retired or unknown values. */
bool tp_allocator_env_valid(bool *out_use_tam);

/* Create an allocator for backend + renderer: direct Mesa libgbm when
 * a DMABUF fd is available, otherwise our own SHM allocator (P6 0.7.54;
 * no probing). Returns NULL on error. */
struct tp_hw_allocator *tp_allocator_create(struct tp_hw_backend *backend,
	struct tp_hw_renderer *renderer);

/* True when alloc was created by tp_gbm_allocator_create*. */
bool tp_allocator_is_tam(const struct tp_hw_allocator *alloc);

/* Create a direct Mesa libgbm DMABUF allocator owning a dup'd copy of drm_fd. */
struct tp_hw_allocator *tp_gbm_allocator_create(int drm_fd, uint32_t bo_usage);

/* Create our own SHM allocator (memfd-backed buffers) for non-DMABUF
 * sessions (headless and nested test backends). */
struct tp_hw_allocator *tp_shm_allocator_create(void);

/* Injectable-ops variant for deterministic unit testing without GPU hardware. */
struct tp_hw_allocator *tp_gbm_allocator_create_with_ops(int drm_fd,
	uint32_t bo_usage, const struct tp_gbm_ops *ops, void *ops_ctx);

#endif
