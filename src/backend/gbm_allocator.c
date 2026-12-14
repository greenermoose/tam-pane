/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Direct Mesa libgbm DMABUF allocator implementing struct wlr_allocator
 * (P6 0.7.3–0.7.5; sole DMABUF/DRM allocator since 0.7.5). */
#include "tam-pane/allocator.h"
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <tam.h>
#include <unistd.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/dmabuf.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* ---- Production ops wrapping Mesa libgbm ---- */

static int prod_dup_fd(void *ctx, int fd) {
	(void)ctx;
	return fcntl(fd, F_DUPFD_CLOEXEC, 0);
}

static void prod_close_fd(void *ctx, int fd) {
	(void)ctx;
	if (fd >= 0)
		close(fd);
}

static struct gbm_device *prod_device_create(void *ctx, int fd) {
	(void)ctx;
	return gbm_create_device(fd);
}

static void prod_device_destroy(void *ctx, struct gbm_device *gbm) {
	(void)ctx;
	gbm_device_destroy(gbm);
}

static struct gbm_bo *prod_bo_create(void *ctx, struct gbm_device *gbm,
	uint32_t width, uint32_t height, uint32_t format, uint32_t flags) {
	(void)ctx;
	return gbm_bo_create(gbm, width, height, format, flags);
}

static struct gbm_bo *prod_bo_create_with_modifiers2(void *ctx,
	struct gbm_device *gbm, uint32_t width, uint32_t height, uint32_t format,
	const uint64_t *modifiers, unsigned int count, uint32_t flags) {
	(void)ctx;
	return gbm_bo_create_with_modifiers2(gbm, width, height, format,
		modifiers, count, flags);
}

static void prod_bo_destroy(void *ctx, struct gbm_bo *bo) {
	(void)ctx;
	gbm_bo_destroy(bo);
}

static int prod_bo_get_plane_count(void *ctx, struct gbm_bo *bo) {
	(void)ctx;
	return gbm_bo_get_plane_count(bo);
}

static uint64_t prod_bo_get_modifier(void *ctx, struct gbm_bo *bo) {
	(void)ctx;
	return gbm_bo_get_modifier(bo);
}

static uint32_t prod_bo_get_stride_for_plane(void *ctx, struct gbm_bo *bo,
	int plane) {
	(void)ctx;
	return gbm_bo_get_stride_for_plane(bo, plane);
}

static uint32_t prod_bo_get_offset(void *ctx, struct gbm_bo *bo, int plane) {
	(void)ctx;
	return gbm_bo_get_offset(bo, plane);
}

static int prod_bo_get_fd_for_plane(void *ctx, struct gbm_bo *bo, int plane) {
	(void)ctx;
	return gbm_bo_get_fd_for_plane(bo, plane);
}

static int prod_bo_get_fd(void *ctx, struct gbm_bo *bo) {
	(void)ctx;
	return gbm_bo_get_fd(bo);
}

static void *prod_bo_map(void *ctx, struct gbm_bo *bo, uint32_t x,
	uint32_t y, uint32_t width, uint32_t height, uint32_t flags,
	uint32_t *stride, void **map_data) {
	(void)ctx;
	return gbm_bo_map(bo, x, y, width, height, flags, stride, map_data);
}

static void prod_bo_unmap(void *ctx, struct gbm_bo *bo, void *map_data) {
	(void)ctx;
	gbm_bo_unmap(bo, map_data);
}

static const struct tp_gbm_ops tp_gbm_prod_ops = {
	.dup_fd = prod_dup_fd,
	.close_fd = prod_close_fd,
	.device_create = prod_device_create,
	.device_destroy = prod_device_destroy,
	.bo_create = prod_bo_create,
	.bo_create_with_modifiers2 = prod_bo_create_with_modifiers2,
	.bo_destroy = prod_bo_destroy,
	.bo_get_plane_count = prod_bo_get_plane_count,
	.bo_get_modifier = prod_bo_get_modifier,
	.bo_get_stride_for_plane = prod_bo_get_stride_for_plane,
	.bo_get_offset = prod_bo_get_offset,
	.bo_get_fd_for_plane = prod_bo_get_fd_for_plane,
	.bo_get_fd = prod_bo_get_fd,
	.bo_map = prod_bo_map,
	.bo_unmap = prod_bo_unmap,
};

/* ---- Refcounted GBM device holder ---- */

struct tp_gbm_dev {
	struct gbm_device *gbm;
	int drm_fd;
	struct tp_gbm_ops ops;
	void *ops_ctx;
	size_t refcount;
};

static void dev_ref(struct tp_gbm_dev *dev) {
	dev->refcount++;
}

static void dev_unref(struct tp_gbm_dev *dev) {
	if (!dev)
		return;
	if (--dev->refcount > 0)
		return;
	if (dev->gbm && dev->ops.device_destroy)
		dev->ops.device_destroy(dev->ops_ctx, dev->gbm);
	if (dev->drm_fd >= 0 && dev->ops.close_fd)
		dev->ops.close_fd(dev->ops_ctx, dev->drm_fd);
	free(dev);
}

/* ---- wlr_buffer backed by a gbm_bo ---- */

struct tp_gbm_buffer {
	struct tp_hw_buffer base;
	struct tp_gbm_dev *dev;
	struct gbm_bo *bo;
	struct tp_hw_dmabuf_attributes attribs;
	/* Outstanding CPU mapping (at most one; wlroots pairs begin/end). */
	void *map_ptr;
	void *map_data;
	uint32_t map_stride;
};

static const struct tp_hw_buffer_impl tp_gbm_buffer_impl;
static void buffer_end_data_ptr_access(struct tp_hw_buffer *wlr_buf);

static struct tp_gbm_buffer *buffer_from_wlr(struct tp_hw_buffer *wlr_buf) {
	if (!wlr_buf || wlr_buf->impl != &tp_gbm_buffer_impl)
		return NULL;
	struct tp_gbm_buffer *buf = tp_container_of(wlr_buf, buf, base);
	return buf;
}

static void buffer_destroy(struct tp_hw_buffer *wlr_buf) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf)
		return;
	buffer_end_data_ptr_access(wlr_buf);
	tp_hw_buffer_finish(&buf->base);
	for (int i = 0; i < buf->attribs.n_planes && i < TP_HW_DMABUF_MAX_PLANES; ++i) {
		if (buf->attribs.fd[i] >= 0) {
			if (buf->dev && buf->dev->ops.close_fd)
				buf->dev->ops.close_fd(buf->dev->ops_ctx, buf->attribs.fd[i]);
			buf->attribs.fd[i] = -1;
		}
	}
	if (buf->bo && buf->dev && buf->dev->ops.bo_destroy)
		buf->dev->ops.bo_destroy(buf->dev->ops_ctx, buf->bo);
	dev_unref(buf->dev);
	free(buf);
}

static bool buffer_get_dmabuf(struct tp_hw_buffer *wlr_buf,
	struct tp_hw_dmabuf_attributes *attribs) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !attribs)
		return false;
	*attribs = buf->attribs;
	return true;
}

static bool buffer_begin_data_ptr_access(struct tp_hw_buffer *wlr_buf,
	uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !data || !format || !stride)
		return false;
	if (buf->map_ptr)
		return false; /* no nested mappings */
	if (!(flags & (TP_HW_BUFFER_DATA_PTR_ACCESS_READ |
			TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE)))
		return false;
	if (!buf->bo || !buf->dev || !buf->dev->ops.bo_map)
		return false;
	/* The CPU view is the single plane; multi-plane buffers stay
	 * GPU-only. */
	if (buf->attribs.n_planes != 1)
		return false;
	uint32_t transfer = 0;
	if (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_READ)
		transfer |= GBM_BO_TRANSFER_READ;
	if (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE)
		transfer |= GBM_BO_TRANSFER_WRITE;
	uint32_t map_stride = 0;
	void *map_data = NULL;
	void *ptr = buf->dev->ops.bo_map(buf->dev->ops_ctx, buf->bo, 0, 0,
		(uint32_t)wlr_buf->width, (uint32_t)wlr_buf->height,
		transfer, &map_stride, &map_data);
	if (!ptr || ptr == MAP_FAILED || !map_data || map_stride == 0) {
		if (ptr && ptr != MAP_FAILED && map_data && buf->dev->ops.bo_unmap)
			buf->dev->ops.bo_unmap(buf->dev->ops_ctx, buf->bo,
				map_data);
		return false;
	}
	buf->map_ptr = ptr;
	buf->map_data = map_data;
	buf->map_stride = map_stride;
	*data = ptr;
	*format = buf->attribs.format;
	*stride = map_stride;
	return true;
}

static void buffer_end_data_ptr_access(struct tp_hw_buffer *wlr_buf) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !buf->map_ptr)
		return;
	if (buf->bo && buf->dev && buf->dev->ops.bo_unmap)
		buf->dev->ops.bo_unmap(buf->dev->ops_ctx, buf->bo,
			buf->map_data);
	buf->map_ptr = NULL;
	buf->map_data = NULL;
	buf->map_stride = 0;
}

static const struct tp_hw_buffer_impl tp_gbm_buffer_impl = {
	.destroy = buffer_destroy,
	.get_dmabuf = buffer_get_dmabuf,
	.begin_data_ptr_access = buffer_begin_data_ptr_access,
	.end_data_ptr_access = buffer_end_data_ptr_access,
};

/* ---- wlr_allocator backed by Mesa libgbm ---- */

struct tp_gbm_allocator {
	struct tp_hw_allocator base;
	struct tp_gbm_dev *dev;
	uint32_t bo_usage;
};

static const struct tp_hw_allocator_interface tp_gbm_allocator_impl;

static struct tp_gbm_allocator *allocator_from_wlr(
	struct tp_hw_allocator *wlr_alloc) {
	if (!wlr_alloc || wlr_alloc->impl != &tp_gbm_allocator_impl)
		return NULL;
	struct tp_gbm_allocator *alloc = tp_container_of(wlr_alloc, alloc, base);
	return alloc;
}

bool tp_allocator_is_tam(const struct tp_hw_allocator *alloc) {
	return alloc && alloc->impl == &tp_gbm_allocator_impl;
}

static bool export_dmabuf(struct tp_gbm_dev *dev, struct gbm_bo *bo,
	int width, int height, uint32_t format, bool used_explicit_mod,
	bool used_linear, struct tp_hw_dmabuf_attributes *out) {
	memset(out, 0, sizeof(*out));
	for (int i = 0; i < TP_HW_DMABUF_MAX_PLANES; ++i)
		out->fd[i] = -1;

	int n_planes = dev->ops.bo_get_plane_count(dev->ops_ctx, bo);
	if (n_planes < 1 || n_planes > TP_HW_DMABUF_MAX_PLANES) {
		tam_log_error("tam gbm allocator: unsupported plane count %d", n_planes);
		return false;
	}

	out->width = width;
	out->height = height;
	out->format = format;
	out->n_planes = n_planes;
	if (used_explicit_mod)
		out->modifier = dev->ops.bo_get_modifier(dev->ops_ctx, bo);
	else if (used_linear)
		out->modifier = DRM_FORMAT_MOD_LINEAR;
	else
		out->modifier = DRM_FORMAT_MOD_INVALID;

	for (int i = 0; i < n_planes; ++i) {
		out->stride[i] = dev->ops.bo_get_stride_for_plane(dev->ops_ctx, bo, i);
		out->offset[i] = dev->ops.bo_get_offset(dev->ops_ctx, bo, i);
		int fd = dev->ops.bo_get_fd_for_plane(dev->ops_ctx, bo, i);
		if (fd < 0 && n_planes == 1 && i == 0 && dev->ops.bo_get_fd)
			fd = dev->ops.bo_get_fd(dev->ops_ctx, bo);
		if (fd < 0) {
			tam_log_error("tam gbm allocator: failed to export plane %d/%d",
				i, n_planes);
			for (int j = 0; j < i; ++j) {
				if (out->fd[j] >= 0) {
					dev->ops.close_fd(dev->ops_ctx, out->fd[j]);
					out->fd[j] = -1;
				}
			}
			out->n_planes = 0;
			return false;
		}
		out->fd[i] = fd;
	}
	return true;
}

static struct tp_hw_buffer *allocator_create_buffer(
	struct tp_hw_allocator *wlr_alloc, int width, int height,
	const struct tp_hw_drm_format *format) {
	struct tp_gbm_allocator *alloc = allocator_from_wlr(wlr_alloc);
	if (!alloc || !alloc->dev || !format || width <= 0 || height <= 0)
		return NULL;

	struct tp_gbm_dev *dev = alloc->dev;

	/* Partition requested modifiers into explicit modifiers vs INVALID/LINEAR. */
	uint64_t stack_mods[64];
	uint64_t *explicit_mods = stack_mods;
	if (format->len > 64) {
		explicit_mods = malloc(format->len * sizeof(*explicit_mods));
		if (!explicit_mods)
			return NULL;
	}

	size_t explicit_len = 0;
	bool has_invalid = false;
	bool has_linear = false;
	for (size_t i = 0; i < format->len; ++i) {
		uint64_t mod = format->modifiers[i];
		if (mod == DRM_FORMAT_MOD_INVALID) {
			has_invalid = true;
			continue;
		}
		if (mod == DRM_FORMAT_MOD_LINEAR)
			has_linear = true;
		explicit_mods[explicit_len++] = mod;
	}

	struct gbm_bo *bo = NULL;
	bool used_explicit_mod = false;
	bool used_linear = false;

	if (explicit_len > 0 && dev->ops.bo_create_with_modifiers2) {
		bo = dev->ops.bo_create_with_modifiers2(dev->ops_ctx, dev->gbm,
			(uint32_t)width, (uint32_t)height, format->format,
			explicit_mods, (unsigned int)explicit_len, alloc->bo_usage);
		if (bo)
			used_explicit_mod = true;
	}

	if (!bo) {
		if (format->len == 0 || has_invalid) {
			bo = dev->ops.bo_create(dev->ops_ctx, dev->gbm,
				(uint32_t)width, (uint32_t)height, format->format,
				alloc->bo_usage);
		} else if (has_linear) {
			bo = dev->ops.bo_create(dev->ops_ctx, dev->gbm,
				(uint32_t)width, (uint32_t)height, format->format,
				alloc->bo_usage | GBM_BO_USE_LINEAR);
			if (bo)
				used_linear = true;
		}
	}

	if (explicit_mods != stack_mods)
		free(explicit_mods);

	if (!bo) {
		tam_log_error("tam gbm allocator: failed to allocate %dx%d format 0x%08x",
			width, height, format->format);
		return NULL;
	}

	struct tp_gbm_buffer *buf = calloc(1, sizeof(*buf));
	if (!buf) {
		dev->ops.bo_destroy(dev->ops_ctx, bo);
		return NULL;
	}

	if (!export_dmabuf(dev, bo, width, height, format->format,
			used_explicit_mod, used_linear, &buf->attribs)) {
		dev->ops.bo_destroy(dev->ops_ctx, bo);
		free(buf);
		return NULL;
	}

	tp_hw_buffer_init(&buf->base, &tp_gbm_buffer_impl, width, height);
	buf->dev = dev;
	dev_ref(dev);
	buf->bo = bo;
	return &buf->base;
}

static void allocator_destroy(struct tp_hw_allocator *wlr_alloc) {
	struct tp_gbm_allocator *alloc = allocator_from_wlr(wlr_alloc);
	if (!alloc)
		return;
	dev_unref(alloc->dev);
	free(alloc);
}

static const struct tp_hw_allocator_interface tp_gbm_allocator_impl = {
	.create_buffer = allocator_create_buffer,
	.destroy = allocator_destroy,
};

struct tp_hw_allocator *tp_gbm_allocator_create_with_ops(int drm_fd,
	uint32_t bo_usage, const struct tp_gbm_ops *ops, void *ops_ctx) {
	if (drm_fd < 0 || !ops || !ops->dup_fd || !ops->close_fd ||
		!ops->device_create || !ops->device_destroy || !ops->bo_create ||
		!ops->bo_destroy || !ops->bo_get_plane_count || !ops->bo_get_modifier ||
		!ops->bo_get_stride_for_plane || !ops->bo_get_offset ||
		!ops->bo_get_fd_for_plane || !ops->bo_map || !ops->bo_unmap)
		return NULL;

	int dup_fd = ops->dup_fd(ops_ctx, drm_fd);
	if (dup_fd < 0) {
		tam_log_error("tam gbm allocator: failed to dup DRM fd %d: %s",
			drm_fd, strerror(errno));
		return NULL;
	}

	struct gbm_device *gbm = ops->device_create(ops_ctx, dup_fd);
	if (!gbm) {
		tam_log_error("tam gbm allocator: gbm_create_device failed on fd %d",
			dup_fd);
		ops->close_fd(ops_ctx, dup_fd);
		return NULL;
	}

	struct tp_gbm_dev *dev = calloc(1, sizeof(*dev));
	struct tp_gbm_allocator *alloc = calloc(1, sizeof(*alloc));
	if (!dev || !alloc) {
		free(alloc);
		free(dev);
		ops->device_destroy(ops_ctx, gbm);
		ops->close_fd(ops_ctx, dup_fd);
		return NULL;
	}

	dev->gbm = gbm;
	dev->drm_fd = dup_fd;
	dev->ops = *ops;
	dev->ops_ctx = ops_ctx;
	dev->refcount = 1;

	tp_hw_allocator_init(&alloc->base, &tp_gbm_allocator_impl,
		TP_HW_BUFFER_CAP_DMABUF);
	alloc->dev = dev;
	alloc->bo_usage = bo_usage;
	return &alloc->base;
}

struct tp_hw_allocator *tp_gbm_allocator_create(int drm_fd, uint32_t bo_usage) {
	if (drm_fd < 0)
		return NULL;
	struct drm_get_cap cap = {.capability = DRM_CAP_PRIME};
	if (ioctl(drm_fd, DRM_IOCTL_GET_CAP, &cap) != 0 ||
			!(cap.value & DRM_PRIME_CAP_EXPORT)) {
		tam_log_error("tam gbm allocator: DRM fd %d lacks PRIME export",
			drm_fd);
		return NULL;
	}
	return tp_gbm_allocator_create_with_ops(drm_fd, bo_usage,
		&tp_gbm_prod_ops, NULL);
}

/* ---- Env validation and compositor entry point ---- */

bool tp_allocator_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = false;
	const char *choice = getenv("TAM_PANE_ALLOCATOR");
	if (!choice || !*choice || strcmp(choice, "tam") == 0) {
		if (out_use_tam)
			*out_use_tam = true;
		return true;
	}
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_ALLOCATOR=wlr was retired in P6 0.7.5; "
			"tam-pane uses direct Mesa libgbm on DMABUF/DRM sessions");
		return false;
	}
	tam_log_error("unknown TAM_PANE_ALLOCATOR='%s' (expected 'tam')",
		choice);
	return false;
}

struct tp_hw_allocator *tp_allocator_create(struct tp_hw_backend *backend,
	struct tp_hw_renderer *renderer) {
	if (!tp_allocator_env_valid(NULL))
		return NULL;
	if (!backend || !renderer)
		return NULL;

	uint32_t caps = backend->buffer_caps & renderer->render_buffer_caps;
	if (caps & TP_HW_BUFFER_CAP_DMABUF) {
		int backend_fd = tp_hw_backend_get_drm_fd(backend);
		if (backend_fd >= 0) {
			struct tp_hw_allocator *alloc = tp_gbm_allocator_create(backend_fd,
				GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
			if (alloc) {
				tam_log_info("allocator: tam gbm (scanout+rendering, backend fd)");
				return alloc;
			}
			tam_log_error("tam gbm allocator: failed on DRM backend fd %d",
				backend_fd);
			return NULL;
		}
		int renderer_fd = tp_hw_renderer_get_drm_fd(renderer);
		if (renderer_fd >= 0) {
			struct tp_hw_allocator *alloc = tp_gbm_allocator_create(renderer_fd,
				GBM_BO_USE_RENDERING);
			if (alloc) {
				tam_log_info("allocator: tam gbm (rendering, renderer fd)");
				return alloc;
			}
			tam_log_error("tam gbm allocator: failed on renderer fd %d",
				renderer_fd);
			return NULL;
		}
	}

	/* No DMABUF fd: deterministic own SHM allocator (P6 0.7.54),
	 * replacing wlroots autocreate probing. Our renderer textures
	 * data-pointer buffers by upload (arch/renderer.md). */
	tam_log_info("allocator: tam shm (non-DMABUF backend/renderer)");
	return tp_shm_allocator_create();
}
