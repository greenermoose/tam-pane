/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SURFACE_INTERNAL_H
#define TP_WIRE_SURFACE_INTERNAL_H
#include "server_internal.h"
#include "tam-pane/wire/surface.h"

struct tp_wire_pool;
struct tp_wire_buffer {
	bool capture_busy;
	struct tp_wire_client *client;
	uint32_t id;
	size_t refs, busy;
	int32_t width, height;
	struct tp_wire_pool *pool;
	uint32_t offset, stride, format;
	struct tp_wire_dmabuf dmabuf;
};

struct tp_wire_surface_server {
	struct tp_wire_surface_options options;
	int format_fd;
	size_t format_count;
	struct tp_wire_dmabuf_format formats[];
};

void *tp_wire_resource_data(struct tp_wire_client *, uint32_t,
						   const struct tp_wire_handlers *);
uint32_t tp_wire_resource_new(struct tp_wire_client *,
	const struct tam_wire_interface *);
void tp_wire_destroy_request(struct tp_wire_client *, struct tam_wire_closure *,
							 void *);
extern const struct tp_wire_handlers tp_wire_buffer_handlers;
void tp_wire_buffer_publish(struct tp_wire_client *, uint32_t,
							struct tp_wire_buffer *);
bool tp_wire_shm_snapshot(struct tp_wire_buffer *, void *, size_t, const struct tp_box32 *);
void tp_wire_buffer_ref(struct tp_wire_buffer *);
void tp_wire_buffer_unref(struct tp_wire_buffer *);
bool tp_wire_bind_child(struct tp_wire_client *, uint32_t,
	const struct tp_wire_handlers *, void *);
uint32_t tp_wire_shm_global(struct tp_wire_display *);
uint32_t tp_wire_dmabuf_global(struct tp_wire_display *);
bool tp_wire_dmabuf_prepare(struct tp_wire_surface_server *,
	const struct tp_wire_dmabuf_format *, size_t);
struct tp_wire_surface *tp_wire_surface_get(struct tp_wire_client *, uint32_t);
void tp_wire_surface_server_finish(struct tp_wire_display *);
#endif
