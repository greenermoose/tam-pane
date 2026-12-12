/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_BUFFER_H
#define TAM_PANE_BUFFER_H

#include <stdbool.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_buffer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/*
 * Native buffer view (P6 0.7.56). A tp_buffer is a stack value, never a
 * heap object: tp_buffer_resolve() calls the wlroots DMABUF/SHM getters
 * once and caches the attributes by value, so hot consumers (EGL import,
 * KMS framebuffer import, nested SHM upload) read plain fields instead
 * of virtual getter calls per use. Attributes are immutable for a
 * buffer's lifetime (wlroots contract), so the cache cannot go stale.
 * Lock/drop lifetime stays with struct wlr_buffer until the native
 * buffer cutover in 0.8.3; tp_buffer_lock/unlock/drop forward to it.
 * Decisions and the rejected typed-slot cache: arch/backend.md.
 */
struct tp_buffer {
	struct tp_hw_buffer *wlr;
	int width, height;
	uint32_t caps; /* WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_SHM */
	bool has_dmabuf;
	struct tp_hw_dmabuf_attributes dmabuf;
	bool has_shm;
	struct tp_hw_shm_attributes shm;
};

/* Fill *out from buf. False only when buf or out is NULL. Zero heap. */
bool tp_buffer_resolve(struct tp_hw_buffer *buf, struct tp_buffer *out);

/* Lock/release-forwarding wrappers (NULL-safe no-ops). */
struct tp_hw_buffer *tp_buffer_lock(struct tp_hw_buffer *buf);
void tp_buffer_unlock(struct tp_hw_buffer *buf);
void tp_buffer_drop(struct tp_hw_buffer *buf);

#endif
