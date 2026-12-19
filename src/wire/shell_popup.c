/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "layer_internal.h"
#include <limits.h>
#include <stdlib.h>

static void positioner_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_positioner *p = data;
	const union tam_wire_arg *a = r->args;
	switch (r->opcode) {
	case 0: tp_wire_destroy_request(c, r, data); return;
	case 1:
		if (a[0].i <= 0 || a[1].i <= 0) break;
		p->width = a[0].i;
		p->height = a[1].i;
		return;
	case 2:
		if (a[2].i < 0 || a[3].i < 0) break;
		p->anchor_rect = (struct tp_wire_shell_box){a[0].i, a[1].i, a[2].i, a[3].i};
		return;
	case 3:
	case 4:
		if (a[0].u > 8) break;
		if (r->opcode == 3) p->anchor = a[0].u;
		else p->gravity = a[0].u;
		return;
	case 5:
		if (a[0].u & ~63u) break;
		p->adjustment = a[0].u;
		return;
	case 6: p->dx = a[0].i; p->dy = a[1].i; return;
	case 7: p->reactive = true; return;
	case 8:
		if (a[0].i <= 0 || a[1].i <= 0) break;
		p->parent_width = a[0].i;
		p->parent_height = a[1].i;
		return;
	case 9: p->parent_serial = a[0].u; return;
	}
	tp_wire_error(c, r->object_id, 0, "invalid positioner input");
}

const struct tp_wire_handlers tp_wire_positioner_handlers = {
	.request = positioner_request, .destroy = free,
};

bool tp_wire_popup_rules(struct tp_wire_window *w, uint32_t id) {
	struct tp_wire_positioner *p =
		tp_wire_resource_data(w->base->client, id, &tp_wire_positioner_handlers);
	if (!p || !p->width || !p->height || !p->anchor_rect.width || !p->anchor_rect.height) {
		tp_wire_error(w->base->client, w->base->id, TP_XDG_POSITIONER, "incomplete positioner");
		return false;
	}
	w->rules = *p;
	return true;
}

struct placement_axis {
	int64_t parent, origin, anchor_size, offset, start, size, low, high;
	int anchor, gravity;
	unsigned flip, slide, resize;
};

static int64_t position(const struct placement_axis *axis, int sign) {
	int anchor = axis->anchor * sign;
	int gravity = axis->gravity * sign;
	int64_t point = anchor < 0 ? 0 : anchor > 0 ? axis->anchor_size : axis->anchor_size / 2;
	int64_t shift = gravity < 0 ? axis->size : gravity > 0 ? 0 : axis->size / 2;
	return axis->origin + point + axis->offset - shift;
}

static bool fits(const struct placement_axis *a, int64_t position) {
	return position >= a->low && position + a->size <= a->high;
}

static bool adjacent(const struct placement_axis *a) {
	return !a->parent || (a->start <= a->parent && a->start + a->size >= 0);
}

static void constrain(struct placement_axis *a, bool bounded, unsigned rules) {
	a->start = position(a, 1);
	struct placement_axis original = *a;
	if (!bounded || fits(a, a->start))
		return;
	if ((rules & a->flip) && fits(a, position(a, -1))) {
		a->start = position(a, -1);
		if (adjacent(a))
			return;
		*a = original;
	}
	if (rules & a->slide) {
		int64_t start = a->start;
		if (a->gravity < 0) {
			if (start + a->size > a->high) start = a->high - a->size;
			if (start < a->low) start = a->low;
		} else {
			if (start < a->low) start = a->low;
			if (start + a->size > a->high) start = a->high - a->size;
		}
		a->start = start;
		if (!adjacent(a))
			*a = original;
	}
	if ((rules & a->resize) && !fits(a, a->start)) {
		int64_t start = a->start > a->low ? a->start : a->low;
		int64_t end = a->start + a->size;
		if (end > a->high) end = a->high;
		if (start < end) {
			struct placement_axis resized = *a;
			resized.start = start;
			resized.size = end - start;
			if (adjacent(&resized))
				*a = resized;
		}
	}
}

/* GTK sidebar tooltips can extend a few pixels beyond the parent (B53).
 * Use the overlapping part, retaining the original rules for later resizes. */
static bool clip_anchor(int32_t *origin, int32_t *size, int32_t limit) {
	int64_t end = (int64_t)*origin + *size;
	if (limit && end > limit)
		end = limit;
	if (*origin < 0)
		*origin = 0;
	if (end <= *origin)
		return false;
	*size = (int32_t)(end - *origin);
	return true;
}

bool tp_wire_positioner_place(struct tp_wire_window *w, struct tp_wire_shell_box *box) {
	static const int align[9][2] = {
		{0, 0}, {0, -1}, {0, 1}, {-1, 0}, {1, 0},
		{-1, -1}, {-1, 1}, {1, -1}, {1, 1},
	};
	const struct tp_wire_positioner *p = &w->rules;
	const struct tp_wire_window *pw = w->state.parent;
	const struct tp_wire_layer *layer = w->state.layer_parent;
	int32_t width, height;
	if (pw) {
		width = pw->state.geometry.width;
		height = pw->state.geometry.height;
		if (p->parent_width && p->parent_height && p->parent_serial &&
			p->parent_serial != pw->state.serial) {
			for (unsigned i = 0; i < pw->count; ++i) {
				if (pw->configures[(pw->head + i) % pw->capacity].serial == p->parent_serial) {
					width = p->parent_width;
					height = p->parent_height;
					break;
				}
			}
		}
	} else if (layer) {
		width = layer->current.box.width;
		height = layer->current.box.height;
	} else {
		return false;
	}
	struct tp_wire_shell_box anchor = p->anchor_rect, bounds = w->bounds;
	if (!w->configured || w->reposition_pending) {
		if (!clip_anchor(&anchor.x, &anchor.width, width) ||
			!clip_anchor(&anchor.y, &anchor.height, height))
			return false;
	} else {
		/* A reactive parent can shrink after accepting these rules. */
		if (anchor.x < 0) {
			anchor.width += anchor.x;
			anchor.x = 0;
		}
		if (anchor.y < 0) {
			anchor.height += anchor.y;
			anchor.y = 0;
		}
		if (width && anchor.width > width) anchor.width = width;
		if (height && anchor.height > height) anchor.height = height;
		if (width && anchor.x > width - anchor.width) anchor.x = width - anchor.width;
		if (height && anchor.y > height - anchor.height) anchor.y = height - anchor.height;
	}
	struct placement_axis x = {.parent = width, .origin = anchor.x, .anchor_size = anchor.width,
		.offset = p->dx, .size = p->width, .low = bounds.x,
		.high = (int64_t)bounds.x + bounds.width, .anchor = align[p->anchor][0],
		.gravity = align[p->gravity][0], .flip = 4, .slide = 1, .resize = 16};
	struct placement_axis y = {.parent = height, .origin = anchor.y, .anchor_size = anchor.height,
		.offset = p->dy, .size = p->height, .low = bounds.y,
		.high = (int64_t)bounds.y + bounds.height, .anchor = align[p->anchor][1],
		.gravity = align[p->gravity][1], .flip = 8, .slide = 2, .resize = 32};
	constrain(&x, w->has_bounds, p->adjustment);
	constrain(&y, w->has_bounds, p->adjustment);
	if (w->configured && !w->reposition_pending) {
		if (!adjacent(&x)) x.start = x.start < 0 ? -x.size : x.parent;
		if (!adjacent(&y)) y.start = y.start < 0 ? -y.size : y.parent;
	}
	if (!adjacent(&x) || !adjacent(&y) || x.start < INT32_MIN || x.start > INT32_MAX ||
		y.start < INT32_MIN || y.start > INT32_MAX)
		return false;
	*box = (struct tp_wire_shell_box){x.start, y.start, x.size, y.size};
	return true;
}

void tp_wire_popup_bounds(struct tp_wire_window *w, const struct tp_wire_shell_box *bounds) {
	if (w->state.role != TP_WIRE_POPUP)
		return;
	w->has_bounds = bounds && bounds->width > 0 && bounds->height > 0;
	if (w->has_bounds)
		w->bounds = *bounds;
	if (w->rules.reactive || !w->configured)
		tp_wire_shell_schedule(w, false);
}

static int32_t relative_coord(int64_t v) {
	return v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

void tp_wire_popup_layer_bounds(struct tp_wire_window *w) {
	int64_t x = 0, y = 0;
	struct tp_wire_window *root = w;
	while (root->state.parent && root->state.parent->state.role == TP_WIRE_POPUP) {
		root = root->state.parent;
		x += root->state.popup.x;
		y += root->state.popup.y;
	}
	struct tp_wire_layer *layer = root->state.layer_parent;
	if (!layer)
		return;
	const struct tp_wire_output_state *output = tp_wire_output_current(layer->current.output);
	if (!output)
		return;
	struct tp_wire_shell_box bounds = {
		relative_coord((int64_t)output->x - layer->current.box.x - x),
		relative_coord((int64_t)output->y - layer->current.box.y - y),
		output->logical_width, output->logical_height,
	};
	if (!w->has_bounds || w->bounds.x != bounds.x || w->bounds.y != bounds.y ||
		w->bounds.width != bounds.width || w->bounds.height != bounds.height)
		tp_wire_popup_bounds(w, &bounds);
	for (struct tp_wire_window *child = w->child; child; child = child->sibling)
		tp_wire_popup_layer_bounds(child);
}

static void grab_notify(struct tp_wire_shell *s) {
	if (s->options.grab_changed)
		s->options.grab_changed(s->grab, s->options.data);
}

void tp_wire_popup_reset_grab(struct tp_wire_window *w) {
	if (!w->grabbed)
		return;
	struct tp_wire_shell *s = w->base->client->display->shell;
	struct tp_wire_window **at = &s->grab;
	while (*at && *at != w)
		at = &(*at)->older_grab;
	bool top = at == &s->grab;
	if (*at)
		*at = w->older_grab;
	w->older_grab = NULL;
	w->grabbed = false;
	if (top)
		grab_notify(s);
}

void tp_wire_popup_dismiss(struct tp_wire_window *w) {
	if (w->state.role != TP_WIRE_POPUP || w->dismissed || !w->role_id)
		return;
	while (w->child)
		tp_wire_popup_dismiss(w->child);
	w->dismissed = true;
	w->state.mapped = false;
	tp_wire_event(w->base->client, w->role_id, 1, NULL, 0);
	tp_wire_popup_reset_grab(w);
	tp_wire_shell_parent(w, NULL);
	if (w->surface) {
		tp_wire_seat_shell_unmap(w->surface);
		tp_wire_shell_discard_buffer(w->surface);
	}
	tp_wire_shell_changed(w);
}

bool tp_wire_popup_has_client(const struct tp_wire_window *w, const struct tp_wire_surface *surface) {
	return surface && w->base->client == surface->client;
}

static bool newer_popup(const struct tp_wire_window *root, uint64_t order) {
	for (const struct tp_wire_window *child = root->child; child; child = child->sibling)
		if (child->state.role == TP_WIRE_POPUP &&
			(child->popup_order > order || newer_popup(child, order)))
			return true;
	return false;
}

static bool popup_is_topmost(const struct tp_wire_window *w) {
	const struct tp_wire_window *root = w;
	while (root->state.parent && root->state.role == TP_WIRE_POPUP)
		root = root->state.parent;
	if (!root->state.layer_parent)
		return !newer_popup(root, w->popup_order);
	for (const struct tp_wire_window *p = root->state.layer_parent->popup; p; p = p->sibling)
		if (p->popup_order > w->popup_order || newer_popup(p, w->popup_order))
			return false;
	return true;
}

static void popup_grab(struct tp_wire_window *w, uint32_t seat, uint32_t serial) {
	struct tp_wire_client *c = w->base->client;
	struct tp_wire_shell *s = c->display->shell;
	struct tp_wire_window *parent = w->state.parent;
	if (!popup_is_topmost(w)) {
		tp_wire_error(c, w->base->id, TP_XDG_TOPMOST, "popup is not topmost");
		return;
	}
	if (parent && parent->state.role == TP_WIRE_POPUP && !parent->grabbed) {
		tp_wire_error(c, w->base->id, TP_XDG_POPUP_PARENT, "popup parent has no grab");
		return;
	}
	const struct tp_wire_input_stamp *input =
		tp_wire_shell_serial(c, seat, serial, NULL, false);
	struct tp_wire_surface *origin = input && input->was_press ? input->focus : NULL;
	/* Dock popups can open on hover using the current pointer enter. */
	if (!origin && w->state.layer_parent && !s->locked && tp_wire_seat_has_resource(c, seat))
		origin = tp_wire_seat_pointer_serial(c, serial);
	for (; origin; origin = tp_wire_surface_parent(origin)) {
		if ((parent && parent->surface == origin) ||
			(w->state.layer_parent && w->state.layer_parent->surface == origin)) {
			if (!s->grab || s->grab == parent) {
				w->grabbed = true;
				w->older_grab = s->grab;
				s->grab = w;
				grab_notify(s);
				return;
			}
			break;
		}
	}
	tp_wire_popup_dismiss(w);
}

static void popup_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_window *w = data;
	struct tp_wire_shell *s = c->display->shell;
	if (r->opcode == 0) {
		if (w->child || (w->grabbed && s->grab != w) ||
			!popup_is_topmost(w))
			tp_wire_error(c, w->base->id, TP_XDG_TOPMOST, "popup is not topmost");
		else
			tp_wire_destroy_request(c, r, data);
		return;
	}
	if (w->dismissed)
		return;
	if (r->opcode == 2) {
		/* xdg-shell defines no error for repositioning an unmapped popup,
		 * and mapping is compositor state the client cannot observe
		 * race-free. Before the initial commit the stored rules and
		 * token ride on the initial configure; afterwards they configure
		 * as usual (B47). */
		if (tp_wire_popup_rules(w, r->args[0].o)) {
			w->reposition_pending = true;
			w->reposition = r->args[1].u;
			tp_wire_shell_schedule(w, true);
		}
		return;
	}
	if (w->state.mapped || w->grabbed || w->pending_grab_seat) {
		tp_wire_error(c, w->role_id, 0, "popup is already mapped or grabbing");
		return;
	}
	/* A layer client may request the grab before assigning the parent. */
	if (!w->state.parent && !w->state.layer_parent) {
		w->pending_grab_seat = r->args[0].o;
		w->pending_grab_serial = r->args[1].u;
		return;
	}
	popup_grab(w, r->args[0].o, r->args[1].u);
}

const struct tp_wire_handlers tp_wire_popup_handlers = {
	.request = popup_request, .destroy = tp_wire_shell_role_destroy,
};

bool tp_wire_popup_layer_parent(struct tp_wire_client *c, uint32_t id,
	struct tp_wire_layer *layer) {
	struct tp_wire_window *w = tp_wire_resource_data(c, id, &tp_wire_popup_handlers);
	if (w && w->dismissed)
		return true;
	if (!w || w->initialized || !w->surface ||
		w->state.parent || w->state.layer_parent)
		return false;
	w->state.layer_parent = layer;
	w->child_prev = &layer->popup;
	w->sibling = layer->popup;
	if (w->sibling)
		w->sibling->child_prev = &w->sibling;
	layer->popup = w;
	tp_wire_popup_layer_bounds(w);
	if (w->pending_grab_seat) {
		uint32_t seat = w->pending_grab_seat;
		w->pending_grab_seat = 0;
		popup_grab(w, seat, w->pending_grab_serial);
	}
	return true;
}
