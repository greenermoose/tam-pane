/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Direct Mesa libgbm DMABUF allocator implementing struct wlr_allocator
 * behind TAM_PANE_ALLOCATOR=wlr|tam (P6 0.7.3). */
#include "tam-pane/allocator.h"
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <unistd.h>
#include <wlr/backend.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/dmabuf.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>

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
	struct wlr_buffer base;
	struct tp_gbm_dev *dev;
	struct gbm_bo *bo;
	struct wlr_dmabuf_attributes attribs;
};

static const struct wlr_buffer_impl tp_gbm_buffer_impl;

static struct tp_gbm_buffer *buffer_from_wlr(struct wlr_buffer *wlr_buf) {
	if (!wlr_buf || wlr_buf->impl != &tp_gbm_buffer_impl)
		return NULL;
	struct tp_gbm_buffer *buf = wl_container_of(wlr_buf, buf, base);
	return buf;
}

static void buffer_destroy(struct wlr_buffer *wlr_buf) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf)
		return;
	wlr_buffer_finish(&buf->base);
	for (int i = 0; i < buf->attribs.n_planes && i < WLR_DMABUF_MAX_PLANES; ++i) {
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

static bool buffer_get_dmabuf(struct wlr_buffer *wlr_buf,
	struct wlr_dmabuf_attributes *attribs) {
	struct tp_gbm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !attribs)
		return false;
	*attribs = buf->attribs;
	return true;
}

static const struct wlr_buffer_impl tp_gbm_buffer_impl = {
	.destroy = buffer_destroy,
	.get_dmabuf = buffer_get_dmabuf,
};

/* ---- wlr_allocator backed by Mesa libgbm ---- */

struct tp_gbm_allocator {
	struct wlr_allocator base;
	struct tp_gbm_dev *dev;
	uint32_t bo_usage;
};

static const struct wlr_allocator_interface tp_gbm_allocator_impl;

static struct tp_gbm_allocator *allocator_from_wlr(
	struct wlr_allocator *wlr_alloc) {
	if (!wlr_alloc || wlr_alloc->impl != &tp_gbm_allocator_impl)
		return NULL;
	struct tp_gbm_allocator *alloc = wl_container_of(wlr_alloc, alloc, base);
	return alloc;
}

bool tp_allocator_is_tam(const struct wlr_allocator *alloc) {
	return alloc && alloc->impl == &tp_gbm_allocator_impl;
}

static bool export_dmabuf(struct tp_gbm_dev *dev, struct gbm_bo *bo,
	int width, int height, uint32_t format, bool used_explicit_mod,
	bool used_linear, struct wlr_dmabuf_attributes *out) {
	memset(out, 0, sizeof(*out));
	for (int i = 0; i < WLR_DMABUF_MAX_PLANES; ++i)
		out->fd[i] = -1;

	int n_planes = dev->ops.bo_get_plane_count(dev->ops_ctx, bo);
	if (n_planes < 1 || n_planes > WLR_DMABUF_MAX_PLANES) {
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

static struct wlr_buffer *allocator_create_buffer(
	struct wlr_allocator *wlr_alloc, int width, int height,
	const struct wlr_drm_format *format) {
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

	wlr_buffer_init(&buf->base, &tp_gbm_buffer_impl, width, height);
	buf->dev = dev;
	dev_ref(dev);
	buf->bo = bo;
	return &buf->base;
}

static void allocator_destroy(struct wlr_allocator *wlr_alloc) {
	struct tp_gbm_allocator *alloc = allocator_from_wlr(wlr_alloc);
	if (!alloc)
		return;
	dev_unref(alloc->dev);
	free(alloc);
}

static const struct wlr_allocator_interface tp_gbm_allocator_impl = {
	.create_buffer = allocator_create_buffer,
	.destroy = allocator_destroy,
};

struct wlr_allocator *tp_gbm_allocator_create_with_ops(int drm_fd,
	uint32_t bo_usage, const struct tp_gbm_ops *ops, void *ops_ctx) {
	if (drm_fd < 0 || !ops || !ops->dup_fd || !ops->close_fd ||
		!ops->device_create || !ops->device_destroy || !ops->bo_create ||
		!ops->bo_destroy || !ops->bo_get_plane_count || !ops->bo_get_modifier ||
		!ops->bo_get_stride_for_plane || !ops->bo_get_offset ||
		!ops->bo_get_fd_for_plane)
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

	wlr_allocator_init(&alloc->base, &tp_gbm_allocator_impl,
		WLR_BUFFER_CAP_DMABUF);
	alloc->dev = dev;
	alloc->bo_usage = bo_usage;
	return &alloc->base;
}

struct wlr_allocator *tp_gbm_allocator_create(int drm_fd, uint32_t bo_usage) {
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
	if (strcmp(choice, "wlr") == 0)
		return true;
	tam_log_error("unknown TAM_PANE_ALLOCATOR='%s' (expected 'tam' or 'wlr')",
		choice);
	return false;
}

struct wlr_allocator *tp_allocator_create(struct wlr_backend *backend,
	struct wlr_renderer *renderer) {
	bool use_tam = false;
	if (!tp_allocator_env_valid(&use_tam))
		return NULL;
	if (!backend || !renderer)
		return NULL;

	if (!use_tam) {
		struct wlr_allocator *alloc = wlr_allocator_autocreate(backend, renderer);
		if (alloc)
			tam_log_info("allocator: wlr");
		return alloc;
	}

	uint32_t caps = backend->buffer_caps & renderer->render_buffer_caps;
	if (caps & WLR_BUFFER_CAP_DMABUF) {
		int backend_fd = wlr_backend_get_drm_fd(backend);
		if (backend_fd >= 0) {
			struct wlr_allocator *alloc = tp_gbm_allocator_create(backend_fd,
				GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
			if (alloc) {
				tam_log_info("allocator: tam gbm (scanout+rendering, backend fd)");
				return alloc;
			}
			tam_log_error("tam gbm allocator: failed on DRM backend fd %d",
				backend_fd);
			return NULL;
		}
		int renderer_fd = wlr_renderer_get_drm_fd(renderer);
		if (renderer_fd >= 0) {
			struct wlr_allocator *alloc = tp_gbm_allocator_create(renderer_fd,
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

	tam_log_info("allocator: wlr fallback (no DMABUF/DRM fd for tam gbm)");
	return wlr_allocator_autocreate(backend, renderer);
}
