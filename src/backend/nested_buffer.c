/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "nested_private.h"

/* --- buffer cache (SHM import through the parent wl_shm) --- */

static void nested_buf_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_nested_buffer *buffer = tp_container_of(addon, buffer, addon);
	tp_hw_addon_finish(&buffer->addon);
	buffer->has_addon = false;
}

static const struct tp_hw_addon_interface nested_buf_addon_impl = {
	.name = "tp_nested_buffer",
	.destroy = nested_buf_addon_destroy,
};

void tp_nested_destroy_buffer(struct tp_nested_buffer *buffer) {
	if (!buffer)
		return;
	if (buffer->has_addon) {
		tp_hw_addon_finish(&buffer->addon);
		buffer->has_addon = false;
	}
	tp_list_remove(&buffer->buffer_destroy.link);
	tp_list_remove(&buffer->link);
	if (buffer->backend && buffer->backend->wire &&
			buffer->wl_buffer_id != 0u) {
		tp_nested_wire_send(buffer->backend, buffer->wl_buffer_id, 0u,
			NULL, 0u);
		tp_nested_wire_remove_object(buffer->backend,
			buffer->wl_buffer_id);
	}
	if (!buffer->released)
		tp_hw_buffer_unlock(buffer->buffer);
	free(buffer);
}

void tp_nested_buffer_release(struct tp_nested_buffer *buffer) {
	if (buffer->released)
		return;
	buffer->released = true;
	tp_hw_buffer_unlock(buffer->buffer);
}

static void buffer_handle_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_nested_buffer *buffer =
		tp_container_of(listener, buffer, buffer_destroy);
	tp_nested_destroy_buffer(buffer);
}

bool tp_nested_test_shm_buffer(struct tp_nested_backend *backend,
	struct tp_hw_buffer *tp_hw_buffer) {
	struct tp_buffer view;
	/* Client SHM buffers report their format but have no fd to share. */
	if (!tp_buffer_resolve(tp_hw_buffer, &view) || !view.has_shm ||
			view.shm.fd < 0)
		return false;
	return tp_nested_shm_format_supported(backend, view.shm.format);
}

struct tp_nested_buffer *tp_nested_get_or_create_buffer(
	struct tp_nested_backend *backend, struct tp_hw_buffer *tp_hw_buffer) {
	/* O(1) addon fast path (0.7.59). */
	struct tp_hw_addon *addon = tp_hw_addon_find(&tp_hw_buffer->addons, backend,
		&nested_buf_addon_impl);
	if (addon) {
		struct tp_nested_buffer *hit = tp_container_of(addon, hit, addon);
		if (hit->released) {
			hit->released = false;
			tp_hw_buffer_lock(tp_hw_buffer);
			return hit;
		}
	}
	struct tp_nested_buffer *buffer;
	tp_list_for_each(buffer, &backend->buffers, link) {
		if (buffer->buffer == tp_hw_buffer && buffer->released) {
			buffer->released = false;
			tp_hw_buffer_lock(tp_hw_buffer);
			return buffer;
		}
	}

	/* Single tp_buffer_resolve() on cache miss (0.7.59). */
	struct tp_buffer view;
	if (!tp_buffer_resolve(tp_hw_buffer, &view) || !view.has_shm ||
			!tp_nested_shm_format_supported(backend, view.shm.format))
		return NULL;
	struct tp_hw_shm_attributes shm = view.shm;
	if (shm.fd < 0 || shm.width <= 0 || shm.height <= 0 ||
			shm.stride <= 0 || shm.offset < 0)
		return NULL;
	uint64_t pixels = (uint64_t)shm.stride * (uint64_t)shm.height;
	uint64_t total = (uint64_t)shm.offset + pixels;
	if (pixels == 0u || total > (uint64_t)INT32_MAX)
		return NULL;

	buffer = calloc(1, sizeof(*buffer));
	if (!buffer)
		return NULL;
	buffer->backend = backend;
	uint32_t shm_version = tp_nested_parent_version(backend,
		backend->shm_id);
	/* Allocate pool_id before wl_buffer_id so new_id values arrive at the
	 * host in strictly matching wire order (create_pool then create_buffer). */
	uint32_t pool_id = tp_nested_wire_new_object(backend,
		&tam_wire_shm_pool_interface, shm_version, NULL);
	buffer->wl_buffer_id = tp_nested_wire_new_object(backend,
		&tam_wire_buffer_interface, shm_version, buffer);
	bool ok = buffer->wl_buffer_id != 0u && pool_id != 0u;
	if (ok) {
		union tam_wire_arg pargs[3];
		pargs[0].n = pool_id;
		pargs[1].h = shm.fd; /* wire layer dups; caller keeps its fd */
		pargs[2].i = (int32_t)total;
		ok = tp_nested_wire_send(backend, backend->shm_id, 0u,
			pargs, 3u) == 0;
	}
	if (ok) {
		union tam_wire_arg bargs[6];
		bargs[0].n = buffer->wl_buffer_id;
		bargs[1].i = shm.offset;
		bargs[2].i = (int32_t)shm.width;
		bargs[3].i = (int32_t)shm.height;
		bargs[4].i = (int32_t)shm.stride;
		bargs[5].u = tp_nested_drm_to_wl_shm(shm.format);
		ok = tp_nested_wire_send(backend, pool_id, 0u, bargs, 6u) == 0;
	}
	if (ok)
		ok = tp_nested_wire_send(backend, pool_id, 1u /* destroy */,
			NULL, 0u) == 0;
	if (pool_id != 0u)
		tp_nested_wire_remove_object(backend, pool_id);
	if (!ok) {
		if (buffer->wl_buffer_id != 0u)
			tp_nested_wire_remove_object(backend,
				buffer->wl_buffer_id);
		free(buffer);
		return NULL;
	}

	buffer->buffer = tp_hw_buffer_lock(tp_hw_buffer);
	tp_list_insert(&backend->buffers, &buffer->link);
	buffer->buffer_destroy.notify = buffer_handle_destroy;
	tp_signal_add(&tp_hw_buffer->events.destroy, &buffer->buffer_destroy);
	if (!tp_hw_addon_find(&tp_hw_buffer->addons, backend, &nested_buf_addon_impl)) {
		tp_hw_addon_init(&buffer->addon, &tp_hw_buffer->addons, backend,
			&nested_buf_addon_impl);
		buffer->has_addon = true;
	}
	return buffer;
}
