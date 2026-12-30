/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "seat_private.h"

void tp_wire_seat_pointer_frame(struct tp_wire_seat *s) {
	for (struct tp_wire_seat_resource *res = tp_seat_pointers(s); res; res = res->next) {
		if (res->has_frame && res->version >= 5)
			tp_seat_resource_event(res, 5, NULL, 0);
		res->has_frame = res->has_source = false;
	}
	s->frame_has_source = false;
}

void tp_seat_pointer_enter(struct tp_wire_seat *s, struct tp_wire_seat_resource *res) {
	union tam_wire_arg args[] = {{.u = s->pointer_serial}, {.o = s->pointer_focus->id},
		{.f = s->x}, {.f = s->y}};
	tp_seat_resource_event(res, 0, args, 4);
	if (res->version >= 5)
		tp_seat_resource_event(res, 5, NULL, 0);
}

void tp_seat_set_pointer_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	int32_t x, int32_t y, bool notify_leave) {
	if (s->pointer_focus == surface)
		return;
	s->hover.width = 0;
	if (notify_leave) {
		tp_wire_seat_pointer_frame(s);
		tp_seat_leave(s, tp_seat_pointers(s), s->pointer_focus, 1, true);
	} else {
		for (struct tp_wire_seat_resource *res = tp_seat_pointers(s); res; res = res->next)
			res->has_frame = res->has_source = false;
	}
	s->frame_has_source = false;
	memset(s->scroll, 0, sizeof(s->scroll));
	tp_wire_shell_forget_input(s->pointer_focus, true);
	s->grab_serial = 0;
	if (surface && s->last_pointer_client != surface->client) {
		++s->pointer_client_generation;
		s->last_pointer_client = surface->client;
	}
	s->pointer_focus = surface;
	s->pointer_serial = surface ? tp_seat_next_serial(s) : 0;
	s->x = x;
	s->y = y;
	tp_seat_cursor_default(s);
	for (struct tp_wire_seat_resource *res = tp_seat_pointers(s); res; res = res->next)
		tp_seat_pointer_enter(s, res);
}

bool tp_wire_seat_drag_begin(struct tp_wire_surface *origin, uint32_t serial,
	uint32_t *button, int32_t *x, int32_t *y) {
	struct tp_wire_seat *s = origin->client->display->seat;
	if (!serial || serial != s->grab_serial || s->button_count != 1 ||
		s->pointer_focus != origin)
		return false;
	*button = s->grab_button;
	*x = s->x;
	*y = s->y;
	s->swallowed[*button / 64] |= UINT64_C(1) << (*button % 64);
	s->drag_hit = origin;
	s->drag_x = *x;
	s->drag_y = *y;
	tp_seat_set_pointer_focus(s, NULL, 0, 0, true);
	return true;
}

void tp_wire_seat_data_reset(struct tp_wire_display *d) {
	d->seat->grab_serial = 0;
	d->seat->last_keyboard_client = NULL;
	d->seat->last_pointer_client = NULL;
	memset(d->seat->stamps, 0, sizeof(d->seat->stamps));
}

void tp_wire_seat_drag_end(struct tp_wire_display *d) {
	d->seat->drag_hit = NULL;
}

void tp_wire_seat_pointer_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	int32_t x, int32_t y) {
	if (surface && (!(s->capabilities & TP_WIRE_POINTER) ||
		surface->client->display != s->display || tp_seat_is_icon(surface) || !tp_seat_focus_allowed(surface)))
		return;
	struct tp_wire_data *d = s->display->data_device;
	if (d && d->origin) {
		s->drag_hit = surface;
		s->drag_x = x;
		s->drag_y = y;
		tp_wire_drag_target(d, surface, x, y);
		return;
	}
	tp_seat_set_pointer_focus(s, surface, x, y, true);
}

void tp_wire_seat_motion(struct tp_wire_seat *s, uint32_t time, int32_t x, int32_t y) {
	struct tp_wire_data *d = s->display->data_device;
	if (d && d->origin) {
		s->drag_x = x;
		s->drag_y = y;
		tp_wire_drag_motion(d, time, x, y);
		return;
	}
	if (x == s->x && y == s->y)
		return;
	s->x = x;
	s->y = y;
	union tam_wire_arg args[] = {{.u = time}, {.f = x}, {.f = y}};
	for (struct tp_wire_seat_resource *res = tp_seat_pointers(s); res; res = res->next) {
		tp_seat_resource_event(res, 2, args, 3);
		res->has_frame = true;
	}
}

static bool drag_button(struct tp_wire_seat *s, uint32_t time,
	uint32_t button, bool pressed) {
	if (!(s->capabilities & TP_WIRE_POINTER) || button >= KEY_CNT)
		return true;
	uint64_t bit = UINT64_C(1) << (button % 64);
	uint64_t *held = &s->buttons[button / 64];
	uint64_t *swallowed = &s->swallowed[button / 64];
	if (!!(*held & bit) == pressed)
		return true;
	*held ^= bit;
	if (pressed)
		++s->button_count;
	else {
		--s->button_count;
		if (button == s->grab_button)
			s->grab_serial = 0;
	}
	struct tp_wire_data *d = s->display->data_device;
	if (d->origin) {
		if (pressed)
			*swallowed |= bit;
		else {
			*swallowed &= ~bit;
			struct tp_wire_surface *hit = s->drag_hit;
			tp_wire_drag_release(d, button);
			if (!d->origin)
				tp_wire_seat_pointer_focus(s, hit, s->drag_x, s->drag_y);
		}
		return true;
	}
	if (!pressed && (*swallowed & bit)) {
		*swallowed &= ~bit;
		return true;
	}
	return false;
}

bool tp_wire_seat_buttons_held(const struct tp_wire_seat *s) {
	return s && s->button_count;
}

uint32_t tp_wire_seat_button(struct tp_wire_seat *s, uint32_t time,
	uint32_t button, bool pressed) {
	s->hover.width = 0;
	if (s->display->data_device && drag_button(s, time, button, pressed))
		return 0;
	struct tp_wire_seat_resource *res = tp_seat_pointers(s);
	if (!res)
		return 0;
	uint32_t serial = tp_seat_next_serial(s);
	if (pressed && s->button_count == 1) {
		s->grab_serial = serial;
		s->grab_button = button;
	}
	tp_seat_stamp(s, serial, true);
	union tam_wire_arg args[] = {{.u = serial}, {.u = time}, {.u = button}, {.u = pressed}};
	for (; res; res = res->next) {
		tp_seat_resource_event(res, 3, args, 4);
		res->has_frame = true;
	}
	if (s->display->shell)
		tp_wire_shell_input(s->pointer_focus, serial, button, true, pressed);
	return serial;
}

void tp_wire_seat_scroll(struct tp_wire_seat *s, const struct tp_wire_scroll *a) {
	if (s->display->data_device && s->display->data_device->origin)
		return;
	struct tp_wire_seat_resource *res = tp_seat_pointers(s);
	if (!res || a->axis > 1 || a->source > 3 || a->relative_direction > 1 ||
		(!a->stop && !a->distance && !a->value120))
		return;
	if (s->frame_has_source && s->frame_source != a->source)
		tp_wire_seat_pointer_frame(s);
	s->frame_has_source = true;
	s->frame_source = a->source;
	int32_t detents = 0, low_distance = 0;
	struct axis_accumulator *acc = &s->scroll[a->axis];
	if (a->stop)
		*acc = (struct axis_accumulator){0};
	else if (a->value120) {
		if (!acc->value120 || (acc->value120 < 0) != (a->value120 < 0))
			*acc = (struct axis_accumulator){0};
		int64_t total = (int64_t)acc->value120 + a->value120;
		detents = total / 120;
		acc->value120 = total % 120;
		acc->distance += a->distance;
		if (detents) {
			low_distance = tp_seat_clamp_fixed(acc->distance);
			acc->distance = 0;
		}
	}
	for (; res; res = res->next) {
		if ((a->stop && res->version < 5) ||
			(!a->stop && a->value120 && res->version < 8 && !detents))
			continue;
		if (res->version >= 5 && !res->has_source) {
			uint32_t source = a->source == 3 && res->version < 6 ? 0 : a->source;
			tp_seat_resource_event(res, 6, &(union tam_wire_arg){.u = source}, 1);
			res->has_source = true;
		}
		union tam_wire_arg axis[] = {{.u = a->time}, {.u = a->axis}, {.f = a->distance}};
		if (a->stop)
			tp_seat_resource_event(res, 7, axis, 2);
		else {
			if (res->version >= 9) {
				union tam_wire_arg direction[] = {{.u = a->axis}, {.u = a->relative_direction}};
				tp_seat_resource_event(res, 10, direction, 2);
			}
			if (a->value120) {
				union tam_wire_arg ticks[] = {{.u = a->axis}, {.i = a->value120}};
				if (res->version >= 8)
					tp_seat_resource_event(res, 9, ticks, 2);
				else {
					axis[2].f = low_distance;
					ticks[1].i = detents;
					if (res->version >= 5)
						tp_seat_resource_event(res, 8, ticks, 2);
				}
			}
			tp_seat_resource_event(res, 4, axis, 3);
		}
		res->has_frame = true;
	}
}
