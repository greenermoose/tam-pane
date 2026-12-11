/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "data_internal.h"
#include <limits.h>
#include <tam_wire_protocol.h>

static void source_action(struct tp_wire_data_source *s, uint32_t action) {
	if (s->version >= 3)
		tp_wire_event(s->client, s->id, 5, &(union tam_wire_arg){.u = action}, 1);
}

static void unlink_drop(struct tp_wire_data_offer *o) {
	if (!o->drop_prev)
		return;
	*o->drop_prev = o->drop_next;
	if (o->drop_next)
		o->drop_next->drop_prev = o->drop_prev;
	o->drop_next = NULL;
	o->drop_prev = NULL;
}

static void finish_drop(struct tp_wire_data_offer *o, bool success) {
	struct tp_wire_data_source *s = o->source;
	unlink_drop(o);
	if (s && s->version >= 3) {
		if (success) {
			if (o->asking)
				source_action(s, o->action);
			tp_wire_event(s->client, s->id, 4, NULL, 0);
		} else
			tp_wire_data_cancel_source(s);
	}
	o->finished = success;
	tp_wire_data_offer_revoke(o);
}

static void update_action(struct tp_wire_data_offer *o) {
	struct tp_wire_data_source *s = o->source;
	uint32_t available = o->actions & s->actions;
	uint32_t action = available & o->preferred;
	if (!action)
		action = available & (0u - available);
	if (action == o->action)
		return;
	o->action = action;
	if (o->dropped)
		return;
	source_action(s, action);
	if (o->version >= 3)
		tp_wire_event(o->client, o->id, 2, &(union tam_wire_arg){.u = action}, 1);
}

void tp_wire_drag_offer_request(struct tp_wire_data_offer *o, struct tam_wire_closure *r) {
	if (!o->drag) {
		if (r->opcode == 3 || r->opcode == 4)
			tp_wire_error(o->client, o->id, r->opcode == 3 ? 0 : 3, "not a drag offer");
		return;
	}
	if (!o->source)
		return;
	switch (r->opcode) {
	case 0:
		if (o->dropped && !o->asking)
			return;
		o->accepted = tp_wire_data_mime(o->source, r->args[1].s);
		tp_wire_event(o->source->client, o->source->id, 0,
			&(union tam_wire_arg){.s = o->accepted}, 1);
		break;
	case 3:
		if (!o->dropped || !o->accepted ||
			(o->action != TP_DND_COPY && o->action != TP_DND_MOVE))
			tp_wire_error(o->client, o->id, 0, "drag cannot be finished");
		else
			finish_drop(o, true);
		break;
	case 4: {
		uint32_t actions = r->args[0].u, preferred = r->args[1].u;
		if ((actions & ~TP_DND_ACTIONS) ||
			(o->dropped && o->asking && (actions & ~o->source->actions)))
			tp_wire_error(o->client, o->id, 1, "invalid drag action mask");
		else if ((preferred & ~actions) || (preferred & (preferred - 1)))
			tp_wire_error(o->client, o->id, 2, "invalid preferred drag action");
		else if (!o->dropped || o->asking) {
			o->actions = actions;
			o->preferred = preferred;
			update_action(o);
		}
		break;
	}
	}
}

void tp_wire_drag_offer_gone(struct tp_wire_data_offer *o) {
	if (o->dropped && o->source)
		finish_drop(o, o->version < 3 && !o->client->dead);
	else if (o->accepted && o->source)
		tp_wire_event(o->source->client, o->source->id, 0,
			&(union tam_wire_arg){.s = NULL}, 1);
}

static void leave(struct tp_wire_data *d) {
	if (!d->target)
		return;
	for (struct tp_wire_data_device *dev = d->target->client->data_devices; dev; dev = dev->next) {
		if (!dev->entered)
			continue;
		tp_wire_data_offer_revoke(dev->drag_offer);
		tp_wire_event(dev->client, dev->id, 2, NULL, 0);
		dev->entered = false;
	}
	d->target = NULL;
}

static void icon_changed(struct tp_wire_data *d) {
	if (d->options.icon)
		d->options.icon(d->icon, d->icon_x, d->icon_y, d->options.data);
}

static bool in_tree(struct tp_wire_surface *surface, struct tp_wire_surface *root) {
	for (; surface; surface = tp_wire_surface_parent(surface))
		if (surface == root)
			return true;
	return false;
}

void tp_wire_drag_target(struct tp_wire_data *d, struct tp_wire_surface *target,
	int32_t x, int32_t y) {
	if (target && (target->client->dead || in_tree(target, d->icon) ||
		(!d->drag_source && target->client != d->origin->client)))
		target = NULL;
	if (target == d->target)
		return;
	leave(d);
	d->target = target;
	d->x = x;
	d->y = y;
	struct tp_wire_data_source *s = d->drag_source;
	if (s) {
		tp_wire_event(s->client, s->id, 0, &(union tam_wire_arg){.s = NULL}, 1);
		source_action(s, 0);
	}
	if (!target)
		return;
	uint32_t serial = tp_wire_data_serial(d->display);
	for (struct tp_wire_data_device *dev = target->client->data_devices; dev; dev = dev->next) {
		if (dev->kind != TP_DATA_CORE)
			continue;
		struct tp_wire_data_offer *o = s ? tp_wire_data_offer_new(dev, s, true, 0) : NULL;
		if (s && !o)
			continue;
		dev->drag_offer = o;
		if (o) {
			if (o->version >= 3) {
				tp_wire_event(o->client, o->id, 1, &(union tam_wire_arg){.u = s->actions}, 1);
				tp_wire_event(o->client, o->id, 2, &(union tam_wire_arg){.u = 0}, 1);
			} else {
				o->actions = TP_DND_COPY;
				update_action(o);
			}
		}
		union tam_wire_arg args[] = {
			{.u = serial}, {.o = target->id}, {.f = x}, {.f = y}, {.o = o ? o->id : 0},
		};
		dev->entered = tp_wire_event(dev->client, dev->id, 1, args, 5);
	}
}

void tp_wire_drag_motion(struct tp_wire_data *d, uint32_t time, int32_t x, int32_t y) {
	if (!d->target || (d->x == x && d->y == y))
		return;
	d->x = x;
	d->y = y;
	for (struct tp_wire_data_device *dev = d->target->client->data_devices; dev; dev = dev->next)
		if (dev->entered) {
			union tam_wire_arg args[] = {{.u = time}, {.f = x}, {.f = y}};
			tp_wire_event(dev->client, dev->id, 3, args, 3);
		}
}

static void end(struct tp_wire_data *d) {
	leave(d);
	d->origin = NULL;
	d->drag_source = NULL;
	if (d->icon) {
		d->icon = NULL;
		icon_changed(d);
	}
	tp_wire_seat_drag_end(d->display);
	if (d->options.drag_changed)
		d->options.drag_changed(false, d->options.data);
}

bool tp_wire_drag_start(struct tp_wire_data_device *dev, struct tp_wire_data_source *s,
	struct tp_wire_surface *origin, struct tp_wire_surface *icon, uint32_t serial) {
	struct tp_wire_data *d = dev->client->display->data_device;
	if (icon && (in_tree(origin, icon) || icon->window ||
		(icon->role_kind != TP_SURFACE_NO_ROLE && icon->role_kind != TP_SURFACE_DRAG_ICON))) {
		tp_wire_error(dev->client, dev->id, 0, "icon surface has another role");
		return false;
	}
	uint32_t button;
	int32_t x, y;
	if (!origin || d->origin || d->locked ||
		(d->options.allow_drag && !d->options.allow_drag(origin, d->options.data)) ||
		!tp_wire_seat_drag_begin(origin, serial, &button, &x, &y))
		return false;
	d->origin = origin;
	d->drag_source = s;
	d->button = button;
	if (d->options.drag_changed)
		d->options.drag_changed(true, d->options.data);
	if (s)
		s->used = true;
	if (icon) {
		tp_wire_seat_shell_unmap(icon);
		d->icon = icon;
		d->icon_x = d->icon_y = 0;
		icon->role_kind = TP_SURFACE_DRAG_ICON;
		tp_region_clear(&icon->current.input);
		icon->current.input_set = true;
		icon->current.state.input = &icon->current.input;
		icon_changed(d);
	}
	tp_wire_drag_target(d, origin, x, y);
	return true;
}

void tp_wire_drag_release(struct tp_wire_data *d, uint32_t button) {
	if (button != d->button)
		return;
	struct tp_wire_data_offer *winner = NULL;
	if (d->target)
		for (struct tp_wire_data_device *dev = d->target->client->data_devices; dev; dev = dev->next) {
			if (!dev->entered)
				continue;
			struct tp_wire_data_offer *o = dev->drag_offer;
			if (!d->drag_source) {
				tp_wire_event(dev->client, dev->id, 4, NULL, 0);
			} else if (!winner && o && o->action && (o->accepted || o->version < 3) &&
				tp_wire_event(dev->client, dev->id, 4, NULL, 0)) {
				winner = o;
				dev->drag_offer = NULL;
				o->device = NULL;
				o->dropped = true;
				o->asking = o->action == TP_DND_ASK;
				o->drop_next = d->dropped;
				o->drop_prev = &d->dropped;
				if (d->dropped)
					d->dropped->drop_prev = &o->drop_next;
				d->dropped = o;
			}
		}
	struct tp_wire_data_source *s = d->drag_source;
	if (winner && s->version >= 3) {
		source_action(s, winner->action);
		tp_wire_event(s->client, s->id, 3, NULL, 0);
	} else if (!winner && s && s->version >= 3)
		tp_wire_data_cancel_source(s);
	end(d);
}

void tp_wire_drag_cancel(struct tp_wire_data *d) {
	if (!d || !d->origin)
		return;
	if (d->drag_source && d->drag_source->version >= 3)
		tp_wire_data_cancel_source(d->drag_source);
	end(d);
}

void tp_wire_drag_device_gone(struct tp_wire_data_device *dev) {
	if (dev->drag_offer) {
		tp_wire_drag_offer_gone(dev->drag_offer);
		tp_wire_data_offer_revoke(dev->drag_offer);
	}
}

void tp_wire_drag_source_gone(struct tp_wire_data_source *s) {
	struct tp_wire_data *d = s->client->display->data_device;
	if (d->drag_source == s)
		end(d);
	for (struct tp_wire_data_offer *o = s->offers; o; o = o->next)
		unlink_drop(o);
}

void tp_wire_data_locked(struct tp_wire_display *display, bool locked) {
	struct tp_wire_data *d = display->data_device;
	if (!d)
		return;
	d->locked = locked;
	if (locked) {
		tp_wire_seat_data_reset(display);
		tp_wire_drag_cancel(d);
		while (d->dropped)
			finish_drop(d->dropped, false);
	}
}

void tp_wire_data_surface_gone(struct tp_wire_surface *surface, bool tree) {
	struct tp_wire_data *d = surface->client->display->data_device;
	if (!d || !d->origin)
		return;
	if (d->origin == surface || (tree && in_tree(d->origin, surface))) {
		tp_wire_drag_cancel(d);
		return;
	}
	if (d->target == surface || (tree && in_tree(d->target, surface)))
		tp_wire_drag_target(d, NULL, 0, 0);
	if (d->icon == surface) {
		d->icon = NULL;
		icon_changed(d);
	}
}

static int32_t offset(int32_t old, int32_t delta) {
	int64_t value = (int64_t)old + delta;
	return value < INT32_MIN ? INT32_MIN : value > INT32_MAX ? INT32_MAX : value;
}

void tp_wire_data_icon_commit(struct tp_wire_surface *s) {
	struct tp_wire_data *d = s->client->display->data_device;
	if (d && d->icon == s) {
		d->icon_x = offset(d->icon_x, s->current.state.dx);
		d->icon_y = offset(d->icon_y, s->current.state.dy);
		icon_changed(d);
	}
}
