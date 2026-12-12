/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_CAPTURE_EGL_H
#define TP_WIRE_CAPTURE_EGL_H

#include "tam-pane/wire/capture.h"

struct tp_hw_buffer;
struct tp_hw_renderer;
struct tp_hw_texture;

struct tp_capture_egl_sample {
	struct tp_hw_renderer *renderer;
	struct tp_hw_buffer *source;
	struct tp_hw_texture *texture;
	void *readback;
	uint32_t format;
	bool mapped;
};

/* Wrap a compositor-owned image from tam-pane's EGL renderer. The host
 * selects the normal or cursor-painted image before calling this. */
struct tp_wire_capture_sample tp_capture_egl_sample_init(struct tp_capture_egl_sample *,
	struct tp_hw_renderer *, struct tp_hw_buffer *, enum tp_wire_capture_mode,
	struct timespec);
void tp_capture_egl_sample_finish(struct tp_capture_egl_sample *);

#endif
