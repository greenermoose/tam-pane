/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lock_idle_internal.h"
#include "shell_internal.h"
#include "surface_state.h"

#include <stdlib.h>
#include <time.h>

struct tp_wire_idle_notification {
	struct tp_wire_idle_notification *next, **prev;
	struct tp_wire_client *client;
	uint64_t created;
	uint32_t id, timeout;
	bool input_only;
};

struct tp_wire_idle_inhibitor {
	struct tp_wire_idle_inhibitor *next, **prev;
	struct tp_wire_surface *surface;
};

static uint64_t monotonic_ns(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000 + (uint64_t)ts.tv_nsec;
}

static void unlink_notification(struct tp_wire_idle_notification *n) {
	*n->prev = n->next;
	if (n->next)
		n->next->prev = n->prev;
}

static void link_notification(struct tp_wire_idle_notification **head,
	struct tp_wire_idle_notification *n) {
	n->prev = head;
	n->next = *head;
	if (*head)
		(*head)->prev = &n->next;
	*head = n;
}

static void mark_idle(struct tp_wire_lock_idle *s, struct tp_wire_idle_notification *n) {
	unlink_notification(n);
	link_notification(&s->idled, n);
	tp_wire_event(n->client, n->id, 0, NULL, 0);
}

static uint64_t deadline(const struct tp_wire_lock_idle *s,
	const struct tp_wire_idle_notification *n) {
	uint64_t start = n->created > s->last_activity ? n->created : s->last_activity;
	if (!n->input_only && start < s->uninhibited_at)
		start = s->uninhibited_at;
	return start + (uint64_t)n->timeout * 1000000;
}

static bool timer_elapsed(void *data);

static void cancel_timer(struct tp_wire_display *d) {
	struct tp_wire_lock_idle *s = d->lock_idle;
	tam_loop_timer_cancel(d->loop, s->timer);
	s->timer = 0;
}

static void arm_earlier(struct tp_wire_display *d, uint64_t due, uint64_t now) {
	struct tp_wire_lock_idle *s = d->lock_idle;
	if (due == UINT64_MAX || (s->timer && s->timer_due <= due))
		return;
	cancel_timer(d);
	uint64_t delay = due > now ? (due - now + 999999) / 1000000 : 0;
	s->timer = tam_loop_timer(d->loop, delay, timer_elapsed, d);
	if (s->timer < 0) {
		s->timer = 0;
		for (struct tp_wire_idle_notification *n = s->pending; n; n = n->next)
			if (n->input_only || !s->inhibited)
				tp_wire_nomem(n->client);
		return;
	}
	s->timer_due = due;
}

static void activate_pending(struct tp_wire_display *d,
	struct tp_wire_idle_notification *n, uint64_t now) {
	struct tp_wire_lock_idle *s = d->lock_idle;
	if (!n->input_only && s->inhibited)
		return;
	if (!n->timeout)
		mark_idle(s, n);
	else
		arm_earlier(d, deadline(s, n), now);
}

static uint64_t earliest(struct tp_wire_lock_idle *s) {
	uint64_t next_due = UINT64_MAX;
	for (struct tp_wire_idle_notification *n = s->pending, *next; n; n = next) {
		next = n->next;
		if (!n->input_only && s->inhibited)
			continue;
		if (!n->timeout) {
			mark_idle(s, n);
			continue;
		}
		uint64_t due = deadline(s, n);
		if (due < next_due)
			next_due = due;
	}
	return next_due;
}

static bool timer_elapsed(void *data) {
	struct tp_wire_display *d = data;
	struct tp_wire_lock_idle *s = d->lock_idle;
	uint64_t now = monotonic_ns(), next_due = UINT64_MAX;
	s->timer = 0;
	for (struct tp_wire_idle_notification *n = s->pending, *next; n; n = next) {
		next = n->next;
		if (!n->input_only && s->inhibited)
			continue;
		uint64_t due = deadline(s, n);
		if (due <= now) {
			mark_idle(s, n);
		} else if (due < next_due) {
			next_due = due;
		}
	}
	arm_earlier(d, next_due, now);
	return false;
}

void tp_wire_idle_activity(struct tp_wire_display *d) {
	struct tp_wire_lock_idle *s = d ? d->lock_idle : NULL;
	if (!s || s->stopping || (!s->pending && !s->idled))
		return;
	uint64_t now = monotonic_ns();
	s->last_activity = now;
	for (struct tp_wire_idle_notification *n = s->idled, *next; n; n = next) {
		next = n->next;
		unlink_notification(n);
		link_notification(&s->pending, n);
		tp_wire_event(n->client, n->id, 1, NULL, 0);
		activate_pending(d, n, now);
	}
}

static void destroy_notification(void *data) {
	struct tp_wire_idle_notification *n = data;
	if (!n)
		return;
	struct tp_wire_display *d = n->client->display;
	unlink_notification(n);
	if (!d->lock_idle->pending)
		cancel_timer(d);
	free(n);
}

static const struct tp_wire_handlers notification_handlers = {
	.request = tp_wire_destroy_request, .destroy = destroy_notification,
};

static void idle_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	uint32_t id = r->args[0].n;
	if (!tp_wire_seat_has_resource(c, r->args[2].o)) {
		tp_wire_bind_child(c, id, &notification_handlers, NULL);
		return;
	}
	struct tp_wire_idle_notification *n = calloc(1, sizeof(*n));
	if (!n) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &notification_handlers, n)) {
		free(n);
		return;
	}
	struct tp_wire_lock_idle *s = c->display->lock_idle;
	*n = (struct tp_wire_idle_notification){
		.client = c, .id = id, .timeout = r->args[1].u,
		.created = monotonic_ns(), .input_only = r->opcode == 2,
	};
	link_notification(&s->pending, n);
	activate_pending(c->display, n, n->created);
}

const struct tp_wire_handlers tp_wire_idle_manager_handlers = {.request = idle_request};

void tp_wire_idle_recheck(struct tp_wire_display *d) {
	struct tp_wire_lock_idle *s = d->lock_idle;
	if (!s || s->stopping)
		return;
	bool inhibited = false;
	for (struct tp_wire_idle_inhibitor *i = s->inhibitors; i; i = i->next)
		if (i->surface->idle_visible && i->surface->current.state.buffer &&
			(!s->locked || tp_wire_lock_focus_allowed(i->surface))) {
			inhibited = true;
			break;
		}
	if (s->local_inhibited != inhibited) {
		s->local_inhibited = inhibited;
		if (s->options.idle_inhibited_changed)
			s->options.idle_inhibited_changed(inhibited, s->options.data);
	}
	inhibited = s->local_inhibited || s->external_inhibited;
	if (s->inhibited == inhibited)
		return;
	s->inhibited = inhibited;
	uint64_t now = monotonic_ns();
	if (!inhibited)
		s->uninhibited_at = now;
	cancel_timer(d);
	arm_earlier(d, earliest(s), now);
}

void tp_wire_idle_external_inhibited(struct tp_wire_display *d, bool inhibited) {
	struct tp_wire_lock_idle *s = d ? d->lock_idle : NULL;
	if (s && s->external_inhibited != inhibited) {
		s->external_inhibited = inhibited;
		tp_wire_idle_recheck(d);
	}
}

void tp_wire_idle_surface_visible(struct tp_wire_surface *surface, bool visible) {
	if (surface && surface->idle_visible != visible) {
		surface->idle_visible = visible;
		if (surface->idle_inhibitors)
			tp_wire_idle_recheck(surface->client->display);
	}
}

static void detach_inhibitor(struct tp_wire_idle_inhibitor *i) {
	*i->prev = i->next;
	if (i->next)
		i->next->prev = i->prev;
	i->surface->idle_inhibitors--;
	i->surface = NULL;
}

static void destroy_inhibitor(void *data) {
	struct tp_wire_idle_inhibitor *i = data;
	if (i->surface) {
		struct tp_wire_display *d = i->surface->client->display;
		detach_inhibitor(i);
		tp_wire_idle_recheck(d);
	}
	free(i);
}

void tp_wire_idle_surface_gone(struct tp_wire_surface *surface) {
	struct tp_wire_display *d = surface->client->display;
	if (!surface->idle_inhibitors)
		return;
	for (struct tp_wire_idle_inhibitor *i = d->lock_idle->inhibitors, *next; i; i = next) {
		next = i->next;
		if (i->surface == surface)
			detach_inhibitor(i);
	}
	tp_wire_idle_recheck(d);
}

static const struct tp_wire_handlers inhibitor_handlers = {
	.request = tp_wire_destroy_request, .destroy = destroy_inhibitor,
};

static void inhibit_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_surface *surface = tp_wire_surface_get(c, r->args[1].o);
	if (!surface) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid inhibitor surface");
		return;
	}
	struct tp_wire_idle_inhibitor *i = calloc(1, sizeof(*i));
	if (!i) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, r->args[0].n, &inhibitor_handlers, i)) {
		free(i);
		return;
	}
	struct tp_wire_idle_inhibitor **head = &c->display->lock_idle->inhibitors;
	i->surface = surface;
	surface->idle_inhibitors++;
	i->prev = head;
	i->next = *head;
	if (*head)
		(*head)->prev = &i->next;
	*head = i;
	tp_wire_idle_recheck(c->display);
}

const struct tp_wire_handlers tp_wire_inhibit_manager_handlers = {.request = inhibit_request};

void tp_wire_lock_idle_finish(struct tp_wire_display *d) {
	if (!d->lock_idle)
		return;
	cancel_timer(d);
	free(d->lock_idle);
	d->lock_idle = NULL;
}
