/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "capture_internal.h"
#include "desktop_internal.h"
#include "lock_idle_internal.h"
#include "tam-pane/geom.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/ext-image-capture-source-v1.h"
#include "tam-pane/wire/ext-image-copy-capture-v1.h"
#include "tam-pane/wire/wlr-screencopy-unstable-v1.h"
#include <libdrm/drm_fourcc.h>
#include <errno.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { SHM_ARGB, SHM_XRGB };
enum { FAILED_UNKNOWN, FAILED_CONSTRAINTS, FAILED_STOPPED };
enum { SC_BUFFER, SC_FLAGS, SC_READY, SC_FAILED, SC_DAMAGE, SC_DMA, SC_DONE };
enum { EXT_TRANSFORM, EXT_DAMAGE, EXT_TIME, EXT_READY, EXT_FAILED };

struct capture_mode {
	int32_t width, height;
	uint32_t transform;
	bool dma, requested;
};

struct tp_wire_capture_server {
	struct tp_wire_capture_options options;
	struct tp_wire_capture *targets;
	struct capture_frame *jobs;
};

struct tp_wire_capture {
	struct tp_wire_capture *next, **prev;
	struct tp_wire_display *display;
	const void *owner;
	struct tp_wire_output *output;
	struct capture_mode modes[3];
	struct capture_session *sessions;
	struct capture_frame *frames;
	struct capture_cursor *cursors;
	struct capture_history *history;
	size_t refs;
	int32_t x, y, hx, hy;
	bool cursor_visible;
};

struct capture_session {
	struct capture_session *next, **prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	struct capture_frame *frame;
	struct tp_wire_capture_box damage;
	uint32_t id;
	enum tp_wire_capture_mode mode;
	bool stopped;
};

struct capture_cursor {
	struct capture_cursor *next, **prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	uint32_t id;
	bool created, visible;
};

struct capture_manager {
	struct capture_history *history;
	size_t refs;
};

struct capture_history {
	struct capture_history *next, *target_next, **target_prev;
	struct tp_wire_capture *target;
	struct tp_wire_capture_box damage;
	enum tp_wire_capture_mode mode;
};

struct capture_frame {
	struct capture_frame *next, **prev, *job_next, **job_prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	struct capture_session *session;
	struct capture_manager *manager;
	struct capture_history *history;
	struct tp_wire_buffer *buffer;
	struct tp_wire_capture_box source, damage, sent_damage;
	struct timespec timestamp;
	uint32_t id, transform;
	enum tp_wire_capture_mode mode;
	int fence, result;
	bool used, pending, done, dma, with_damage, reserved;
	void *source_pin;
	void (*source_unpin)(void *);
};

static struct tp_wire_capture_box intersect(struct tp_wire_capture_box a,
	struct tp_wire_capture_box b) {
	int64_t x = a.x > b.x ? a.x : b.x, y = a.y > b.y ? a.y : b.y;
	int64_t ar = (int64_t)a.x + a.width, br = (int64_t)b.x + b.width;
	int64_t ab = (int64_t)a.y + a.height, bb = (int64_t)b.y + b.height;
	int64_t r = ar < br ? ar : br, bottom = ab < bb ? ab : bb;
	return x < r && y < bottom ?
		(struct tp_wire_capture_box){x, y, r - x, bottom - y} :
		(struct tp_wire_capture_box){0};
}

static void merge(struct tp_wire_capture_box *a, struct tp_wire_capture_box b) {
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

static struct tp_wire_capture_box extent(const struct capture_mode *m) {
	return (struct tp_wire_capture_box){0, 0, m->width, m->height};
}

static unsigned shm_format(enum tp_wire_capture_mode mode) {
	return mode == TP_WIRE_CAPTURE_CURSOR ? SHM_ARGB : SHM_XRGB;
}

static uint32_t drm_format(enum tp_wire_capture_mode mode) {
	return mode == TP_WIRE_CAPTURE_CURSOR ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
}

static struct tp_wire_capture *target_ref(struct tp_wire_capture *t) {
	if (t)
		t->refs++;
	return t;
}

static void target_unref(void *data) {
	struct tp_wire_capture *t = data;
	if (t && !--t->refs)
		free(t);
}

static bool available(struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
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

static void frame_result(struct capture_frame *f, int result) {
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

static void manager_unref(void *data) {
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

static struct capture_history *history_get(struct capture_manager *m,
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
	h->damage = extent(&t->modes[mode]);
	if (h->target_next)
		h->target_next->target_prev = &h->target_next;
	t->history = h;
	return h;
}

static void session_free(struct capture_session *s) {
	if (s->prev) {
		*s->prev = s->next;
		if (s->next)
			s->next->prev = s->prev;
	}
	target_unref(s->target);
	free(s);
}

static void frame_free(struct capture_frame *f) {
	frame_unlink(f);
	manager_unref(f->manager);
	target_unref(f->target);
	free(f);
}

static void frame_destroy(void *data) {
	struct capture_frame *f = data;
	if (!f)
		return;
	f->client = NULL;
	if (f->fence >= 0 && f->target->owner) {
		struct tp_wire_capture_box full = extent(&f->target->modes[f->mode]);
		if (f->session && !f->session->stopped)
			f->session->damage = full;
		else if (f->history)
			f->history->damage = full;
	}
	if (f->session) {
		f->session->frame = NULL;
		if (!f->session->client)
			session_free(f->session);
		f->session = NULL;
	}
	if (f->fence >= 0) {
		frame_unlink(f);
		return;
	}
	buffer_drop(f);
	frame_free(f);
}

static void wait_fence(int fd) {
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
		struct tp_wire_capture_box full = extent(&f->target->modes[f->mode]);
		if (f->session && !f->session->stopped)
			f->session->damage = full;
		else if (f->history)
			f->history->damage = full;
	}
	frame_result(f, f->result);
	if (!f->client)
		frame_free(f);
}

static bool frame_eligible(const struct capture_frame *f) {
	if (!f->pending || f->fence >= 0)
		return false;
	if (f->session)
		return f->session->damage.width != 0;
	if (!f->with_damage)
		return true;
	return intersect(f->history->damage, f->source).width != 0;
}

static void schedule(struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	if (!available(t, mode) || t->modes[mode].requested ||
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

static void constraints(struct capture_session *s) {
	if (!s->client)
		return;
	const struct capture_mode *m = &s->target->modes[s->mode];
	struct tp_wire_client *c = s->client;
	uint32_t id = s->id;
	union tam_wire_arg wh[] = {{.u = m->width}, {.u = m->height}};
	tp_wire_event(c, id, 0, wh, 2);
	desktop_uint(c, id, 1, shm_format(s->mode));
	if (m->dma) {
		const struct tp_wire_capture_options *ops = &s->target->display->capture->options;
		uint64_t modifiers[128];
		size_t count = 0;
		for (size_t i = 0; i < ops->format_count; i++)
			if (ops->formats[i].format == drm_format(s->mode))
				modifiers[count++] = ops->formats[i].modifier;
		if (count) {
			tp_wire_event(c, id, 2, &(union tam_wire_arg){
				.a = {&ops->device, sizeof(ops->device)}}, 1);
			union tam_wire_arg fmt[] = {{.u = drm_format(s->mode)},
				{.a = {modifiers, count * sizeof(*modifiers)}}};
			tp_wire_event(c, id, 3, fmt, 2);
		}
	}
	tp_wire_event(c, id, 4, NULL, 0);
}

static void session_stop(struct capture_session *s) {
	if (s->stopped)
		return;
	s->stopped = true;
	if (s->frame)
		frame_result(s->frame, FAILED_STOPPED);
	if (s->client)
		tp_wire_event(s->client, s->id, 5, NULL, 0);
}

static void cursor_update(struct capture_cursor *c, bool visible,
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
	t->cursor_visible = visible && available(t, TP_WIRE_CAPTURE_CURSOR);
	for (struct capture_cursor *c = t->cursors; c; c = c->next)
		cursor_update(c, t->cursor_visible, position, hotspot);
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
			frame_result(f, FAILED_STOPPED);
		else if (!stop && f->used)
			frame_result(f, FAILED_CONSTRAINTS);
	}
	for (struct capture_session *s = t->sessions; s; s = s->next) {
		if (s->mode != mode || s->stopped)
			continue;
		if (stop)
			session_stop(s);
		else {
			s->damage = extent(&t->modes[mode]);
			constraints(s);
		}
	}
	for (struct capture_history *h = t->history; h; h = h->target_next)
		if (h->mode == mode)
			h->damage = extent(&t->modes[mode]);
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
				frame_result(f, FAILED_CONSTRAINTS);
		}
		for (struct capture_history *h = t->history; h; h = h->target_next)
			h->damage = extent(&t->modes[h->mode]);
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

static void forget(struct tp_wire_capture *t) {
	for (unsigned mode = 0; mode < 3; mode++)
		reset_mode(t, mode, true);
	while (t->history)
		history_unlink_target(t->history);
	*t->prev = t->next;
	if (t->next)
		t->next->prev = t->prev;
	t->owner = NULL;
	t->output = NULL;
	target_unref(t);
}

void tp_wire_capture_forget(struct tp_wire_display *d, const void *owner) {
	for (struct tp_wire_capture *t = d->capture ? d->capture->targets : NULL; t; t = t->next)
		if (t->owner == owner) {
			forget(t);
			return;
		}
}

void tp_wire_capture_damage(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	const struct tp_wire_capture_box *damage) {
	if ((unsigned)mode > TP_WIRE_CAPTURE_CURSOR || !available(t, mode))
		return;
	struct tp_wire_capture_box bounds = extent(&t->modes[mode]);
	struct tp_wire_capture_box b = damage ? intersect(bounds, *damage) : bounds;
	if (!b.width)
		return;
	for (struct capture_session *s = t->sessions; s; s = s->next)
		if (!s->stopped && s->mode == mode)
			merge(&s->damage, b);
	for (struct capture_history *h = t->history; h; h = h->target_next)
		if (h->mode == mode)
			merge(&h->damage, b);
	schedule(t, mode);
}

static bool dma_supported(const struct capture_frame *f, const struct tp_wire_buffer *b) {
	const struct tp_wire_capture_options *ops = &f->target->display->capture->options;
	if (!f->dma || b->dmabuf.format != drm_format(f->mode))
		return false;
	for (size_t i = 0; i < ops->format_count; i++)
		if (ops->formats[i].format == b->dmabuf.format &&
			ops->formats[i].modifier == b->dmabuf.modifier)
			return true;
	return false;
}

static bool buffer_valid(const struct capture_frame *f, const struct tp_wire_buffer *b) {
	return b && !b->capture_busy && !b->busy &&
		b->width == f->source.width && b->height == f->source.height &&
		(b->pool ? (b->format == shm_format(f->mode) &&
			(!f->manager || b->stride == (uint32_t)b->width * 4)) : dma_supported(f, b));
}

static bool has_dma(const struct tp_wire_capture *t, enum tp_wire_capture_mode mode) {
	if (!t->modes[mode].dma)
		return false;
	const struct tp_wire_capture_options *ops = &t->display->capture->options;
	for (size_t i = 0; i < ops->format_count; i++)
		if (ops->formats[i].format == drm_format(mode))
			return true;
	return false;
}

static void frame_acquire(struct capture_frame *f) {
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
			frame_result(f, FAILED_UNKNOWN);
			continue;
		}
		struct tp_wire_capture_box damage = {0, 0, f->source.width, f->source.height};
		f->timestamp = sample->timestamp;
		f->transform = m->transform;
		if (f->session) {
			f->sent_damage = f->session->damage;
			damage = f->damage;
			merge(&damage, f->sent_damage);
		} else {
			f->sent_damage = intersect(f->history->damage, f->source);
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
			frame_result(f, ok ? -1 : FAILED_UNKNOWN);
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
			wait_fence(fd);
			fence_ready(fd, 0, f);
		}
	}
}

void tp_wire_capture_sample(struct tp_wire_capture *t, enum tp_wire_capture_mode mode,
	const struct tp_wire_capture_sample *sample) {
	if ((unsigned)mode > TP_WIRE_CAPTURE_CURSOR || !available(t, mode))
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
		merge(&f->damage, intersect(b, (struct tp_wire_capture_box){0, 0, INT32_MAX, INT32_MAX}));
		return;
	}
	if (!f->buffer) {
		tp_wire_error(c, f->id, 1, "capture requires an attached buffer");
		return;
	}
	f->used = true;
	f->source = extent(&f->target->modes[f->mode]);
	f->damage = intersect(f->damage, f->source);
	f->dma = has_dma(f->target, f->mode);
	if (!buffer_valid(f, f->buffer)) {
		frame_result(f, FAILED_CONSTRAINTS);
		return;
	}
	frame_acquire(f);
}

static const struct tp_wire_handlers ext_frame_handlers = {
	.request = ext_frame_request, .destroy = frame_destroy,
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
	if (!buffer_valid(f, buffer)) {
		tp_wire_error(c, f->id, 1, "invalid screencopy buffer");
		return;
	}
	f->used = true;
	f->with_damage = r->opcode == 2;
	f->buffer = tp_wire_buffer_lock(buffer);
	frame_acquire(f);
}

static const struct tp_wire_handlers sc_frame_handlers = {
	.request = sc_frame_request, .destroy = frame_destroy,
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
	*f = (struct capture_frame){.client = c, .id = id, .target = target_ref(t),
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
		session_free(s);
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
		frame_result(f, FAILED_STOPPED);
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
		.target = target_ref(t), .mode = mode};
	if (!available(t, mode)) {
		session_stop(s);
		return;
	}
	s->prev = &t->sessions;
	s->next = t->sessions;
	if (s->next)
		s->next->prev = &s->next;
	t->sessions = s;
	s->damage = extent(&t->modes[mode]);
	constraints(s);
}

static void cursor_destroy(void *data) {
	struct capture_cursor *cursor = data;
	if (cursor->prev) {
		*cursor->prev = cursor->next;
		if (cursor->next)
			cursor->next->prev = cursor->prev;
	}
	target_unref(cursor->target);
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
	*cursor = (struct capture_cursor){.target = target_ref(t), .client = c, .id = id};
	if (!t)
		return;
	cursor->prev = &t->cursors;
	cursor->next = t->cursors;
	if (cursor->next)
		cursor->next->prev = &cursor->next;
	t->cursors = cursor;
	cursor_update(cursor, t->cursor_visible, true, true);
}

static const struct tp_wire_handlers source_handlers = {
	.request = tp_wire_destroy_request, .destroy = target_unref,
};

static void ext_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 2) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_capture *t = tp_wire_resource_data(c, r->args[1].o, &source_handlers);
	if (r->opcode == 1) {
		bool valid = available(t, TP_WIRE_CAPTURE_CURSOR) &&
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
		target_ref(t);
}

static const struct tp_wire_handlers factory_handlers = {.request = factory_request};

static struct tp_wire_capture_box sc_region(const struct capture_mode *m,
	const struct tp_wire_output_state *o, const union tam_wire_arg *a) {
	if (!o || a[2].i <= 0 || a[3].i <= 0)
		return (struct tp_wire_capture_box){0};
	int32_t lw = o->logical_width, lh = o->logical_height;
	struct tp_wire_capture_box logical = intersect(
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
	if (!available(t, mode) || competing)
		goto fail;
	f->source = r->opcode == 0 ? extent(&t->modes[mode]) :
		sc_region(&t->modes[mode], tp_wire_output_current(o), &r->args[3]);
	if (!f->source.width)
		goto fail;
	f->history = history_get(manager, t, mode);
	if (!f->history) {
		tp_wire_nomem(c);
		return;
	}
	f->dma = r->object->version >= 3 && has_dma(t, mode);
	union tam_wire_arg b[] = {{.u = shm_format(mode)}, {.u = f->source.width},
		{.u = f->source.height}, {.u = f->source.width * 4}};
	tp_wire_event(c, id, SC_BUFFER, b, 4);
	if (r->object->version >= 3) {
		if (f->dma) {
			b[0].u = drm_format(mode);
			tp_wire_event(c, id, SC_DMA, b, 3);
		}
		tp_wire_event(c, id, SC_DONE, NULL, 0);
	}
	return;
fail:
	frame_result(f, FAILED_UNKNOWN);
}

static const struct tp_wire_handlers sc_manager_handlers = {
	.request = sc_manager_request, .destroy = manager_unref,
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
		wait_fence(f->fence);
		close(f->fence);
		server->jobs = f->job_next;
		f->fence = -1;
		frame_result(f, FAILED_STOPPED);
		frame_free(f);
	}
	while (server->targets)
		forget(server->targets);
	free(server);
	d->capture = NULL;
}
