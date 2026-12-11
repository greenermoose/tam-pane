/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ime_internal.h"
#include "lock_idle_internal.h"
#include "tam-pane/wire/seat.h"
#include <limits.h>
#include <stdlib.h>

struct tp_wire_ime_popup {
	struct tp_wire_ime_popup *next, **prev;
	struct tp_wire_ime *ime;
	struct tp_wire_surface *surface;
	uint32_t id;
	struct tp_wire_shell_box box, reported;
	bool shown, reported_valid;
};

static bool same(const struct tp_wire_shell_box *a, const struct tp_wire_shell_box *b) {
	return a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height;
}

static int32_t clamp(int64_t v, int64_t low, int64_t high) {
	if (high < low)
		high = low;
	v = v < low ? low : v > high ? high : v;
	return v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

static void popup_hide(struct tp_wire_ime_popup *p) {
	if (p->shown && p->ime->options.popup)
		p->ime->options.popup(p->surface, NULL, p->ime->options.data);
	p->shown = p->reported_valid = false;
}

static void popup_update(struct tp_wire_ime_popup *p) {
	struct tp_wire_ime *ime = p->ime;
	const struct tp_wire_surface_state *s = tp_wire_surface_current(p->surface);
	if (!ime->activation || !ime->have_bounds || !s->buffer || p->surface->client->dead) {
		popup_hide(p);
		return;
	}
	struct tp_wire_shell_box cursor = ime->cursor_set ? ime->cursor : (struct tp_wire_shell_box){0};
	const struct tp_wire_shell_box *b = &ime->bounds;
	int64_t x = (int64_t)ime->x + cursor.x;
	int64_t y = (int64_t)ime->y + cursor.y;
	int64_t top = y + cursor.height;
	int64_t bottom = (int64_t)b->y + b->height;
	if (top + s->height > bottom && y - s->height >= b->y)
		top = y - s->height;
	struct tp_wire_shell_box box = {
		clamp(x, b->x, (int64_t)b->x + b->width - s->width),
		clamp(top, b->y, bottom - s->height), s->width, s->height,
	};
	struct tp_wire_shell_box local = {
		clamp(x - box.x, INT32_MIN, INT32_MAX),
		clamp(y - box.y, INT32_MIN, INT32_MAX), cursor.width, cursor.height,
	};
	if (!p->reported_valid || !same(&local, &p->reported)) {
		union tam_wire_arg args[] = {{.i = local.x}, {.i = local.y},
			{.i = local.width}, {.i = local.height}};
		tp_wire_event(p->surface->client, p->id, 0, args, 4);
		p->reported = local;
		p->reported_valid = true;
	}
	bool changed = !p->shown || !same(&p->box, &box);
	p->shown = true;
	p->box = box;
	if (changed && ime->options.popup)
		ime->options.popup(p->surface, &p->box, ime->options.data);
}

static void popup_detach(struct tp_wire_ime_popup *p) {
	if (!p->surface)
		return;
	popup_hide(p);
	p->surface->ime_popup = NULL;
	*p->prev = p->next;
	if (p->next)
		p->next->prev = p->prev;
	p->surface = NULL;
	p->ime = NULL;
}

static void popup_destroy(void *data) {
	struct tp_wire_ime_popup *p = data;
	if (p) {
		popup_detach(p);
		free(p);
	}
}

static const struct tp_wire_handlers popup_handlers = {
	.request = tp_wire_destroy_request, .destroy = popup_destroy,
};

void tp_wire_ime_popup_create(struct tp_wire_ime *ime, struct tp_wire_client *c,
	uint32_t method, uint32_t id, uint32_t surface) {
	if (!ime) {
		tp_wire_bind_child(c, id, &popup_handlers, NULL);
		return;
	}
	struct tp_wire_surface *s = tp_wire_surface_get(c, surface);
	if (!s || s->role_kind != TP_SURFACE_NO_ROLE || s->window) {
		tp_wire_error(c, method, 0, "surface already has a role");
		return;
	}
	struct tp_wire_ime_popup *p = calloc(1, sizeof(*p));
	if (!p) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &popup_handlers, p)) {
		free(p);
		return;
	}
	*p = (struct tp_wire_ime_popup){.surface = s, .ime = ime,
		.id = id, .prev = &ime->popups, .next = ime->popups};
	if (p->next)
		p->next->prev = &p->next;
	ime->popups = p;
	s->role_kind = TP_SURFACE_IME_POPUP;
	s->ime_popup = p;
	if (tp_wire_seat_keyboard_focused(c->display) == s)
		tp_wire_seat_keyboard_focus(c->display->seat, NULL);
	popup_update(p);
}

void tp_wire_ime_popup_update(struct tp_wire_ime *ime) {
	for (struct tp_wire_ime_popup *p = ime->popups; p; p = p->next)
		popup_update(p);
}

void tp_wire_ime_popup_detach_all(struct tp_wire_ime *ime) {
	while (ime->popups)
		popup_detach(ime->popups);
}

void tp_wire_ime_popup_committed(struct tp_wire_surface *s) {
	if (s->ime_popup)
		popup_update(s->ime_popup);
}

void tp_wire_ime_popup_gone(struct tp_wire_surface *s) {
	if (s->ime_popup)
		popup_detach(s->ime_popup);
}

void tp_wire_ime_geometry(struct tp_wire_surface *s, int32_t x, int32_t y,
	const struct tp_wire_shell_box *bounds) {
	struct tp_wire_ime *ime = s->client->display->ime;
	if (!ime || ime->focus != s)
		return;
	ime->x = x;
	ime->y = y;
	ime->have_bounds = bounds && bounds->width > 0 && bounds->height > 0;
	if (ime->have_bounds)
		ime->bounds = *bounds;
	tp_wire_ime_popup_update(ime);
}
