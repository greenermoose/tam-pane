/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_CAPTURE_H
#define TP_WIRE_CAPTURE_H

#include "tam-pane/wire/surface.h"

struct tp_wire_window;
struct tp_wire_capture;

struct tp_wire_capture_box {
	int32_t x, y, width, height;
};

enum tp_wire_capture_mode {
	TP_WIRE_CAPTURE_CONTENT,
	TP_WIRE_CAPTURE_PAINT_CURSOR,
	TP_WIRE_CAPTURE_CURSOR,
};

struct tp_wire_capture_options {
	void *data;
	/* Same renderer device as the linux-dmabuf global. The formats
	 * must be renderable, not merely sampleable. Copied on enable. */
	dev_t device;
	const struct tp_wire_dmabuf_format *formats;
	size_t format_count;
	/* Defer sampling and dispatch until this callback returns. */
	void (*request)(struct tp_wire_capture *, enum tp_wire_capture_mode, void *);
};

struct tp_wire_capture_sample {
	int32_t width, height;
	struct timespec timestamp;
	void *data;
	/* Return a borrowed top-down image of the configured source format.
	 * Called at most once per sample, only if a SHM copy needs pixels. */
	const void *(*read_shm)(void *, size_t *stride);
	/* Copy from src into dst, clipping to damage in destination pixels.
	 * The source must be compositor-owned storage independent of dst.
	 * Honor DMA-BUF implicit synchronization. Return an owned sync-file
	 * fd, or leave it at -1 if all GPU writes have completed. Failure
	 * after GPU submission must still return a fence or drain writes. */
	bool (*copy_dmabuf)(void *, const struct tp_wire_dmabuf *dst,
		const struct tp_wire_capture_box *src,
		const struct tp_wire_capture_box *damage, int *fence_fd);
	/* Optional source-storage pin spanning a submitted GPU job. */
	void *(*pin)(void *);
	void (*unpin)(void *);
};

bool tp_wire_capture_enable(struct tp_wire_display *,
	const struct tp_wire_capture_options *);

/* The handles belong to the display. Output and mapped window retirement
 * invalidate them. The host can call these after publishing core state. */
struct tp_wire_capture *tp_wire_capture_output(struct tp_wire_output *);
struct tp_wire_capture *tp_wire_capture_window(struct tp_wire_window *);

/* Dimensions are untransformed buffer pixels. Zero dimensions withdraw
 * the mode. The host may publish both content modes with matching geometry
 * and independent damage. Output cursors use transformed position and
 * untransformed hotspot. Samples and damage run on the display thread. */
bool tp_wire_capture_configure(struct tp_wire_capture *, enum tp_wire_capture_mode,
	int32_t width, int32_t height, uint32_t transform, bool dma_targets);
void tp_wire_capture_cursor(struct tp_wire_capture *, bool visible,
	int32_t x, int32_t y, int32_t hotspot_x, int32_t hotspot_y);
void tp_wire_capture_damage(struct tp_wire_capture *, enum tp_wire_capture_mode,
	const struct tp_wire_capture_box *);
void tp_wire_capture_sample(struct tp_wire_capture *, enum tp_wire_capture_mode,
	const struct tp_wire_capture_sample *);

#endif
