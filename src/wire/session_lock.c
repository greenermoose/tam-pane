/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ime_internal.h"
#include "capture_internal.h"
#include "lock_idle_internal.h"
#include "layer_internal.h"
#include "shell_internal.h"
#include "surface_state.h"
#include "tam-pane/wire/ext-session-lock-v1.h"
#include "tam-pane/wire/ext-idle-notify-v1.h"
#include "tam-pane/wire/idle-inhibit-unstable-v1.h"
#include "tam-pane/wire/keyboard-shortcuts-inhibit-unstable-v1.h"
#include "tam-pane/wire/shell.h"

#include <stdlib.h>

struct tp_wire_lock {
	struct tp_wire_client *client;
	struct tp_wire_lock_surface *surfaces;
	uint32_t id;
	bool acknowledged;
};

struct configure {
	uint32_t serial, width, height;
};

struct tp_wire_lock_surface {
	struct tp_wire_lock_surface *next, **prev;
	struct tp_wire_lock *lock;
	struct tp_wire_surface *surface;
	struct tp_wire_output *output;
	struct configure queue[32], acked, sent;
	uint32_t id;
	unsigned head, count;
};

bool tp_wire_session_locked(const struct tp_wire_display *d) {
	return d && d->lock_idle && d->lock_idle->locked;
}

bool tp_wire_lock_has_owner(const struct tp_wire_display *d) {
	return d && d->lock_idle && d->lock_idle->owner;
}

static void publish_surface(struct tp_wire_lock_surface *ls, struct tp_wire_surface *s) {
	struct tp_wire_lock_idle *state = ls->lock->client->display->lock_idle;
	if (!state->stopping && state->options.lock_surface_changed)
		state->options.lock_surface_changed(ls->output, s, state->options.data);
}

static bool renderable(const struct tp_wire_lock_surface *ls) {
	const struct tp_wire_output_state *o = tp_wire_output_current(ls->output);
	const struct tp_wire_surface_state *s = &ls->surface->current.state;
	return ls->lock->acknowledged && s->buffer &&
		s->width == o->logical_width && s->height == o->logical_height;
}

bool tp_wire_lock_focus_allowed(struct tp_wire_surface *s) {
	while (s) {
		if (s->role_kind == TP_SURFACE_LOCK)
			return s->lock_surface && renderable(s->lock_surface);
		s = tp_wire_surface_parent(s);
	}
	return false;
}

void tp_wire_lock_maybe_ack(struct tp_wire_display *d) {
	struct tp_wire_lock *lock = d->lock_idle ? d->lock_idle->owner : NULL;
	if (!lock || lock->acknowledged || !tp_wire_lock_outputs_ready(d) ||
		(d->lock_idle->options.lock_ready &&
		 !d->lock_idle->options.lock_ready(d->lock_idle->options.data)) ||
		!tp_wire_event(lock->client, lock->id, 0, NULL, 0))
		return;
	lock->acknowledged = true;
	for (struct tp_wire_lock_surface *ls = lock->surfaces; ls; ls = ls->next)
		if (renderable(ls))
			publish_surface(ls, ls->surface);
	tp_wire_idle_recheck(d);
}

static void configure(struct tp_wire_lock_surface *ls) {
	const struct tp_wire_output_state *o = tp_wire_output_current(ls->output);
	struct configure next = {.width = o->logical_width, .height = o->logical_height};
	if (ls->count == 32 || (next.width == ls->sent.width && next.height == ls->sent.height))
		return;
	struct tp_wire_client *c = ls->lock->client;
	if (++c->display->serial == 0)
		++c->display->serial;
	next.serial = c->display->serial;
	union tam_wire_arg args[] = {{.u = next.serial}, {.u = next.width}, {.u = next.height}};
	if (tp_wire_event(c, ls->id, 0, args, 3)) {
		ls->queue[(ls->head + ls->count++) % 32] = next;
		ls->sent = next;
	}
}

static void detach_surface(struct tp_wire_lock_surface *ls) {
	if (!ls->surface)
		return;
	struct tp_wire_surface *surface = ls->surface;
	surface->lock_surface = NULL;
	ls->surface = NULL;
	*ls->prev = ls->next;
	if (ls->next)
		ls->next->prev = ls->prev;
	struct tp_wire_display *d = ls->lock->client->display;
	if (!d->lock_idle->stopping) {
		tp_wire_seat_shell_unmap(surface);
		publish_surface(ls, NULL);
	}
	ls->lock = NULL;
	ls->output = NULL;
	tp_wire_idle_recheck(d);
}

static void surface_destroy(void *data) {
	struct tp_wire_lock_surface *ls = data;
	if (ls) {
		detach_surface(ls);
		free(ls);
	}
}

static void surface_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_lock_surface *ls = data;
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!ls || !ls->surface)
		return;
	for (unsigned i = 0; i < ls->count; ++i) {
		unsigned slot = (ls->head + i) % 32;
		if (ls->queue[slot].serial == r->args[0].u) {
			ls->acked = ls->queue[slot];
			ls->head = (slot + 1) % 32;
			ls->count -= i + 1;
			configure(ls);
			return;
		}
	}
	tp_wire_error(c, ls->id, 3, "unknown lock configure serial");
}

static const struct tp_wire_handlers surface_handlers = {
	.request = surface_request, .destroy = surface_destroy,
};

bool tp_wire_lock_precommit(struct tp_wire_surface *s) {
	struct tp_wire_lock_surface *ls = s->lock_surface;
	if (!ls)
		return true;
	const struct tp_wire_surface_state *pending = &s->pending.state;
	if (!ls->acked.serial)
		tp_wire_error(s->client, ls->id, 0, "commit before lock configure acknowledgment");
	else if (!pending->buffer)
		tp_wire_error(s->client, ls->id, 1, "null lock buffer");
	else if (pending->width != (int32_t)ls->acked.width ||
			 pending->height != (int32_t)ls->acked.height)
		tp_wire_error(s->client, ls->id, 2, "lock surface dimensions differ from configure");
	else
		return true;
	return false;
}

void tp_wire_lock_surface_committed(struct tp_wire_surface *s) {
	struct tp_wire_lock_surface *ls = s->lock_surface;
	if (ls && renderable(ls))
		publish_surface(ls, s);
}

void tp_wire_lock_surface_gone(struct tp_wire_surface *s) {
	if (s->lock_surface)
		detach_surface(s->lock_surface);
}

void tp_wire_lock_output_changed(struct tp_wire_output *o) {
	struct tp_wire_lock_idle *state = tp_wire_output_display(o)->lock_idle;
	for (struct tp_wire_lock_surface *ls = state && state->owner ? state->owner->surfaces : NULL;
		 ls; ls = ls->next) {
		if (ls->output != o)
			continue;
		configure(ls);
		bool visible = renderable(ls);
		if (!visible)
			tp_wire_seat_shell_unmap(ls->surface);
		publish_surface(ls, visible ? ls->surface : NULL);
		tp_wire_idle_recheck(ls->lock->client->display);
		return;
	}
}

void tp_wire_lock_output_gone(struct tp_wire_output *o) {
	struct tp_wire_lock_idle *state = tp_wire_output_display(o)->lock_idle;
	for (struct tp_wire_lock_surface *ls = state && state->owner ? state->owner->surfaces : NULL;
		 ls; ls = ls->next) {
		if (ls->output == o) {
			detach_surface(ls);
			return;
		}
	}
}

static void lock_destroy(void *data) {
	struct tp_wire_lock *lock = data;
	if (!lock)
		return;
	struct tp_wire_lock_idle *state = lock->client->display->lock_idle;
	while (lock->surfaces)
		detach_surface(lock->surfaces);
	if (state->owner == lock)
		state->owner = NULL;
	free(lock);
}

static void make_surface(struct tp_wire_client *c, struct tam_wire_closure *r,
	struct tp_wire_lock *lock) {
	const union tam_wire_arg *a = r->args;
	struct tp_wire_output *o = tp_wire_output_from_resource(c, a[2].o);
	if (!lock || !o) {
		tp_wire_bind_child(c, a[0].n, &surface_handlers, NULL);
		return;
	}
	struct tp_wire_surface *s = tp_wire_surface_get(c, a[1].o);
	for (struct tp_wire_lock_surface *ls = lock->surfaces; ls; ls = ls->next)
		if (ls->output == o) {
			tp_wire_error(c, lock->id, 3, "duplicate lock output");
			return;
		}
	if (!s || s->role_kind || s->window) {
		tp_wire_error(c, lock->id, 2, "surface already has a role");
		return;
	}
	if (s->pending.state.buffer || s->current.state.buffer || s->had_buffer) {
		tp_wire_error(c, lock->id, 4, "surface already has a buffer");
		return;
	}
	struct tp_wire_lock_surface *ls = calloc(1, sizeof(*ls));
	if (!ls) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, a[0].n, &surface_handlers, ls)) {
		free(ls);
		return;
	}
	ls->id = a[0].n;
	ls->lock = lock;
	ls->output = o;
	ls->surface = s;
	ls->prev = &lock->surfaces;
	ls->next = lock->surfaces;
	if (ls->next)
		ls->next->prev = &ls->next;
	lock->surfaces = ls;
	s->lock_surface = ls;
	s->role_kind = TP_SURFACE_LOCK;
	configure(ls);
}

static void lock_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_lock *lock = data;
	if (r->opcode == 1) {
		make_surface(c, r, lock);
		return;
	}
	bool acknowledged = lock && lock->acknowledged;
	if (r->opcode == 0 && acknowledged) {
		tp_wire_error(c, r->object_id, 0, "locked object requires unlock_and_destroy");
		return;
	}
	if (r->opcode == 2 && !acknowledged) {
		tp_wire_error(c, r->object_id, 1, "session lock was never acknowledged");
		return;
	}
	/* Destroying a pending request abandons its owner but keeps the cover. */
	tp_wire_destroy_request(c, r, data);
	if (!acknowledged)
		return;
	struct tp_wire_display *d = c->display;
	struct tp_wire_lock_idle *state = d->lock_idle;
	tp_wire_seat_lock_reset(d);
	state->locked = false;
	tp_wire_ime_sync_grab(d);
	tp_wire_shell_locked(d, false);
	tp_wire_idle_recheck(d);
	if (state->options.lock_changed)
		state->options.lock_changed(false, state->options.data);
}

static const struct tp_wire_handlers lock_handlers = {
	.request = lock_request, .destroy = lock_destroy,
};

static void lock_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_display *d = c->display;
	struct tp_wire_lock_idle *state = d->lock_idle;
	uint32_t id = r->args[0].n;
	if (state->owner || (state->options.lock_allowed &&
		!state->options.lock_allowed(state->options.data))) {
		if (tp_wire_bind_child(c, id, &lock_handlers, NULL))
			tp_wire_event(c, id, 1, NULL, 0);
		return;
	}
	struct tp_wire_lock *lock = calloc(1, sizeof(*lock));
	if (!lock) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &lock_handlers, lock)) {
		free(lock);
		return;
	}
	lock->client = c;
	lock->id = id;
	state->owner = lock;
	if (!state->locked) {
		state->locked = true;
		tp_wire_ime_lock(d);
		tp_wire_capture_lock(d);
		tp_wire_shell_locked(d, true);
		tp_wire_seat_lock_reset(d);
		tp_wire_idle_recheck(d);
		if (state->options.lock_changed)
			state->options.lock_changed(true, state->options.data);
	}
	tp_wire_lock_outputs_reset(d);
	tp_wire_lock_maybe_ack(d);
}

const struct tp_wire_handlers tp_wire_lock_manager_handlers = {.request = lock_manager_request};

static void bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	tp_wire_bind_child(c, id, data, NULL);
}

bool tp_wire_lock_idle_enable(struct tp_wire_display *d, const struct tp_wire_lock_idle_options *ops) {
	if (!d || !d->surface_server || !d->seat || d->lock_idle || d->clients || d->socket.fd >= 0)
		return false;
	struct tp_wire_lock_idle *state = calloc(1, sizeof(*state));
	if (!state)
		return false;
	if (ops)
		state->options = *ops;
	const struct {
		const struct tam_wire_interface *iface;
		const struct tp_wire_handlers *handlers;
	} protocols[] = {
		{&tam_wire_ext_session_lock_manager_v1_interface, &tp_wire_lock_manager_handlers},
		{&tam_wire_ext_idle_notifier_v1_interface, &tp_wire_idle_manager_handlers},
		{&tam_wire_zwp_idle_inhibit_manager_v1_interface, &tp_wire_inhibit_manager_handlers},
		{&tam_wire_zwp_keyboard_shortcuts_inhibit_manager_v1_interface, &tp_wire_shortcut_manager_handlers},
	};
	uint32_t globals[4] = {0};
	for (unsigned i = 0; i < 4; ++i) {
		globals[i] = tp_wire_global_add(d, protocols[i].iface, protocols[i].iface->version,
			bind, (void *)protocols[i].handlers, NULL);
		if (!globals[i]) {
			while (i)
				tp_wire_global_remove(d, globals[--i]);
			free(state);
			return false;
		}
	}
	d->lock_idle = state;
	return true;
}
