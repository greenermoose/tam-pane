/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SURFACE_H
#define TP_WIRE_SURFACE_H

#include "tam-pane/wire/server.h"
#include "tam-pane/region.h"
#include <sys/types.h>
#include <time.h>

#define TP_WIRE_DMABUF_PLANES 4

struct tp_wire_surface;
struct tp_wire_buffer;
/* Once sampled the frame owns this record until finish, so it can
 * link feedback directly without allocating a second list node. */
struct tp_wire_presentation {
	struct tp_wire_callback *resources;
	struct tp_wire_presentation *next;
	bool direct;
};
struct tp_wire_output;

struct tp_wire_dmabuf_format {
	uint32_t format;
	uint64_t modifier;
};

struct tp_wire_dmabuf {
	int32_t width, height;
	uint32_t format;
	uint64_t modifier;
	unsigned planes;
	int fd[TP_WIRE_DMABUF_PLANES];
	uint32_t offset[TP_WIRE_DMABUF_PLANES], stride[TP_WIRE_DMABUF_PLANES];
};

struct tp_wire_surface_state {
	/* Borrowed until the next applied update or surface destruction. */
	struct tp_wire_buffer *buffer;
	/* Changes on each applied attach, including reuse of the same object. */
	uint64_t attachment;
	int32_t width, height, scale, transform, dx, dy;
	/* Crop in transformed and scaled buffer coordinates. */
	bool has_source;
	double source[4];
	const struct tp_region *damage, *buffer_damage, *input, *opaque;
	/* A NULL input region means the full surface. */
};

struct tp_wire_surface_options {
	void (*created)(struct tp_wire_surface *, void *);
	void (*committed)(struct tp_wire_surface *, void *);
	void (*destroyed)(struct tp_wire_surface *, void *);
	/* The applied parent link has been removed, including during teardown. */
	void (*subsurface_detached)(struct tp_wire_surface *, void *);
	void *data;
	/* DMA-BUF is advertised only when all three capabilities are supplied.
	 * Descriptors passed to importable are borrowed for the call. */
	dev_t device;
	const struct tp_wire_dmabuf_format *formats;
	size_t format_count;
	bool (*importable)(const struct tp_wire_dmabuf *, void *);
};

/* Enable before adopting clients or listening. The display owns the globals.
 * Callbacks may inspect surfaces and send events on the display thread. */
bool tp_wire_surface_enable(struct tp_wire_display *,
							const struct tp_wire_surface_options *);
const struct tp_wire_surface_state *tp_wire_surface_current(
	const struct tp_wire_surface *);
/* Caller owns this pointer and releases it in the destroyed callback. */
void tp_wire_surface_set_data(struct tp_wire_surface *, void *);
void *tp_wire_surface_data(const struct tp_wire_surface *);
struct tp_wire_surface *tp_wire_surface_parent(const struct tp_wire_surface *);
void tp_wire_surface_for_each_child(struct tp_wire_surface *,
	void (*visit)(struct tp_wire_surface *, int32_t x, int32_t y, bool above,
				  void *), void *);
bool tp_wire_surface_has_frame(const struct tp_wire_surface *);
void tp_wire_surface_frame_done(struct tp_wire_surface *, uint32_t msec);
void tp_wire_surface_preferred(struct tp_wire_surface *, int32_t scale,
							   uint32_t transform, uint32_t fractional_scale);
bool tp_wire_surface_output(struct tp_wire_surface *, struct tp_wire_output *,
							bool enter);
/* Read-only membership query (tp_wire_surface_output with enter=false
 * drops the membership instead). */
bool tp_wire_surface_on_output(const struct tp_wire_surface *, const struct tp_wire_output *);

/* Retain/release a compositor use. A client may destroy its protocol
 * object while the surface or renderer still holds the storage. */
struct tp_wire_buffer *tp_wire_buffer_lock(struct tp_wire_buffer *);
void tp_wire_buffer_unlock(struct tp_wire_buffer *);
const struct tp_wire_dmabuf *tp_wire_buffer_dmabuf(const struct tp_wire_buffer *);
void tp_wire_buffer_size(const struct tp_wire_buffer *, int32_t *width,
	int32_t *height);
/* Pixel pointer is valid only for the duration of the visitor. */
bool tp_wire_buffer_read_shm(struct tp_wire_buffer *,
	bool (*visit)(const void *, uint32_t format, size_t stride, void *), void *);
/* Copy the current SHM attachment into compositor-owned storage. A
 * successful visitor ends the surface's use. Geometry and buffer metadata
 * stay current, but pixel access through this call needs a new attach.
 * The visitor must leave the surface and its attachment intact. */
bool tp_wire_surface_consume_shm(struct tp_wire_surface *,
	bool (*visit)(const void *, uint32_t format, size_t stride, void *), void *);

/* As consume_shm, copying packed rows into owned storage. The caller
 * discards the destination on failure, including after short reads.
 * Supply a nonempty box only for a prior snapshot of the given format.
 * A format change clears the box and copies the full image. */
bool tp_wire_surface_snapshot_shm(struct tp_wire_surface *, void *, size_t, uint32_t *format,
	struct tp_box32 *damage);

bool tp_wire_surface_has_feedback(const struct tp_wire_surface *);
struct tp_wire_presentation *tp_wire_surface_sample(struct tp_wire_surface *);
struct tp_wire_presented {
	struct timespec timestamp; /* CLOCK_MONOTONIC */
	uint64_t sequence;
	uint32_t refresh_ns, flags;
	bool variable_refresh;
};
/* Resolve once after the matching output commit. NULL means discarded.
 * The optional output supplies sync_output for this client's live bindings. */
void tp_wire_presentation_finish(struct tp_wire_presentation *,
	const struct tp_wire_presented *, struct tp_wire_output *output);

#endif
