/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/storage.h"
#include <assert.h>
#include <stdlib.h>
#include <drm/drm_fourcc.h>
void tp_hw_addon_init(struct tp_hw_addon *a, struct tp_list *list,
		const void *owner, const struct tp_hw_addon_interface *impl) {
	a->owner = owner;
	a->impl = impl;
	tp_list_insert(list, &a->link);
}
struct tp_hw_addon *tp_hw_addon_find(struct tp_list *list, const void *owner,
		const struct tp_hw_addon_interface *impl) {
	struct tp_hw_addon *a;
	tp_list_for_each(a, list, link)
		if (owner == a->owner && impl == a->impl)
			return a;
	return NULL;
}
void tp_hw_addon_finish(struct tp_hw_addon *a) {
	tp_list_remove(&a->link);
}
void tp_detach_all(struct tp_list *list) {
	while (!tp_list_empty(list)) {
		struct tp_hw_addon *a = tp_container_of(list->next, a, link);
		a->impl->destroy(a);
	}
}
const struct tp_hw_drm_format *tp_hw_drm_format_set_get(const struct tp_hw_drm_format_set *s, uint32_t id) {
	for (size_t i = 0; s && i < s->len; ++i)
		if (s->formats[i].format == id)
			return &s->formats[i];
	return NULL;
}
bool tp_hw_drm_format_set_has(const struct tp_hw_drm_format_set *s, uint32_t id, uint64_t mod) {
	const struct tp_hw_drm_format *f = tp_hw_drm_format_set_get(s, id);
	for (size_t i = 0; f && i < f->len; ++i)
		if (f->modifiers[i] == mod)
			return true;
	return false;
}
static void *grow(void *old, size_t *cap, size_t size) {
	if (*cap > SIZE_MAX / size / 2)
		return NULL;
	size_t n = *cap ? *cap * 2 : 4;
	void *p = realloc(old, n * size);
	if (p)
		*cap = n;
	return p;
}
bool tp_hw_drm_format_set_add(struct tp_hw_drm_format_set *s, uint32_t id, uint64_t mod) {
	size_t i = 0;
	while (i < s->len && s->formats[i].format != id)
		i++;
	if (i == s->len) {
		if (s->len == s->capacity) {
			void *p = grow(s->formats, &s->capacity, sizeof(*s->formats));
			if (!p)
				return false;
			s->formats = p;
		}
		s->formats[i] = (struct tp_hw_drm_format){.format = id};
	}
	struct tp_hw_drm_format *f = &s->formats[i];
	for (size_t j = 0; j < f->len; ++j)
		if (f->modifiers[j] == mod)
			return true;
	if (f->len == f->capacity) {
		void *p = grow(f->modifiers, &f->capacity, sizeof(*f->modifiers));
		if (!p)
			return false;
		f->modifiers = p;
	}
	f->modifiers[f->len++] = mod;
	if (i == s->len)
		s->len++;
	return true;
}
void tp_hw_drm_format_finish(struct tp_hw_drm_format *f) {
	free(f->modifiers);
	*f = (struct tp_hw_drm_format){0};
}
void tp_hw_drm_format_set_finish(struct tp_hw_drm_format_set *s) {
	for (size_t i = 0; i < s->len; ++i)
		tp_hw_drm_format_finish(&s->formats[i]);
	free(s->formats);
	*s = (struct tp_hw_drm_format_set){0};
}
void tp_hw_allocator_init(struct tp_hw_allocator *a, const struct tp_hw_allocator_interface *impl, uint32_t caps) {
	a->impl = impl;
	a->buffer_caps = caps;
	tp_signal_init(&a->events.destroy);
}
void tp_hw_allocator_destroy(struct tp_hw_allocator *a) {
	if (a) {
		tp_signal_emit_mutable(&a->events.destroy, a);
		a->impl->destroy(a);
	}
}
struct tp_hw_buffer *tp_hw_allocator_create_buffer(struct tp_hw_allocator *a, int w, int h,
		const struct tp_hw_drm_format *f) {
	return a->impl->create_buffer(a, w, h, f);
}
void tp_hw_buffer_init(struct tp_hw_buffer *b, const struct tp_hw_buffer_impl *impl, int w, int h) {
	*b = (struct tp_hw_buffer){.impl = impl, .width = w, .height = h};
	tp_list_init(&b->addons);
	tp_signal_init(&b->events.release);
	tp_signal_init(&b->events.destroy);
}
void tp_hw_buffer_finish(struct tp_hw_buffer *b) {
	assert(!b->locks && !b->mapped);
	tp_signal_emit_mutable(&b->events.destroy, NULL);
	tp_detach_all(&b->addons);
}
struct tp_hw_buffer *tp_hw_buffer_lock(struct tp_hw_buffer *b) {
	if (b)
		b->locks++;
	return b;
}
void tp_hw_buffer_unlock(struct tp_hw_buffer *b) {
	if (!b)
		return;
	assert(b->locks);
	if (--b->locks)
		return;
	/* Hold a reference while release listeners can drop or reacquire. */
	b->locks++;
	tp_signal_emit_mutable(&b->events.release, NULL);
	if (!--b->locks && b->dropped)
		b->impl->destroy(b);
}
void tp_hw_buffer_drop(struct tp_hw_buffer *b) {
	if (!b)
		return;
	assert(!b->dropped);
	b->dropped = true;
	if (!b->locks)
		b->impl->destroy(b);
}
bool tp_hw_buffer_get_dmabuf(struct tp_hw_buffer *b, struct tp_hw_dmabuf_attributes *out) {
	return b->impl->get_dmabuf && b->impl->get_dmabuf(b, out);
}
bool tp_hw_buffer_get_shm(struct tp_hw_buffer *b, struct tp_hw_shm_attributes *out) {
	return b->impl->get_shm && b->impl->get_shm(b, out);
}
bool tp_hw_buffer_begin_data_ptr_access(struct tp_hw_buffer *b, uint32_t flags, void **data,
		uint32_t *fmt, size_t *stride) {
	if (b->mapped || !b->impl->begin_data_ptr_access)
		return false;
	return b->mapped = b->impl->begin_data_ptr_access(b, flags, data, fmt, stride);
}
void tp_hw_buffer_end_data_ptr_access(struct tp_hw_buffer *b) {
	assert(b->mapped);
	b->impl->end_data_ptr_access(b);
	b->mapped = false;
}
bool tp_hw_buffer_is_opaque(struct tp_hw_buffer *b) {
	struct tp_hw_dmabuf_attributes dm;
	struct tp_hw_shm_attributes shm;
	uint32_t f = tp_hw_buffer_get_dmabuf(b, &dm) ? dm.format :
		tp_hw_buffer_get_shm(b, &shm) ? shm.format : 0;
	return f == DRM_FORMAT_XRGB8888 || f == DRM_FORMAT_XBGR8888 ||
		f == DRM_FORMAT_RGB565 || f == DRM_FORMAT_XRGB2101010 || f == DRM_FORMAT_XBGR2101010;
}
