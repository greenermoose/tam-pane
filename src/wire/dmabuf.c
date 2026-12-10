/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "surface_internal.h"
#include "tam-pane/wire/linux-dmabuf-v1.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <tam_wire_protocol.h>
#include <unistd.h>

struct format_entry {
	uint32_t format, padding;
	uint64_t modifier;
};
_Static_assert(sizeof(struct format_entry) == 16, "linux-dmabuf format table entry");

struct params {
	struct tp_wire_dmabuf attrs;
	unsigned mask;
	bool used;
};

bool tp_wire_dmabuf_prepare(struct tp_wire_surface_server *s,
	const struct tp_wire_dmabuf_format *formats, size_t count) {
	struct format_entry *table = calloc(count, sizeof(*table));
	if (!table)
		return false;
	for (size_t i = 0; i < count; i++) {
		size_t j = 0;
		for (; j < s->format_count; j++)
			if (table[j].format == formats[i].format &&
				table[j].modifier == formats[i].modifier)
				break;
		if (j == s->format_count) {
			s->formats[j] = formats[i];
			table[j].format = formats[i].format;
			table[j].modifier = formats[i].modifier;
			s->format_count++;
		}
	}
	size_t bytes = s->format_count * sizeof(*table);
	s->format_fd = memfd_create("tam-pane-dmabuf-formats", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	bool ok = s->format_fd >= 0 && write(s->format_fd, table, bytes) == (ssize_t)bytes &&
		fcntl(s->format_fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK |
			  F_SEAL_GROW | F_SEAL_SEAL) == 0;
	free(table);
	return ok;
}

static void params_close(struct params *params) {
	for (unsigned i = 0; i < TP_WIRE_DMABUF_PLANES; i++)
		if (params->mask & (1u << i))
			close(params->attrs.fd[i]);
	params->mask = 0;
}

static void params_destroy(void *data) {
	params_close(data);
	free(data);
}

static void add_plane(struct tp_wire_client *client, struct tam_wire_closure *r,
					  struct params *p) {
	const union tam_wire_arg *a = r->args;
	unsigned plane = a[1].u;
	if (plane >= TP_WIRE_DMABUF_PLANES) {
		tp_wire_error(client, r->object_id, 1, "plane index out of range");
		return;
	}
	if (p->mask & (1u << plane)) {
		tp_wire_error(client, r->object_id, 2, "plane already supplied");
		return;
	}
	uint64_t modifier = ((uint64_t)a[4].u << 32) | a[5].u;
	if (r->object->version >= 5 && p->mask && p->attrs.modifier != modifier) {
		tp_wire_error(client, r->object_id, 4, "planes use different modifiers");
		return;
	}
	if (!p->mask || plane == 0)
		p->attrs.modifier = modifier;
	p->attrs.fd[plane] = tam_wire_closure_take_fd(r, 0);
	p->attrs.offset[plane] = a[2].u;
	p->attrs.stride[plane] = a[3].u;
	p->mask |= 1u << plane;
}

static bool supported(const struct tp_wire_surface_server *s,
					  const struct tp_wire_dmabuf *attrs) {
	for (size_t i = 0; i < s->format_count; i++)
		if (s->formats[i].format == attrs->format &&
			s->formats[i].modifier == attrs->modifier)
			return true;
	return false;
}

static bool validate(struct tp_wire_client *client, uint32_t id, struct params *p) {
	struct tp_wire_dmabuf *a = &p->attrs;
	while (a->planes < TP_WIRE_DMABUF_PLANES && (p->mask & (1u << a->planes)))
		a->planes++;
	if (!a->planes || p->mask != (1u << a->planes) - 1) {
		tp_wire_error(client, id, 3, "missing DMA-BUF planes");
		return false;
	}
	if (a->width <= 0 || a->height <= 0) {
		tp_wire_error(client, id, 5, "nonpositive DMA-BUF dimensions");
		return false;
	}
	for (unsigned i = 0; i < a->planes; i++) {
		uint64_t row_end = (uint64_t)a->offset[i] + a->stride[i];
		uint64_t end = (uint64_t)a->offset[i] + (uint64_t)a->stride[i] * a->height;
		off_t size = lseek(a->fd[i], 0, SEEK_END);
		if (size >= 0)
			(void)lseek(a->fd[i], 0, SEEK_SET);
		if (!a->stride[i] || row_end > UINT32_MAX || (i == 0 && end > UINT32_MAX) ||
			(size >= 0 && (row_end > (uint64_t)size || (i == 0 && end > (uint64_t)size)))) {
			tp_wire_error(client, id, 6, "DMA-BUF plane exceeds storage");
			return false;
		}
	}
	return true;
}

static void create_buffer(struct tp_wire_client *client, struct tam_wire_closure *r,
						  struct params *p) {
	bool immediate = r->opcode == 3;
	const union tam_wire_arg *a = r->args + immediate;
	p->used = true;
	p->attrs.width = a[0].i;
	p->attrs.height = a[1].i;
	p->attrs.format = a[2].u;
	if (!validate(client, r->object_id, p))
		goto close_planes;
	if (a[3].u & ~7u) {
		tp_wire_error(client, r->object_id, 4, "invalid DMA-BUF flags");
		goto close_planes;
	}
	struct tp_wire_surface_server *server = client->display->surface_server;
	if (!supported(server, &p->attrs)) {
		tp_wire_error(client, r->object_id, 4, "unadvertised DMA-BUF format or modifier");
		goto close_planes;
	}
	if (a[3].u || !server->options.importable(&p->attrs, server->options.data)) {
		if (immediate)
			tp_wire_error(client, r->object_id, 7, "DMA-BUF import failed");
		else
			tp_wire_event(client, r->object_id, 1, NULL, 0);
		goto close_planes;
	}
	struct tp_wire_buffer *buffer = calloc(1, sizeof(*buffer));
	if (!buffer) {
		tp_wire_nomem(client);
		goto close_planes;
	}
	uint32_t id = immediate ? r->args[0].n :
		tp_wire_resource_new(client, &tam_wire_buffer_interface);
	if (!id) {
		free(buffer);
		goto close_planes;
	}
	*buffer = (struct tp_wire_buffer){
		.width = p->attrs.width, .height = p->attrs.height, .dmabuf = p->attrs,
	};
	p->mask = 0;
	tp_wire_buffer_publish(client, id, buffer);
	if (!immediate && !client->fatal) {
		union tam_wire_arg created = { .n = id };
		tp_wire_event(client, r->object_id, 0, &created, 1);
	}
	return;
close_planes:
	params_close(p);
}

static void params_request(struct tp_wire_client *client, struct tam_wire_closure *r,
						   void *data) {
	struct params *p = data;
	if (r->opcode == 0)
		tp_wire_resource_destroy(client, r->object_id);
	else if (p->used)
		tp_wire_error(client, r->object_id, 0, "DMA-BUF params already used");
	else if (r->opcode == 1)
		add_plane(client, r, p);
	else
		create_buffer(client, r, p);
}

static const struct tp_wire_handlers params_handlers = {
	.request = params_request, .destroy = params_destroy,
};
static const struct tp_wire_handlers feedback_handlers = { .request = tp_wire_destroy_request };

static void send_feedback(struct tp_wire_client *client, uint32_t id) {
	struct tp_wire_surface_server *s = client->display->surface_server;
	uint16_t indices[4096];
	for (size_t i = 0; i < s->format_count; i++)
		indices[i] = i;
	union tam_wire_arg table[] = { { .h = s->format_fd }, {
		.u = s->format_count * sizeof(struct format_entry),
	} };
	union tam_wire_arg device = { .a = { &s->options.device, sizeof(s->options.device) } };
	union tam_wire_arg formats = { .a = { indices, s->format_count * sizeof(indices[0]) } };
	union tam_wire_arg flags = { .u = 0 };
	tp_wire_event(client, id, 1, table, 2);
	tp_wire_event(client, id, 2, &device, 1);
	tp_wire_event(client, id, 4, &device, 1);
	tp_wire_event(client, id, 6, &flags, 1);
	tp_wire_event(client, id, 5, &formats, 1);
	tp_wire_event(client, id, 3, NULL, 0);
	tp_wire_event(client, id, 0, NULL, 0);
}

static void manager_request(struct tp_wire_client *client, struct tam_wire_closure *r,
							void *data) {
	if (!r->opcode) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	uint32_t id = r->args[0].n;
	if (r->opcode == 1) {
		struct params *p = calloc(1, sizeof(*p));
		if (!p)
			tp_wire_nomem(client);
		else if (!tp_wire_bind_child(client, id, &params_handlers, p))
			free(p);
	} else if (r->opcode == 3 && !tp_wire_surface_get(client, r->args[1].o)) {
		tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "expected native surface");
	} else if (tp_wire_bind_child(client, id, &feedback_handlers, NULL))
		send_feedback(client, id);
}

static const struct tp_wire_handlers manager_handlers = { .request = manager_request };

static void manager_bind(struct tp_wire_client *client, uint32_t id, uint32_t version,
						 void *data) {
	if (!tp_wire_bind_child(client, id, &manager_handlers, NULL) || version >= 4)
		return;
	struct tp_wire_surface_server *s = client->display->surface_server;
	const uint64_t implicit = (UINT64_C(1) << 56) - 1;
	for (size_t i = 0; i < s->format_count; i++) {
		const struct tp_wire_dmabuf_format *f = &s->formats[i];
		union tam_wire_arg args[] = { { .u = f->format },
			{ .u = f->modifier >> 32 }, { .u = f->modifier } };
		if (version == 3)
			tp_wire_event(client, id, 1, args, 3);
		else if (f->modifier == implicit || f->modifier == 0) {
			/* Old clients cannot distinguish implicit and linear. */
			bool duplicate = false;
			for (size_t j = 0; j < i; j++)
				if (s->formats[j].format == f->format &&
					(s->formats[j].modifier == implicit || s->formats[j].modifier == 0))
					duplicate = true;
			if (!duplicate)
				tp_wire_event(client, id, 0, args, 1);
		}
	}
}

uint32_t tp_wire_dmabuf_global(struct tp_wire_display *display) {
	return tp_wire_global_add(display, &tam_wire_zwp_linux_dmabuf_v1_interface,
							  5, manager_bind, NULL, NULL);
}
