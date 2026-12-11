/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_CAPTURE_INTERNAL_H
#define TP_WIRE_CAPTURE_INTERNAL_H

#include "surface_internal.h"
#include "tam-pane/wire/capture.h"

struct tp_wire_capture_server;
void tp_wire_capture_forget(struct tp_wire_display *, const void *owner);
void tp_wire_capture_output_geometry(struct tp_wire_display *, struct tp_wire_output *);
void tp_wire_capture_lock(struct tp_wire_display *);
void tp_wire_capture_finish(struct tp_wire_display *);
struct tp_wire_window *tp_wire_foreign_from_resource(struct tp_wire_client *, uint32_t);
bool tp_wire_pointer_has_resource(struct tp_wire_client *, uint32_t);
bool tp_wire_capture_write_shm(struct tp_wire_buffer *,
	const void *, size_t, const struct tp_wire_capture_box *,
	const struct tp_wire_capture_box *);

#endif
