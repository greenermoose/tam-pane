/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_CAPTURE_EGL_H
#define TP_WIRE_CAPTURE_EGL_H

#include "tam-pane/wire/capture.h"

struct wlr_buffer;
struct wlr_renderer;
struct wlr_texture;

struct tp_capture_egl_sample {
	struct wlr_renderer *renderer;
	struct wlr_buffer *source;
	struct wlr_texture *texture;
	void *readback;
	uint32_t format;
	bool mapped;
};

/* Wrap a compositor-owned image from tam-pane's EGL renderer. The host
 * selects the normal or cursor-painted image before calling this. */
struct tp_wire_capture_sample tp_capture_egl_sample_init(struct tp_capture_egl_sample *,
	struct wlr_renderer *, struct wlr_buffer *, enum tp_wire_capture_mode,
	struct timespec);
void tp_capture_egl_sample_finish(struct tp_capture_egl_sample *);

#endif
