/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "capture_private.h"

struct tp_wire_capture_box tp_cap_intersect(struct tp_wire_capture_box a,
	struct tp_wire_capture_box b) {
	int64_t x = a.x > b.x ? a.x : b.x, y = a.y > b.y ? a.y : b.y;
	int64_t ar = (int64_t)a.x + a.width, br = (int64_t)b.x + b.width;
	int64_t ab = (int64_t)a.y + a.height, bb = (int64_t)b.y + b.height;
	int64_t r = ar < br ? ar : br, bottom = ab < bb ? ab : bb;
	return x < r && y < bottom ?
		(struct tp_wire_capture_box){x, y, r - x, bottom - y} :
		(struct tp_wire_capture_box){0};
}

void tp_cap_merge(struct tp_wire_capture_box *a, struct tp_wire_capture_box b) {
	if (!b.width)
		return;
	if (!a->width) {
		*a = b;
		return;
	}
	int32_t x = a->x < b.x ? a->x : b.x, y = a->y < b.y ? a->y : b.y;
	int32_t ar = a->x + a->width, br = b.x + b.width;
	int32_t ab = a->y + a->height, bb = b.y + b.height;
	*a = (struct tp_wire_capture_box){x, y, (ar > br ? ar : br) - x,
		(ab > bb ? ab : bb) - y};
}

struct tp_wire_capture_box tp_cap_extent(const struct capture_mode *m) {
	return (struct tp_wire_capture_box){0, 0, m->width, m->height};
}

unsigned tp_cap_shm_format(enum tp_wire_capture_mode mode) {
	return mode == TP_WIRE_CAPTURE_CURSOR ? SHM_ARGB : SHM_XRGB;
}

uint32_t tp_cap_drm_format(enum tp_wire_capture_mode mode) {
	return mode == TP_WIRE_CAPTURE_CURSOR ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
}

struct tp_wire_capture *tp_cap_target_ref(struct tp_wire_capture *t) {
	if (t)
		t->refs++;
	return t;
}

void tp_cap_target_unref(void *data) {
	struct tp_wire_capture *t = data;
	if (t && !--t->refs)
		free(t);
}

bool tp_cap_available(struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	return t && t->owner && t->modes[mode].width &&
		!tp_wire_session_locked(t->display);
}

static struct tp_wire_capture *target_get(struct tp_wire_display *d,
	const void *owner, struct tp_wire_output *o) {
	if (!d->capture)
		return NULL;
	for (struct tp_wire_capture *t = d->capture->targets; t; t = t->next)
		if (t->owner == owner)
			return t;
	struct tp_wire_capture *t = calloc(1, sizeof(*t));
	if (!t)
		return NULL;
	t->display = d;
	t->owner = owner;
	t->output = o;
	t->refs = 1;
	t->prev = &d->capture->targets;
	t->next = *t->prev;
	if (t->next)
		t->next->prev = &t->next;
	*t->prev = t;
	return t;
}

struct tp_wire_capture *tp_wire_capture_output(struct tp_wire_output *o) {
	return o && tp_wire_output_current(o) ? target_get(tp_wire_output_display(o), o, o) : NULL;
}

struct tp_wire_capture *tp_wire_capture_window(struct tp_wire_window *w) {
	return w && w->foreign ? target_get(w->base->client->display, w, NULL) : NULL;
}

static void event_box(struct tp_wire_client *c, uint32_t id, unsigned op,
	struct tp_wire_capture_box b, bool signed_args) {
	if (!b.width)
		return;
	union tam_wire_arg a[] = {{.i = b.x}, {.i = b.y}, {.i = b.width}, {.i = b.height}};
	if (!signed_args) {
		a[0].u = b.x;
		a[1].u = b.y;
		a[2].u = b.width;
		a[3].u = b.height;
	}
	tp_wire_event(c, id, op, a, 4);
}

static void frame_unlink(struct capture_frame *f) {
	if (!f->prev)
		return;
	*f->prev = f->next;
	if (f->next)
		f->next->prev = f->prev;
	f->prev = NULL;
}

static void buffer_drop(struct capture_frame *f) {
	if (f->reserved) {
		f->buffer->capture_busy = false;
		f->reserved = false;
	}
	if (f->manager && f->pending)
		tp_wire_buffer_unlock(f->buffer);
	else
		tp_wire_buffer_unref(f->buffer);
	f->buffer = NULL;
	f->pending = false;
}

void tp_cap_frame_result(struct capture_frame *f, int result) {
	if (f->done)
		return;
	if (f->fence >= 0) {
		if (f->result != FAILED_STOPPED)
			f->result = result;
		return;
	}
	f->done = true;
	if (f->source_unpin)
		f->source_unpin(f->source_pin);
	buffer_drop(f);
	frame_unlink(f);
	if (!f->client)
		return;
	struct tp_wire_client *c = f->client;
	uint32_t id = f->id;
	if (result >= 0) {
		if (f->manager)
			tp_wire_event(c, id, SC_FAILED, NULL, 0);
		else
			desktop_uint(c, id, EXT_FAILED, result);
		return;
	}
	uint64_t sec = f->timestamp.tv_sec;
	union tam_wire_arg time[] = {{.u = sec >> 32}, {.u = sec}, {.u = f->timestamp.tv_nsec}};
	if (f->manager) {
		desktop_uint(c, id, SC_FLAGS, 0);
		if (f->with_damage)
			event_box(c, id, SC_DAMAGE, f->sent_damage, false);
		tp_wire_event(c, id, SC_READY, time, 3);
	} else {
		desktop_uint(c, id, EXT_TRANSFORM, f->transform);
		event_box(c, id, EXT_DAMAGE, f->sent_damage, true);
		tp_wire_event(c, id, EXT_TIME, time, 3);
		tp_wire_event(c, id, EXT_READY, NULL, 0);
	}
}

static void history_unlink_target(struct capture_history *h) {
	if (!h->target_prev)
		return;
	*h->target_prev = h->target_next;
	if (h->target_next)
		h->target_next->target_prev = h->target_prev;
	h->target_prev = NULL;
	h->target = NULL;
}

void tp_cap_manager_unref(void *data) {
	struct capture_manager *m = data;
	if (!m || --m->refs)
		return;
	while (m->history) {
		struct capture_history *h = m->history;
		m->history = h->next;
		history_unlink_target(h);
		free(h);
	}
	free(m);
}

struct capture_history *tp_cap_history_get(struct capture_manager *m,
	struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	for (struct capture_history *h = m->history; h; h = h->next)
		if (h->target == t && h->mode == mode)
			return h;
	struct capture_history *h = m->history;
	while (h && h->target)
		h = h->next;
	if (!h) {
		h = calloc(1, sizeof(*h));
		if (!h)
			return NULL;
		h->next = m->history;
		m->history = h;
	}
	h->target = t;
	h->target_next = t->history;
	h->target_prev = &t->history;
	h->mode = mode;
	h->damage = tp_cap_extent(&t->modes[mode]);
	if (h->target_next)
		h->target_next->target_prev = &h->target_next;
	t->history = h;
	return h;
}

void tp_cap_session_free(struct capture_session *s) {
	if (s->prev) {
		*s->prev = s->next;
		if (s->next)
			s->next->prev = s->prev;
	}
	tp_cap_target_unref(s->target);
	free(s);
}

void tp_cap_frame_free(struct capture_frame *f) {
	frame_unlink(f);
	tp_cap_manager_unref(f->manager);
	tp_cap_target_unref(f->target);
	free(f);
}

void tp_cap_frame_destroy(void *data) {
	struct capture_frame *f = data;
	if (!f)
		return;
	f->client = NULL;
	if (f->fence >= 0 && f->target->owner) {
		struct tp_wire_capture_box full = tp_cap_extent(&f->target->modes[f->mode]);
		if (f->session && !f->session->stopped)
			f->session->damage = full;
		else if (f->history)
			f->history->damage = full;
	}
	if (f->session) {
		f->session->frame = NULL;
		if (!f->session->client)
			tp_cap_session_free(f->session);
		f->session = NULL;
	}
	if (f->fence >= 0) {
		frame_unlink(f);
		return;
	}
	buffer_drop(f);
	tp_cap_frame_free(f);
}

void tp_cap_wait_fence(int fd) {
	struct pollfd fence = {.fd = fd, .events = POLLIN};
	while (poll(&fence, 1, -1) < 0 && errno == EINTR) {}
}

static void fence_ready(int fd, unsigned events, void *data) {
	struct capture_frame *f = data;
	struct sync_file_info info = {0};
	tam_loop_unwatch(f->target->display->loop, fd);
	if (ioctl(fd, SYNC_IOC_FILE_INFO, &info) < 0 || info.status != 1)
		f->result = f->result < 0 ? FAILED_UNKNOWN : f->result;
	close(fd);
	f->fence = -1;
	*f->job_prev = f->job_next;
	if (f->job_next)
		f->job_next->job_prev = f->job_prev;
	if (f->result == FAILED_UNKNOWN && f->client && f->target->owner) {
		struct tp_wire_capture_box full = tp_cap_extent(&f->target->modes[f->mode]);
		if (f->session && !f->session->stopped)
			f->session->damage = full;
		else if (f->history)
			f->history->damage = full;
	}
	tp_cap_frame_result(f, f->result);
	if (!f->client)
		tp_cap_frame_free(f);
}

static bool frame_eligible(const struct capture_frame *f) {
	if (!f->pending || f->fence >= 0)
		return false;
	if (f->session)
		return f->session->damage.width != 0;
	if (!f->with_damage)
		return true;
	return tp_cap_intersect(f->history->damage, f->source).width != 0;
}

static void schedule(struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	if (!tp_cap_available(t, mode) || t->modes[mode].requested ||
		(mode == TP_WIRE_CAPTURE_CURSOR && !t->cursor_visible))
		return;
	for (struct capture_frame *f = t->frames; f; f = f->next) {
		if (f->mode == mode && frame_eligible(f)) {
			t->modes[mode].requested = true;
			struct tp_wire_capture_options *ops = &t->display->capture->options;
			ops->request(t, mode, ops->data);
			return;
		}
	}
}

void tp_cap_constraints(struct capture_session *s) {
	if (!s->client)
		return;
	const struct capture_mode *m = &s->target->modes[s->mode];
	struct tp_wire_client *c = s->client;
	uint32_t id = s->id;
	union tam_wire_arg wh[] = {{.u = m->width}, {.u = m->height}};
	tp_wire_event(c, id, 0, wh, 2);
	desktop_uint(c, id, 1, tp_cap_shm_format(s->mode));
	if (m->dma) {
		const struct tp_wire_capture_options *ops = &s->target->display->capture->options;
		uint64_t modifiers[128];
		size_t count = 0;
		for (size_t i = 0; i < ops->format_count; i++)
			if (ops->formats[i].format == tp_cap_drm_format(s->mode))
				modifiers[count++] = ops->formats[i].modifier;
		if (count) {
			tp_wire_event(c, id, 2, &(union tam_wire_arg){
				.a = {&ops->device, sizeof(ops->device)}}, 1);
			union tam_wire_arg fmt[] = {{.u = tp_cap_drm_format(s->mode)},
				{.a = {modifiers, count * sizeof(*modifiers)}}};
			tp_wire_event(c, id, 3, fmt, 2);
		}
	}
	tp_wire_event(c, id, 4, NULL, 0);
}

void tp_cap_session_stop(struct capture_session *s) {
	if (s->stopped)
		return;
	s->stopped = true;
	if (s->frame)
		tp_cap_frame_result(s->frame, FAILED_STOPPED);
	if (s->client)
		tp_wire_event(s->client, s->id, 5, NULL, 0);
}

void tp_cap_cursor_update(struct capture_cursor *c, bool visible,
	bool position, bool hotspot) {
	if (c->visible != visible) {
		tp_wire_event(c->client, c->id, visible ? 0 : 1, NULL, 0);
		c->visible = visible;
		position = hotspot = true;
	}
	if (!visible)
		return;
	struct tp_wire_capture *t = c->target;
	union tam_wire_arg xy[] = {{.i = t->x}, {.i = t->y}};
	union tam_wire_arg hot[] = {{.i = t->hx}, {.i = t->hy}};
	if (position)
		tp_wire_event(c->client, c->id, 2, xy, 2);
	if (hotspot)
		tp_wire_event(c->client, c->id, 3, hot, 2);
}

void tp_wire_capture_cursor(struct tp_wire_capture *t, bool visible,
	int32_t x, int32_t y, int32_t hx, int32_t hy) {
	if (!t || !t->owner)
		return;
	bool position = t->x != x || t->y != y;
	bool hotspot = t->hx != hx || t->hy != hy;
	t->x = x;
	t->y = y;
	t->hx = hx;
	t->hy = hy;
	t->cursor_visible = visible && tp_cap_available(t, TP_WIRE_CAPTURE_CURSOR);
	for (struct capture_cursor *c = t->cursors; c; c = c->next)
		tp_cap_cursor_update(c, t->cursor_visible, position, hotspot);
	if (t->cursor_visible)
		schedule(t, TP_WIRE_CAPTURE_CURSOR);
}

static void reset_mode(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	bool stop) {
	for (struct capture_frame *f = t->frames, *next; f; f = next) {
		next = f->next;
		if (f->mode != mode)
			continue;
		if (f->manager)
			tp_cap_frame_result(f, FAILED_STOPPED);
		else if (!stop && f->used)
			tp_cap_frame_result(f, FAILED_CONSTRAINTS);
	}
	for (struct capture_session *s = t->sessions; s; s = s->next) {
		if (s->mode != mode || s->stopped)
			continue;
		if (stop)
			tp_cap_session_stop(s);
		else {
			s->damage = tp_cap_extent(&t->modes[mode]);
			tp_cap_constraints(s);
		}
	}
	for (struct capture_history *h = t->history; h; h = h->target_next)
		if (h->mode == mode)
			h->damage = tp_cap_extent(&t->modes[mode]);
	if (stop && mode == TP_WIRE_CAPTURE_CURSOR)
		tp_wire_capture_cursor(t, false, t->x, t->y, t->hx, t->hy);
}

bool tp_wire_capture_configure(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	int32_t width, int32_t height, uint32_t transform, bool dma_targets) {
	if (!t || !t->owner || (unsigned)mode > TP_WIRE_CAPTURE_CURSOR ||
		width < 0 || height < 0 || (!width != !height) || transform > 7 ||
		(int64_t)width * height > INT32_MAX / 4)
		return false;
	struct capture_mode *m = &t->modes[mode];
	if (m->width == width && m->height == height && m->transform == transform &&
		m->dma == dma_targets)
		return true;
	*m = (struct capture_mode){width, height, transform, dma_targets, false};
	reset_mode(t, mode, !width);
	return true;
}

void tp_wire_capture_output_geometry(struct tp_wire_display *d, struct tp_wire_output *o) {
	for (struct tp_wire_capture *t = d->capture ? d->capture->targets : NULL; t; t = t->next) {
		if (t->output != o)
			continue;
		for (struct capture_frame *f = t->frames, *next; f; f = next) {
			next = f->next;
			if (f->manager)
				tp_cap_frame_result(f, FAILED_CONSTRAINTS);
		}
		for (struct capture_history *h = t->history; h; h = h->target_next)
			h->damage = tp_cap_extent(&t->modes[h->mode]);
		return;
	}
}

void tp_wire_capture_lock(struct tp_wire_display *d) {
	for (struct tp_wire_capture *t = d->capture ? d->capture->targets : NULL; t; t = t->next)
		for (unsigned mode = 0; mode < 3; mode++) {
			t->modes[mode].requested = false;
			reset_mode(t, mode, true);
		}
}

void tp_cap_forget(struct tp_wire_capture *t) {
	for (unsigned mode = 0; mode < 3; mode++)
		reset_mode(t, mode, true);
	while (t->history)
		history_unlink_target(t->history);
	*t->prev = t->next;
	if (t->next)
		t->next->prev = t->prev;
	t->owner = NULL;
	t->output = NULL;
	tp_cap_target_unref(t);
}

void tp_wire_capture_forget(struct tp_wire_display *d, const void *owner) {
	for (struct tp_wire_capture *t = d->capture ? d->capture->targets : NULL; t; t = t->next)
		if (t->owner == owner) {
			tp_cap_forget(t);
			return;
		}
}

void tp_wire_capture_damage(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	const struct tp_wire_capture_box *damage) {
	if ((unsigned)mode > TP_WIRE_CAPTURE_CURSOR || !tp_cap_available(t, mode))
		return;
	struct tp_wire_capture_box bounds = tp_cap_extent(&t->modes[mode]);
	struct tp_wire_capture_box b = damage ? tp_cap_intersect(bounds, *damage) : bounds;
	if (!b.width)
		return;
	for (struct capture_session *s = t->sessions; s; s = s->next)
		if (!s->stopped && s->mode == mode)
			tp_cap_merge(&s->damage, b);
	for (struct capture_history *h = t->history; h; h = h->target_next)
		if (h->mode == mode)
			tp_cap_merge(&h->damage, b);
	schedule(t, mode);
}

static bool dma_supported(const struct capture_frame *f, const struct tp_wire_buffer *b) {
	const struct tp_wire_capture_options *ops = &f->target->display->capture->options;
	if (!f->dma || b->dmabuf.format != tp_cap_drm_format(f->mode))
		return false;
	for (size_t i = 0; i < ops->format_count; i++)
		if (ops->formats[i].format == b->dmabuf.format &&
			ops->formats[i].modifier == b->dmabuf.modifier)
			return true;
	return false;
}

bool tp_cap_buffer_valid(const struct capture_frame *f, const struct tp_wire_buffer *b) {
	return b && !b->capture_busy && !b->busy &&
		b->width == f->source.width && b->height == f->source.height &&
		(b->pool ? (b->format == tp_cap_shm_format(f->mode) &&
			(!f->manager || b->stride == (uint32_t)b->width * 4)) : dma_supported(f, b));
}

bool tp_cap_has_dma(const struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	if (!t->modes[mode].dma)
		return false;
	const struct tp_wire_capture_options *ops = &t->display->capture->options;
	for (size_t i = 0; i < ops->format_count; i++)
		if (ops->formats[i].format == tp_cap_drm_format(mode))
			return true;
	return false;
}

void tp_cap_frame_acquire(struct capture_frame *f) {
	f->buffer->capture_busy = true;
	f->reserved = true;
	f->pending = true;
	schedule(f->target, f->mode);
}

static void sample_clients(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	const struct tp_wire_capture_sample *sample, bool gpu) {
	const struct capture_mode *m = &t->modes[mode];
	const void *pixels = NULL;
	size_t stride = 0;
	bool read = false;
	for (struct capture_frame *f = t->frames, *next; f; f = next) {
		next = f->next;
		if (f->mode != mode || !frame_eligible(f) || gpu == (f->buffer->pool != NULL))
			continue;
		if (!sample || sample->width != m->width || sample->height != m->height ||
			sample->timestamp.tv_sec < 0 || sample->timestamp.tv_nsec < 0 ||
			sample->timestamp.tv_nsec >= 1000000000) {
			tp_cap_frame_result(f, FAILED_UNKNOWN);
			continue;
		}
		struct tp_wire_capture_box damage = {0, 0, f->source.width, f->source.height};
		f->timestamp = sample->timestamp;
		f->transform = m->transform;
		if (f->session) {
			f->sent_damage = f->session->damage;
			damage = f->damage;
			tp_cap_merge(&damage, f->sent_damage);
		} else {
			f->sent_damage = tp_cap_intersect(f->history->damage, f->source);
			if (f->sent_damage.width) {
				f->sent_damage.x -= f->source.x;
				f->sent_damage.y -= f->source.y;
			}
		}
		bool ok = false;
		int fd = -1;
		if (f->buffer->pool) {
			if (!read && sample->read_shm)
				pixels = sample->read_shm(sample->data, &stride);
			read = true;
			ok = pixels && stride >= (size_t)m->width * 4 &&
				stride <= SIZE_MAX / (size_t)m->height &&
				tp_wire_capture_write_shm(f->buffer, pixels, stride, &f->source, &damage);
		} else if (sample->copy_dmabuf) {
			ok = sample->copy_dmabuf(sample->data, &f->buffer->dmabuf,
				&f->source, &damage, &fd);
		}
		if (ok) {
			if (f->session)
				f->session->damage = (struct tp_wire_capture_box){0};
			else
				f->history->damage = (struct tp_wire_capture_box){0};
		}
		if (fd < 0) {
			tp_cap_frame_result(f, ok ? -1 : FAILED_UNKNOWN);
			continue;
		}
		f->fence = fd;
		if (sample->pin && sample->unpin) {
			f->source_pin = sample->pin(sample->data);
			f->source_unpin = sample->unpin;
		}
		f->result = ok ? -1 : FAILED_UNKNOWN;
		f->job_prev = &t->display->capture->jobs;
		f->job_next = *f->job_prev;
		if (f->job_next)
			f->job_next->job_prev = &f->job_next;
		*f->job_prev = f;
		if (tam_loop_watch(t->display->loop, fd, TAM_FD_READ, fence_ready, f) < 0) {
			/* The job already owns the destination. Drain it before
			 * releasing the buffer if the event loop cannot watch it. */
			tp_cap_wait_fence(fd);
			fence_ready(fd, 0, f);
		}
	}
}

void tp_wire_capture_sample(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	const struct tp_wire_capture_sample *sample) {
	if ((unsigned)mode > TP_WIRE_CAPTURE_CURSOR || !tp_cap_available(t, mode))
		return;
	struct capture_mode *m = &t->modes[mode];
	m->requested = false;
	if (mode == TP_WIRE_CAPTURE_CURSOR && !t->cursor_visible)
		return;
	/* Submit GPU copies before a SHM reader borrows the source mapping.
	 * A renderer import can itself need data-pointer access. */
	sample_clients(t, mode, sample, true);
	sample_clients(t, mode, sample, false);
}
