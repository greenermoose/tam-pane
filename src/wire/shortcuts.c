/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lock_idle_internal.h"
#include "shell_internal.h"
#include "surface_state.h"
#include "tam-pane/wire/seat.h"

#include <stdlib.h>

struct tp_wire_shortcut {
	struct tp_wire_client *client;
	struct tp_wire_surface *surface;
	uint32_t id;
};

bool tp_wire_shortcuts_inhibited(const struct tp_wire_display *d) {
	return d && d->lock_idle && d->lock_idle->shortcut;
}

bool tp_wire_shortcuts_inhibited_by(const struct tp_wire_display *d,
	const struct tp_wire_surface *surface) {
	return tp_wire_shortcuts_inhibited(d) && surface &&
		d->lock_idle->shortcut->surface == surface;
}

static void set_shortcut(struct tp_wire_lock_idle *s, struct tp_wire_shortcut *next) {
	struct tp_wire_shortcut *old = s->shortcut;
	if (old == next)
		return;
	s->shortcut = next;
	if (s->stopping)
		return;
	if (old)
		tp_wire_event(old->client, old->id, 1, NULL, 0);
	if (next)
		tp_wire_event(next->client, next->id, 0, NULL, 0);
	if ((!old || !next) && s->options.shortcuts_changed)
		s->options.shortcuts_changed(next != NULL, s->options.data);
}

void tp_wire_shortcut_focus(struct tp_wire_display *d, struct tp_wire_surface *surface) {
	struct tp_wire_lock_idle *s = d->lock_idle;
	if (s)
		set_shortcut(s, surface && !s->locked ? surface->shortcut : NULL);
}

void tp_wire_shortcut_surface_gone(struct tp_wire_surface *surface) {
	struct tp_wire_shortcut *shortcut = surface->shortcut;
	if (!shortcut)
		return;
	struct tp_wire_lock_idle *state = shortcut->client->display->lock_idle;
	if (state->shortcut == shortcut)
		set_shortcut(state, NULL);
	surface->shortcut = NULL;
	shortcut->surface = NULL;
}

static void destroy_shortcut(void *data) {
	struct tp_wire_shortcut *shortcut = data;
	if (!shortcut)
		return;
	if (shortcut->surface) {
		struct tp_wire_lock_idle *state = shortcut->client->display->lock_idle;
		/* A destroyed wire object cannot receive inactive. */
		shortcut->surface->shortcut = NULL;
		if (state->shortcut == shortcut) {
			state->shortcut = NULL;
			if (!state->stopping && state->options.shortcuts_changed)
				state->options.shortcuts_changed(false, state->options.data);
		}
	}
	free(shortcut);
}

static const struct tp_wire_handlers shortcut_handlers = {
	.request = tp_wire_destroy_request, .destroy = destroy_shortcut,
};

static void shortcut_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	uint32_t id = r->args[0].n;
	struct tp_wire_surface *surface = tp_wire_surface_get(c, r->args[1].o);
	if (!surface) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid shortcut surface");
		return;
	}
	if (!tp_wire_seat_has_resource(c, r->args[2].o)) {
		tp_wire_bind_child(c, id, &shortcut_handlers, NULL);
		return;
	}
	if (surface->shortcut) {
		tp_wire_error(c, r->object_id, 0, "shortcuts already inhibited on seat and surface");
		return;
	}
	struct tp_wire_shortcut *shortcut = calloc(1, sizeof(*shortcut));
	if (!shortcut) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &shortcut_handlers, shortcut)) {
		free(shortcut);
		return;
	}
	*shortcut = (struct tp_wire_shortcut){.client = c, .surface = surface, .id = id};
	surface->shortcut = shortcut;
	tp_wire_shortcut_focus(c->display, tp_wire_seat_keyboard_focused(c->display));
}

const struct tp_wire_handlers tp_wire_shortcut_manager_handlers = {.request = shortcut_request};
