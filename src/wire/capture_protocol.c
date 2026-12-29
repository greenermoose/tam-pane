/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "capture_private.h"

static void ext_frame_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct capture_frame *f = data;
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (f->used) {
		tp_wire_error(c, f->id, 3, "capture already requested");
		return;
	}
	if (f->done)
		return;
	const union tam_wire_arg *a = r->args;
	if (r->opcode == 1) {
		struct tp_wire_buffer *buffer = tp_wire_resource_data(c, a[0].o, &tp_wire_buffer_handlers);
		tp_wire_buffer_ref(buffer);
		tp_wire_buffer_unref(f->buffer);
		f->buffer = buffer;
		return;
	}
	if (r->opcode == 2) {
		struct tp_wire_capture_box b = {a[0].i, a[1].i, a[2].i, a[3].i};
		if (b.x < 0 || b.y < 0 || b.width <= 0 || b.height <= 0) {
			tp_wire_error(c, f->id, 2, "invalid buffer damage");
			return;
		}
		/* All protocol coordinates and their sums fit in int64_t. Clip
		 * to the submitted storage extent before combining rectangles. */
		tp_cap_merge(&f->damage, tp_cap_intersect(b, (struct tp_wire_capture_box){0, 0, INT32_MAX, INT32_MAX}));
		return;
	}
	if (!f->buffer) {
		tp_wire_error(c, f->id, 1, "capture requires an attached buffer");
		return;
	}
	f->used = true;
	f->source = tp_cap_extent(&f->target->modes[f->mode]);
	f->damage = tp_cap_intersect(f->damage, f->source);
	f->dma = tp_cap_has_dma(f->target, f->mode);
	if (!tp_cap_buffer_valid(f, f->buffer)) {
		tp_cap_frame_result(f, FAILED_CONSTRAINTS);
		return;
	}
	tp_cap_frame_acquire(f);
}

static const struct tp_wire_handlers ext_frame_handlers = {
	.request = ext_frame_request, .destroy = tp_cap_frame_destroy,
};

static void sc_frame_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct capture_frame *f = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (f->used) {
		tp_wire_error(c, f->id, 0, "copy already requested");
		return;
	}
	if (f->done)
		return;
	struct tp_wire_buffer *buffer =
		tp_wire_resource_data(c, r->args[0].o, &tp_wire_buffer_handlers);
	if (!tp_cap_buffer_valid(f, buffer)) {
		tp_wire_error(c, f->id, 1, "invalid screencopy buffer");
		return;
	}
	f->used = true;
	f->with_damage = r->opcode == 2;
	f->buffer = tp_wire_buffer_lock(buffer);
	tp_cap_frame_acquire(f);
}

static const struct tp_wire_handlers sc_frame_handlers = {
	.request = sc_frame_request, .destroy = tp_cap_frame_destroy,
};

static struct capture_frame *make_frame(struct tp_wire_client *c, uint32_t id,
	const struct tp_wire_handlers *handlers, struct tp_wire_capture *t,
	enum tp_wire_capture_mode mode) {
	struct capture_frame *f = calloc(1, sizeof(*f));
	if (!f) {
		tp_wire_nomem(c);
		return NULL;
	}
	if (!tp_wire_bind_child(c, id, handlers, f)) {
		free(f);
		return NULL;
	}
	*f = (struct capture_frame){.client = c, .id = id, .target = tp_cap_target_ref(t),
		.mode = mode, .fence = -1};
	if (t) {
		f->next = t->frames;
		f->prev = &t->frames;
		if (f->next)
			f->next->prev = &f->next;
		t->frames = f;
	}
	return f;
}

static void session_destroy(void *data) {
	struct capture_session *s = data;
	s->client = NULL;
	if (!s->frame)
		tp_cap_session_free(s);
}

static void session_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct capture_session *s = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (s->frame) {
		tp_wire_error(c, s->id, 1, "session already has a frame");
		return;
	}
	struct capture_frame *f = make_frame(c, r->args[0].n, &ext_frame_handlers,
		s->stopped ? NULL : s->target, s->mode);
	if (!f)
		return;
	f->session = s;
	s->frame = f;
	if (s->stopped)
		tp_cap_frame_result(f, FAILED_STOPPED);
}

static const struct tp_wire_handlers session_handlers = {
	.request = session_request, .destroy = session_destroy,
};

static void make_session(struct tp_wire_client *c, uint32_t id,
	struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	struct capture_session *s = calloc(1, sizeof(*s));
	if (!s) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &session_handlers, s)) {
		free(s);
		return;
	}
	*s = (struct capture_session){.client = c, .id = id,
		.target = tp_cap_target_ref(t), .mode = mode};
	if (!tp_cap_available(t, mode)) {
		tp_cap_session_stop(s);
		return;
	}
	s->prev = &t->sessions;
	s->next = t->sessions;
	if (s->next)
		s->next->prev = &s->next;
	t->sessions = s;
	s->damage = tp_cap_extent(&t->modes[mode]);
	tp_cap_constraints(s);
}

static void cursor_destroy(void *data) {
	struct capture_cursor *cursor = data;
	if (cursor->prev) {
		*cursor->prev = cursor->next;
		if (cursor->next)
			cursor->next->prev = cursor->prev;
	}
	tp_cap_target_unref(cursor->target);
	free(cursor);
}

static void cursor_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct capture_cursor *cursor = data;
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (cursor->created) {
		tp_wire_error(c, cursor->id, 1, "cursor capture session already created");
		return;
	}
	cursor->created = true;
	make_session(c, r->args[0].n, cursor->target, TP_WIRE_CAPTURE_CURSOR);
}

static const struct tp_wire_handlers cursor_handlers = {
	.request = cursor_request, .destroy = cursor_destroy,
};

static void make_cursor(struct tp_wire_client *c, uint32_t id, struct tp_wire_capture *t) {
	struct capture_cursor *cursor = calloc(1, sizeof(*cursor));
	if (!cursor) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &cursor_handlers, cursor)) {
		free(cursor);
		return;
	}
	*cursor = (struct capture_cursor){.target = tp_cap_target_ref(t), .client = c, .id = id};
	if (!t)
		return;
	cursor->prev = &t->cursors;
	cursor->next = t->cursors;
	if (cursor->next)
		cursor->next->prev = &cursor->next;
	t->cursors = cursor;
	tp_cap_cursor_update(cursor, t->cursor_visible, true, true);
}

static const struct tp_wire_handlers source_handlers = {
	.request = tp_wire_destroy_request, .destroy = tp_cap_target_unref,
};

static void ext_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 2) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_capture *t = tp_wire_resource_data(c, r->args[1].o, &source_handlers);
	if (r->opcode == 1) {
		bool valid = tp_cap_available(t, TP_WIRE_CAPTURE_CURSOR) &&
			tp_wire_pointer_has_resource(c, r->args[2].o);
		make_cursor(c, r->args[0].n, valid ? t : NULL);
		return;
	}
	uint32_t options = r->args[2].u;
	if (options & ~1u) {
		tp_wire_error(c, r->object_id, 1, "invalid capture options");
		return;
	}
	make_session(c, r->args[0].n, t,
		options ? TP_WIRE_CAPTURE_PAINT_CURSOR : TP_WIRE_CAPTURE_CONTENT);
}

static const struct tp_wire_handlers ext_manager_handlers = {.request = ext_manager_request};

static void factory_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_capture *t = data ?
		tp_wire_capture_window(tp_wire_foreign_from_resource(c, r->args[1].o)) :
		tp_wire_capture_output(tp_wire_output_from_resource(c, r->args[1].o));
	if (tp_wire_bind_child(c, r->args[0].n, &source_handlers, t))
		tp_cap_target_ref(t);
}

static const struct tp_wire_handlers factory_handlers = {.request = factory_request};

static struct tp_wire_capture_box sc_region(const struct capture_mode *m,
	const struct tp_wire_output_state *o, const union tam_wire_arg *a) {
	if (!o || a[2].i <= 0 || a[3].i <= 0)
		return (struct tp_wire_capture_box){0};
	int32_t lw = o->logical_width, lh = o->logical_height;
	struct tp_wire_capture_box logical = tp_cap_intersect(
		(struct tp_wire_capture_box){0, 0, lw, lh},
		(struct tp_wire_capture_box){a[0].i, a[1].i, a[2].i, a[3].i});
	if (!logical.width)
		return logical;
	int tw, th;
	tp_transformed_size(m->width, m->height, m->transform, &tw, &th);
	int32_t left = (int64_t)logical.x * tw / lw, top = (int64_t)logical.y * th / lh;
	int32_t right = ((int64_t)(logical.x + logical.width) * tw + lw - 1) / lw;
	int32_t bottom = ((int64_t)(logical.y + logical.height) * th + lh - 1) / lh;
	struct tp_rect box = {left, top, right - left, bottom - top}, raw;
	tp_rect_transform(&raw, &box, tp_transform_invert(m->transform), tw, th);
	return (struct tp_wire_capture_box){raw.x, raw.y, raw.w, raw.h};
}

static void sc_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct capture_manager *manager = data;
	if (r->opcode == 2) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_output *o = tp_wire_output_from_resource(c, r->args[2].o);
	struct tp_wire_capture *t = tp_wire_capture_output(o);
	enum tp_wire_capture_mode mode = r->args[1].i ?
		TP_WIRE_CAPTURE_PAINT_CURSOR : TP_WIRE_CAPTURE_CONTENT;
	bool competing = false;
	for (struct capture_frame *p = t ? t->frames : NULL; p; p = p->next)
		if (p->manager == manager)
			competing = true;
	uint32_t id = r->args[0].n;
	struct capture_frame *f = make_frame(c, id, &sc_frame_handlers, t, mode);
	if (!f)
		return;
	f->manager = manager;
	manager->refs++;
	if (!tp_cap_available(t, mode) || competing)
		goto fail;
	f->source = r->opcode == 0 ? tp_cap_extent(&t->modes[mode]) :
		sc_region(&t->modes[mode], tp_wire_output_current(o), &r->args[3]);
	if (!f->source.width)
		goto fail;
	f->history = tp_cap_history_get(manager, t, mode);
	if (!f->history) {
		tp_wire_nomem(c);
		return;
	}
	f->dma = r->object->version >= 3 && tp_cap_has_dma(t, mode);
	union tam_wire_arg b[] = {{.u = tp_cap_shm_format(mode)}, {.u = f->source.width},
		{.u = f->source.height}, {.u = f->source.width * 4}};
	tp_wire_event(c, id, SC_BUFFER, b, 4);
	if (r->object->version >= 3) {
		if (f->dma) {
			b[0].u = tp_cap_drm_format(mode);
			tp_wire_event(c, id, SC_DMA, b, 3);
		}
		tp_wire_event(c, id, SC_DONE, NULL, 0);
	}
	return;
fail:
	tp_cap_frame_result(f, FAILED_UNKNOWN);
}

static const struct tp_wire_handlers sc_manager_handlers = {
	.request = sc_manager_request, .destroy = tp_cap_manager_unref,
};

static void capture_bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	const struct tp_wire_handlers *handlers = data;
	if (handlers == &sc_manager_handlers) {
		struct capture_manager *m = calloc(1, sizeof(*m));
		if (!m) {
			tp_wire_nomem(c);
			return;
		}
		m->refs = 1;
		if (!tp_wire_bind_child(c, id, handlers, m))
			free(m);
		return;
	}
	if (!handlers)
		tp_wire_bind_child(c, id, &factory_handlers, c->display);
	else
		tp_wire_bind_child(c, id, handlers, NULL);
}

bool tp_wire_capture_enable(struct tp_wire_display *d,
	const struct tp_wire_capture_options *options) {
	if (!d || !d->desktop || !d->lock_idle || d->capture || d->clients ||
		d->socket.fd >= 0 || !options || !options->request || options->format_count > 128 ||
		(options->format_count && (!options->formats || !options->device ||
			options->device != d->surface_server->options.device ||
			d->surface_server->format_fd < 0)))
		return false;
	size_t n = options->format_count;
	struct tp_wire_capture_server *server = calloc(1,
		sizeof(*server) + n * sizeof(struct tp_wire_dmabuf_format));
	if (!server)
		return false;
	struct tp_wire_dmabuf_format *formats = (void *)(server + 1);
	server->options = *options;
	server->options.formats = formats;
	for (size_t i = 0; i < n; i++) {
		struct tp_wire_dmabuf_format f = options->formats[i];
		bool shared = false;
		for (size_t j = 0; j < d->surface_server->format_count; j++) {
			struct tp_wire_dmabuf_format g = d->surface_server->formats[j];
			if (f.format == g.format && f.modifier == g.modifier) {
				shared = true;
				break;
			}
		}
		if (!shared) {
			free(server);
			return false;
		}
		formats[i] = f;
	}
	const struct tam_wire_interface *ifaces[] = {
		&tam_wire_zwlr_screencopy_manager_v1_interface,
		&tam_wire_ext_image_copy_capture_manager_v1_interface,
		&tam_wire_ext_output_image_capture_source_manager_v1_interface,
		&tam_wire_ext_foreign_toplevel_image_capture_source_manager_v1_interface,
	};
	const struct tp_wire_handlers *handlers[] = {
		&sc_manager_handlers, &ext_manager_handlers, &factory_handlers, NULL,
	};
	uint32_t globals[4];
	for (size_t i = 0; i < 4; i++) {
		globals[i] = tp_wire_global_add(d, ifaces[i], ifaces[i]->version,
			capture_bind, (void *)handlers[i], NULL);
		if (!globals[i]) {
			while (i)
				tp_wire_global_remove(d, globals[--i]);
			free(server);
			return false;
		}
	}
	d->capture = server;
	return true;
}

void tp_wire_capture_finish(struct tp_wire_display *d) {
	struct tp_wire_capture_server *server = d->capture;
	if (!server)
		return;
	while (server->jobs) {
		struct capture_frame *f = server->jobs;
		tam_loop_unwatch(d->loop, f->fence);
		tp_cap_wait_fence(f->fence);
		close(f->fence);
		server->jobs = f->job_next;
		f->fence = -1;
		tp_cap_frame_result(f, FAILED_STOPPED);
		tp_cap_frame_free(f);
	}
	while (server->targets)
		tp_cap_forget(server->targets);
	free(server);
	d->capture = NULL;
}
