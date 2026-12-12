/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native buffer view (P6 0.7.56): resolve-once attribute cache over
 * struct wlr_buffer. See include/tam-pane/buffer.h and arch/backend.md. */
#include "tam-pane/buffer.h"
#include <string.h>

bool tp_buffer_resolve(struct tp_hw_buffer *buf, struct tp_buffer *out) {
	if (!buf || !out)
		return false;
	memset(out, 0, sizeof(*out));
	out->wlr = buf;
	out->width = buf->width;
	out->height = buf->height;
	out->has_dmabuf = tp_hw_buffer_get_dmabuf(buf, &out->dmabuf);
	if (out->has_dmabuf)
		out->caps |= TP_HW_BUFFER_CAP_DMABUF;
	out->has_shm = tp_hw_buffer_get_shm(buf, &out->shm);
	if (out->has_shm)
		out->caps |= TP_HW_BUFFER_CAP_SHM;
	return true;
}

struct tp_hw_buffer *tp_buffer_lock(struct tp_hw_buffer *buf) {
	return buf ? tp_hw_buffer_lock(buf) : NULL;
}

void tp_buffer_unlock(struct tp_hw_buffer *buf) {
	if (buf)
		tp_hw_buffer_unlock(buf);
}

void tp_buffer_drop(struct tp_hw_buffer *buf) {
	if (buf)
		tp_hw_buffer_drop(buf);
}
