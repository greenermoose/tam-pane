/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/output.h"
#include "tam-pane/swapchain.h"
#include "tam-pane/renderer.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

void tp_hw_backend_init(struct tp_hw_backend *b, const struct tp_hw_backend_impl *impl) {
	b->impl = impl;
	tp_signal_init(&b->events.new_output);
	tp_signal_init(&b->events.new_input);
	tp_signal_init(&b->events.destroy);
}
void tp_hw_backend_finish(struct tp_hw_backend *b) {
	tp_signal_emit_mutable(&b->events.destroy, b);
}
void tp_hw_backend_destroy(struct tp_hw_backend *b) {
	if (b)
		b->impl->destroy(b);
}
bool tp_hw_backend_start(struct tp_hw_backend *b) {
	return !b->impl->start || b->impl->start(b);
}
int tp_hw_backend_get_drm_fd(struct tp_hw_backend *b) {
	return b->impl->get_drm_fd ? b->impl->get_drm_fd(b) : -1;
}

void tp_hw_output_state_init(struct tp_hw_output_state *s) {
	*s = (struct tp_hw_output_state){0};
}
void tp_hw_output_state_finish(struct tp_hw_output_state *s) {
	tp_hw_buffer_unlock(s->buffer);
	tp_hw_output_state_init(s);
}
void tp_hw_output_state_set_enabled(struct tp_hw_output_state *s, bool v) {
	s->committed |= TP_HW_OUTPUT_STATE_ENABLED;
	s->enabled = v;
}
void tp_hw_output_state_set_adaptive_sync_enabled(struct tp_hw_output_state *s, bool v) {
	s->committed |= TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED;
	s->adaptive_sync_enabled = v;
}
void tp_hw_output_state_set_scale(struct tp_hw_output_state *s, float v) {
	s->committed |= TP_HW_OUTPUT_STATE_SCALE;
	s->scale = v;
}
void tp_hw_output_state_set_transform(struct tp_hw_output_state *s, enum tp_hw_output_transform v) {
	s->committed |= TP_HW_OUTPUT_STATE_TRANSFORM;
	s->transform = v;
}
void tp_hw_output_state_set_mode(struct tp_hw_output_state *s, struct tp_hw_output_mode *mode) {
	s->committed |= TP_HW_OUTPUT_STATE_MODE;
	s->mode_type = TP_HW_OUTPUT_STATE_MODE_FIXED;
	s->mode = mode;
}
void tp_hw_output_state_set_custom_mode(struct tp_hw_output_state *s, int w, int h, int refresh) {
	s->committed |= TP_HW_OUTPUT_STATE_MODE;
	s->mode_type = TP_HW_OUTPUT_STATE_MODE_CUSTOM;
	s->mode = NULL;
	s->custom_mode.width = w;
	s->custom_mode.height = h;
	s->custom_mode.refresh = refresh;
}
void tp_hw_output_state_set_buffer(struct tp_hw_output_state *s, struct tp_hw_buffer *b) {
	struct tp_hw_buffer *old = s->buffer;
	s->committed |= TP_HW_OUTPUT_STATE_BUFFER;
	s->buffer = tp_hw_buffer_lock(b);
	tp_hw_buffer_unlock(old);
}

static void apply(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	uint32_t c = s->committed;
	if (c & TP_HW_OUTPUT_STATE_MODE) {
		o->current_mode = s->mode;
		o->width = s->mode ? s->mode->width : s->custom_mode.width;
		o->height = s->mode ? s->mode->height : s->custom_mode.height;
		o->refresh = s->mode ? s->mode->refresh : s->custom_mode.refresh;
	}
	if (c & TP_HW_OUTPUT_STATE_ENABLED)
		o->enabled = s->enabled;
	if (c & TP_HW_OUTPUT_STATE_SCALE)
		o->scale = s->scale;
	if (c & TP_HW_OUTPUT_STATE_TRANSFORM)
		o->transform = s->transform;
	if (c & TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED)
		o->adaptive_sync_status = s->adaptive_sync_enabled;
	if (c & TP_HW_OUTPUT_STATE_RENDER_FORMAT)
		o->render_format = s->render_format;
}
void tp_hw_output_init(struct tp_hw_output *o, struct tp_hw_backend *b,
		const struct tp_hw_output_impl *impl, const struct tp_hw_output_state *initial) {
	*o = (struct tp_hw_output){.backend = b, .impl = impl, .scale = 1,
		.render_format = DRM_FORMAT_XRGB8888};
	tp_list_init(&o->modes);
	tp_list_init(&o->addons);
	tp_signal_init(&o->events.frame);
	tp_signal_init(&o->events.commit);
	tp_signal_init(&o->events.present);
	tp_signal_init(&o->events.request_state);
	tp_signal_init(&o->events.destroy);
	if (initial)
		apply(o, initial);
}
bool tp_hw_output_init_render(struct tp_hw_output *o, struct tp_hw_allocator *a,
		struct tp_hw_renderer *r) {
	if (!(a->buffer_caps & r->render_buffer_caps & o->backend->buffer_caps))
		return false;
	o->allocator = a;
	o->renderer = r;
	return true;
}
void tp_hw_output_finish(struct tp_hw_output *o) {
	tp_signal_emit_mutable(&o->events.destroy, o);
	tp_detach_all(&o->addons);
	free(o->name);
	free(o->description);
}
void tp_hw_output_destroy(struct tp_hw_output *o) {
	o->impl->destroy(o);
}
void tp_hw_output_set_name(struct tp_hw_output *o, const char *name) {
	o->name = strdup(name);
}
void tp_hw_output_set_description(struct tp_hw_output *o, const char *desc) {
	o->description = strdup(desc);
}
struct tp_hw_output_mode *tp_hw_output_preferred_mode(struct tp_hw_output *o) {
	struct tp_hw_output_mode *m, *first = NULL;
	tp_list_for_each(m, &o->modes, link) {
		if (m->preferred)
			return m;
		if (!first)
			first = m;
	}
	return first;
}
void tp_hw_output_effective_resolution(struct tp_hw_output *o, int *w, int *h) {
	*w = (o->transform & 1 ? o->height : o->width) / o->scale;
	*h = (o->transform & 1 ? o->width : o->height) / o->scale;
}
size_t tp_hw_output_get_gamma_size(struct tp_hw_output *o) {
	return o->impl->get_gamma_size ? o->impl->get_gamma_size(o) : 0;
}
const struct tp_hw_drm_format_set *tp_hw_output_get_primary_formats(struct tp_hw_output *o, uint32_t caps) {
	return o->impl->get_primary_formats ? o->impl->get_primary_formats(o, caps) : NULL;
}
void tp_hw_output_send_frame(struct tp_hw_output *o) {
	o->frame_pending = false;
	if (o->enabled)
		tp_signal_emit_mutable(&o->events.frame, o);
}
void tp_hw_output_send_present(struct tp_hw_output *o, struct tp_hw_output_event_present *e) {
	e->output = o;
	if (e->presented && !e->when.tv_sec && !e->when.tv_nsec)
		clock_gettime(CLOCK_MONOTONIC, &e->when);
	tp_signal_emit_mutable(&o->events.present, e);
}
void tp_hw_output_send_request_state(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	struct tp_hw_output_event_request_state e = {o, s};
	tp_signal_emit_mutable(&o->events.request_state, &e);
}

/* Only the slow modeset path needs temporary storage. The format probe
 * already supplies a buffer, so it cannot re-enter this allocation path. */
static struct tp_hw_buffer *black_frame(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	struct tp_swapchain chain = {0};
	if (!tp_swapchain_configure_output(&chain, o, o->allocator, s))
		return NULL;
	struct tp_hw_buffer *b = tp_swapchain_acquire(&chain);
	tp_swapchain_finish(&chain);
	if (!b)
		return NULL;
	struct tp_egl_render_pass *pass = tp_egl_begin_pass(o->renderer, b);
	if (pass) {
		tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
			.blend_mode = TP_HW_RENDER_BLEND_MODE_NONE}, NULL);
		if (tp_egl_submit_pass(pass))
			return b;
	}
	tp_hw_buffer_unlock(b);
	return NULL;
}

static bool prepare(struct tp_hw_output *o, struct tp_hw_output_state *s) {
	if (s->adaptive_sync_enabled == o->adaptive_sync_status)
		s->committed &= ~TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED;
	/* Drop an unchanged fixed mode, as wlroots did: the backend then
	 * sees an empty commit and applies nothing, but the caller still
	 * gets a frame (B16). */
	if ((s->committed & TP_HW_OUTPUT_STATE_MODE) &&
			s->mode_type == TP_HW_OUTPUT_STATE_MODE_FIXED &&
			s->mode && s->mode == o->current_mode)
		s->committed &= ~TP_HW_OUTPUT_STATE_MODE;
	uint32_t c = s->committed;
	bool enabled = c & TP_HW_OUTPUT_STATE_ENABLED ? s->enabled : o->enabled;
	int w = o->width, h = o->height;
	if (c & TP_HW_OUTPUT_STATE_MODE) {
		if (s->mode_type == TP_HW_OUTPUT_STATE_MODE_FIXED && !s->mode)
			return false;
		w = s->mode ? s->mode->width : s->custom_mode.width;
		h = s->mode ? s->mode->height : s->custom_mode.height;
	}
	if ((enabled && (w <= 0 || h <= 0)) ||
		((c & TP_HW_OUTPUT_STATE_SCALE) && (!isfinite(s->scale) || s->scale <= 0)) ||
		((c & TP_HW_OUTPUT_STATE_TRANSFORM) && (unsigned)s->transform > 7))
		return false;
	if (c & TP_HW_OUTPUT_STATE_BUFFER)
		return enabled && s->buffer && s->buffer->width == w && s->buffer->height == h;
	if (o->renderer && enabled && (!o->enabled ||
			(c & (TP_HW_OUTPUT_STATE_MODE | TP_HW_OUTPUT_STATE_RENDER_FORMAT)))) {
		s->buffer = black_frame(o, s);
		if (!s->buffer)
			return false;
		s->committed |= TP_HW_OUTPUT_STATE_BUFFER;
	}
	return true;
}
static void committed(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	apply(o, s);
	o->commit_seq++;
	o->frame_pending = o->enabled;
	o->needs_frame = false;
}
static void notify(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	struct tp_hw_output_event_commit e = {o, s};
	tp_signal_emit_mutable(&o->events.commit, &e);
}
static bool submit_one(struct tp_hw_output *o, const struct tp_hw_output_state *state, bool commit) {
	struct tp_hw_output_state s = *state;
	if (!prepare(o, &s))
		return false;
	bool ok = commit ? o->impl->commit(o, &s) : o->impl->test(o, &s);
	if (ok && commit) {
		committed(o, &s);
		notify(o, &s);
	}
	if (s.buffer != state->buffer)
		tp_hw_buffer_unlock(s.buffer);
	return ok;
}
bool tp_hw_output_test_state(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	return submit_one(o, s, false);
}
bool tp_hw_output_commit_state(struct tp_hw_output *o, const struct tp_hw_output_state *s) {
	return submit_one(o, s, true);
}

static bool submit_group(struct tp_hw_backend *b, const struct tp_hw_backend_output_state *states,
		size_t n, bool commit) {
	if (!n)
		return true;
	if (n == 1)
		return submit_one(states->output, &states->base, commit);
	struct tp_hw_backend_output_state *batch = calloc(n, sizeof(*batch));
	if (!batch)
		return false;
	bool ok = false;
	size_t i = 0;
	for (; i < n; i++) {
		batch[i] = states[i];
		if (batch[i].output->backend != b || !prepare(batch[i].output, &batch[i].base))
			goto done;
	}
	if (b->impl->commit && b->impl->test) {
		ok = commit ? b->impl->commit(b, batch, n) : b->impl->test(b, batch, n);
		if (ok && commit) {
			for (i = 0; i < n; i++)
				committed(batch[i].output, &batch[i].base);
			for (i = 0; i < n; i++)
				notify(batch[i].output, &batch[i].base);
		}
	} else {
		for (i = 0; i < n; i++)
			if (!tp_hw_output_test_state(batch[i].output, &batch[i].base))
				goto done;
		if (commit)
			for (i = 0; i < n; i++)
				if (!tp_hw_output_commit_state(batch[i].output, &batch[i].base))
					goto done;
		ok = true;
	}
done:
	for (i = 0; i < n; i++)
		if (batch[i].base.buffer != states[i].base.buffer)
			tp_hw_buffer_unlock(batch[i].base.buffer);
	free(batch);
	return ok;
}
bool tp_hw_backend_test(struct tp_hw_backend *b, const struct tp_hw_backend_output_state *s, size_t n) {
	return submit_group(b, s, n, false);
}
bool tp_hw_backend_commit(struct tp_hw_backend *b, const struct tp_hw_backend_output_state *s, size_t n) {
	return submit_group(b, s, n, true);
}
