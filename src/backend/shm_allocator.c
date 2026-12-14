/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own SHM allocator (P6 0.7.54) implementing struct wlr_allocator,
 * replacing wlr_allocator_autocreate's SHM branch and the undeclared
 * wlr_shm_allocator_create fallback. Buffers are memfd-backed and
 * mmap'ed MAP_SHARED, so the data-pointer view and the get_shm fd
 * alias the same storage, exactly as wlroots' SHM allocator does
 * (render/allocator/shm.c, MIT). Only packed single-pixel-block
 * formats are supported, with the table from our own egl_format.c
 * plus the other packed wl_shm formats a remote can advertise.
 * Buffer sizes and strides are overflow-checked. See arch/renderer.md. */
#define _GNU_SOURCE
#include "tam-pane/allocator.h"

#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <tam.h>
#include <unistd.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* Bytes per pixel for supported packed formats, 0 when unsupported. */
static int format_bpp(uint32_t format) {
	switch (format) {
	case DRM_FORMAT_ARGB8888:
	case DRM_FORMAT_XRGB8888:
	case DRM_FORMAT_XBGR8888:
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_BGRX8888:
	case DRM_FORMAT_RGBX8888:
	case DRM_FORMAT_XBGR2101010:
	case DRM_FORMAT_ABGR2101010:
	case DRM_FORMAT_XRGB2101010:
	case DRM_FORMAT_ARGB2101010:
		return 4;
	case DRM_FORMAT_BGR888:
	case DRM_FORMAT_RGB888:
		return 3;
	case DRM_FORMAT_RGBX4444:
	case DRM_FORMAT_RGBA4444:
	case DRM_FORMAT_RGBX5551:
	case DRM_FORMAT_RGBA5551:
	case DRM_FORMAT_RGB565:
	case DRM_FORMAT_BGR565:
		return 2;
	case DRM_FORMAT_BGR161616F:
	case DRM_FORMAT_BGR161616:
		return 6;
	case DRM_FORMAT_XBGR16161616F:
	case DRM_FORMAT_ABGR16161616F:
	case DRM_FORMAT_XBGR16161616:
	case DRM_FORMAT_ABGR16161616:
		return 8;
	default:
		return 0;
	}
}

struct tp_shm_buffer {
	struct tp_hw_buffer base;
	struct tp_hw_shm_attributes shm;
	void *data;
	size_t size;
	int fd;
};

static const struct tp_hw_buffer_impl tp_shm_buffer_impl;

static struct tp_shm_buffer *buffer_from_wlr(struct tp_hw_buffer *wlr_buf) {
	if (!wlr_buf || wlr_buf->impl != &tp_shm_buffer_impl)
		return NULL;
	struct tp_shm_buffer *buf = tp_container_of(wlr_buf, buf, base);
	return buf;
}

static void buffer_destroy(struct tp_hw_buffer *wlr_buf) {
	struct tp_shm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf)
		return;
	tp_hw_buffer_finish(&buf->base);
	if (buf->data && buf->data != MAP_FAILED)
		munmap(buf->data, buf->size);
	if (buf->fd >= 0)
		close(buf->fd);
	free(buf);
}

static bool buffer_get_shm(struct tp_hw_buffer *wlr_buf,
		struct tp_hw_shm_attributes *shm) {
	struct tp_shm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !shm)
		return false;
	*shm = buf->shm;
	return true;
}

static bool buffer_begin_data_ptr_access(struct tp_hw_buffer *wlr_buf,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct tp_shm_buffer *buf = buffer_from_wlr(wlr_buf);
	if (!buf || !data || !format || !stride)
		return false;
	*data = buf->data;
	*format = buf->shm.format;
	*stride = (size_t)buf->shm.stride;
	return true;
}

static void buffer_end_data_ptr_access(struct tp_hw_buffer *wlr_buf) {
	(void)wlr_buf; /* MAP_SHARED mapping needs no sync step. */
}

static const struct tp_hw_buffer_impl tp_shm_buffer_impl = {
	.destroy = buffer_destroy,
	.get_shm = buffer_get_shm,
	.begin_data_ptr_access = buffer_begin_data_ptr_access,
	.end_data_ptr_access = buffer_end_data_ptr_access,
};

struct tp_shm_allocator {
	struct tp_hw_allocator base;
};

static const struct tp_hw_allocator_interface tp_shm_allocator_impl;

static struct tp_shm_allocator *allocator_from_wlr(
		struct tp_hw_allocator *wlr_alloc) {
	if (!wlr_alloc || wlr_alloc->impl != &tp_shm_allocator_impl)
		return NULL;
	struct tp_shm_allocator *alloc = tp_container_of(wlr_alloc, alloc, base);
	return alloc;
}

static struct tp_hw_buffer *allocator_create_buffer(
		struct tp_hw_allocator *wlr_alloc, int width, int height,
		const struct tp_hw_drm_format *format) {
	struct tp_shm_allocator *alloc = allocator_from_wlr(wlr_alloc);
	if (!alloc || !format || width <= 0 || height <= 0)
		return NULL;
	int bpp = format_bpp(format->format);
	if (bpp == 0) {
		tam_log_error("tam shm allocator: unsupported format 0x%08x",
			format->format);
		return NULL;
	}
	if ((size_t)width > (size_t)INT_MAX / (size_t)bpp) {
		tam_log_error("tam shm allocator: width %d overflows stride", width);
		return NULL;
	}
	size_t stride = (size_t)width * (size_t)bpp;
	if (stride > (size_t)INT_MAX ||
			(size_t)height > SIZE_MAX / stride) {
		tam_log_error("tam shm allocator: %dx%d overflows size",
			width, height);
		return NULL;
	}
	size_t size = stride * (size_t)height;

	struct tp_shm_buffer *buf = calloc(1, sizeof(*buf));
	if (!buf)
		return NULL;
	buf->fd = memfd_create("tam-pane-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (buf->fd < 0) {
		tam_log_error("tam shm allocator: memfd_create failed");
		free(buf);
		return NULL;
	}
	int rc;
	do {
		rc = ftruncate(buf->fd, (off_t)size);
	} while (rc < 0 && errno == EINTR);
	if (rc != 0) {
		close(buf->fd);
		free(buf);
		return NULL;
	}
	/* Best-effort shrink seal so a peer cannot cause SIGBUS. */
	(void)fcntl(buf->fd, F_ADD_SEALS, F_SEAL_SHRINK);
	buf->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED,
		buf->fd, 0);
	if (buf->data == MAP_FAILED) {
		tam_log_error("tam shm allocator: mmap failed");
		close(buf->fd);
		free(buf);
		return NULL;
	}
	buf->size = size;
	buf->shm.fd = buf->fd;
	buf->shm.format = format->format;
	buf->shm.width = width;
	buf->shm.height = height;
	buf->shm.stride = (int)stride;
	buf->shm.offset = 0;
	tp_hw_buffer_init(&buf->base, &tp_shm_buffer_impl, width, height);
	return &buf->base;
}

static void allocator_destroy(struct tp_hw_allocator *wlr_alloc) {
	struct tp_shm_allocator *alloc = allocator_from_wlr(wlr_alloc);
	free(alloc);
}

static const struct tp_hw_allocator_interface tp_shm_allocator_impl = {
	.create_buffer = allocator_create_buffer,
	.destroy = allocator_destroy,
};

struct tp_hw_allocator *tp_shm_allocator_create(void) {
	struct tp_shm_allocator *alloc = calloc(1, sizeof(*alloc));
	if (!alloc)
		return NULL;
	tp_hw_allocator_init(&alloc->base, &tp_shm_allocator_impl,
		TP_HW_BUFFER_CAP_DATA_PTR | TP_HW_BUFFER_CAP_SHM);
	return &alloc->base;
}
