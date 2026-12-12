/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Buffers, allocators, DRM format sets and addons (0.8.29).
 * A buffer is freed when it is dropped by its producer and its last lock
 * is released. Release listeners run with a temporary lock held, so they
 * may relock or drop the buffer. See arch/platform.md. */
#pragma once
#include <sys/types.h>
#include "tam-pane/platform/events.h"
struct tp_hw_addon;
struct tp_hw_addon_interface {
	const char *name;
	void (*destroy)(struct tp_hw_addon *);
};
struct tp_hw_addon {
	struct tp_list link;
	const void *owner;
	const struct tp_hw_addon_interface *impl;
};
void tp_hw_addon_init(struct tp_hw_addon *, struct tp_list *, const void *, const struct tp_hw_addon_interface *);
struct tp_hw_addon *tp_hw_addon_find(struct tp_list *, const void *, const struct tp_hw_addon_interface *);
void tp_hw_addon_finish(struct tp_hw_addon *);
void tp_detach_all(struct tp_list *);

struct tp_hw_drm_format {
	uint32_t format;
	size_t len, capacity;
	uint64_t *modifiers;
};
struct tp_hw_drm_format_set {
	struct tp_hw_drm_format *formats;
	size_t len, capacity;
};
const struct tp_hw_drm_format *tp_hw_drm_format_set_get(const struct tp_hw_drm_format_set *, uint32_t);
bool tp_hw_drm_format_set_has(const struct tp_hw_drm_format_set *, uint32_t, uint64_t);
bool tp_hw_drm_format_set_add(struct tp_hw_drm_format_set *, uint32_t, uint64_t);
void tp_hw_drm_format_finish(struct tp_hw_drm_format *);
void tp_hw_drm_format_set_finish(struct tp_hw_drm_format_set *);

#define TP_HW_DMABUF_MAX_PLANES 4
struct tp_hw_dmabuf_attributes {
	int width, height, n_planes;
	uint32_t format;
	uint64_t modifier;
	int fd[4];
	uint32_t offset[4], stride[4];
};
struct tp_hw_shm_attributes {
	int fd, width, height;
	uint32_t format;
	off_t offset;
	size_t stride;
};
enum { TP_HW_BUFFER_CAP_DATA_PTR = 1, TP_HW_BUFFER_CAP_DMABUF = 2, TP_HW_BUFFER_CAP_SHM = 4 };
enum { TP_HW_BUFFER_DATA_PTR_ACCESS_READ = 1, TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE = 2 };
struct tp_hw_buffer {
	const struct tp_hw_buffer_impl *impl;
	int width, height;
	unsigned locks;
	bool dropped, mapped;
	struct tp_list addons;
	struct { struct tp_signal destroy, release; } events;
};
struct tp_hw_buffer_impl {
	void (*destroy)(struct tp_hw_buffer *);
	bool (*get_dmabuf)(struct tp_hw_buffer *, struct tp_hw_dmabuf_attributes *);
	bool (*get_shm)(struct tp_hw_buffer *, struct tp_hw_shm_attributes *);
	bool (*begin_data_ptr_access)(struct tp_hw_buffer *, uint32_t, void **, uint32_t *, size_t *);
	void (*end_data_ptr_access)(struct tp_hw_buffer *);
};
struct tp_hw_allocator {
	const struct tp_hw_allocator_interface *impl;
	uint32_t buffer_caps;
	struct { struct tp_signal destroy; } events;
};
struct tp_hw_allocator_interface {
	struct tp_hw_buffer *(*create_buffer)(struct tp_hw_allocator *, int, int, const struct tp_hw_drm_format *);
	void (*destroy)(struct tp_hw_allocator *);
};
void tp_hw_allocator_init(struct tp_hw_allocator *, const struct tp_hw_allocator_interface *, uint32_t);
void tp_hw_allocator_destroy(struct tp_hw_allocator *);
struct tp_hw_buffer *tp_hw_allocator_create_buffer(struct tp_hw_allocator *, int, int, const struct tp_hw_drm_format *);
void tp_hw_buffer_init(struct tp_hw_buffer *, const struct tp_hw_buffer_impl *, int, int);
void tp_hw_buffer_finish(struct tp_hw_buffer *);
struct tp_hw_buffer *tp_hw_buffer_lock(struct tp_hw_buffer *);
void tp_hw_buffer_unlock(struct tp_hw_buffer *);
void tp_hw_buffer_drop(struct tp_hw_buffer *);
bool tp_hw_buffer_get_dmabuf(struct tp_hw_buffer *, struct tp_hw_dmabuf_attributes *);
bool tp_hw_buffer_get_shm(struct tp_hw_buffer *, struct tp_hw_shm_attributes *);
bool tp_hw_buffer_begin_data_ptr_access(struct tp_hw_buffer *, uint32_t, void **, uint32_t *, size_t *);
void tp_hw_buffer_end_data_ptr_access(struct tp_hw_buffer *);
bool tp_hw_buffer_is_opaque(struct tp_hw_buffer *);
