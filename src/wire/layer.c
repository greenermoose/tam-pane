/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "layer_internal.h"
#include "tam-pane/security.h"
#include "tam-pane/wire/wlr-layer-shell-unstable-v1.h"
#include <limits.h>
#include <tam.h>
#include <stdlib.h>
#include <string.h>

enum { BACKGROUND, BOTTOM, TOP, OVERLAY };
enum { NONE, EXCLUSIVE, ON_DEMAND };
enum { EDGE_TOP = 1, EDGE_BOTTOM = 2, EDGE_LEFT = 4, EDGE_RIGHT = 8 };
enum { BAD_ROLE, BAD_LAYER, ALREADY_CONSTRUCTED };
enum { BAD_STATE, BAD_SIZE, BAD_ANCHOR, BAD_KEYBOARD };

struct tp_wire_layer_output {
	struct tp_wire_layer_output *next;
	struct tp_wire_output *output;
	struct tp_wire_layer *head, **tail;
	struct tp_wire_shell_box usable;
	bool dirty, disabled, published;
};

struct tp_wire_layers {
	struct tp_wire_display *display;
	struct tp_wire_layer_options ops;
	struct tp_wire_output *selected;
	struct tp_wire_layer_output *outputs;
};

const struct tp_wire_layer_state *tp_wire_layer_current(const struct tp_wire_layer *l) {
	return &l->current;
}

struct tp_wire_surface *tp_wire_layer_surface(const struct tp_wire_layer *l) {
	return l->surface;
}

struct tp_wire_layer *tp_wire_surface_layer(const struct tp_wire_surface *surface) {
	return surface ? surface->layer : NULL;
}

static struct tp_wire_layer_output **output_link(struct tp_wire_layers *layers,
	struct tp_wire_output *output) {
	struct tp_wire_layer_output **link = &layers->outputs;
	while (*link && (*link)->output != output)
		link = &(*link)->next;
	return link;
}

static struct tp_wire_layer_output *output_group(struct tp_wire_layers *layers,
	struct tp_wire_output *output) {
	struct tp_wire_layer_output **link = output_link(layers, output);
	if (*link)
		return *link;
	struct tp_wire_layer_output *g = calloc(1, sizeof(*g));
	if (g) {
		g->output = output;
		g->tail = &g->head;
		*link = g;
	}
	return g;
}

static bool same_box(struct tp_wire_shell_box a, struct tp_wire_shell_box b) {
	return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static int32_t coord(int64_t v) {
	return v < INT32_MIN ? INT32_MIN : v > INT32_MAX ? INT32_MAX : (int32_t)v;
}

static int32_t size(int64_t v) {
	return v < 0 ? 0 : coord(v);
}

static int32_t stretch(int32_t length, int32_t near, int32_t far) {
	return size((int64_t)length - near - far);
}

static int32_t position(int32_t start, int32_t length, int32_t surface_length,
	bool near, bool far, int32_t near_margin, int32_t far_margin) {
	if (near != far)
		return near ? coord((int64_t)start + near_margin) :
			coord((int64_t)start + length - surface_length - far_margin);
	return coord((int64_t)start + length / 2 - surface_length / 2);
}

static unsigned exclusive_edge(const struct tp_wire_layer_state *s) {
	if (s->zone <= 0)
		return 0;
	switch (s->anchor) {
	case EDGE_TOP: case EDGE_TOP | EDGE_LEFT | EDGE_RIGHT: return EDGE_TOP;
	case EDGE_BOTTOM: case EDGE_BOTTOM | EDGE_LEFT | EDGE_RIGHT: return EDGE_BOTTOM;
	case EDGE_LEFT: case EDGE_LEFT | EDGE_TOP | EDGE_BOTTOM: return EDGE_LEFT;
	case EDGE_RIGHT: case EDGE_RIGHT | EDGE_TOP | EDGE_BOTTOM: return EDGE_RIGHT;
	default: return 0;
	}
}

static void reserve(struct tp_wire_shell_box *area, unsigned edge,
	const struct tp_wire_layer_state *s) {
	bool vertical = edge == EDGE_TOP || edge == EDGE_BOTTOM;
	int32_t *length = vertical ? &area->height : &area->width;
	unsigned margin = edge == EDGE_TOP ? 0 : edge == EDGE_RIGHT ? 1 :
		edge == EDGE_BOTTOM ? 2 : 3;
	int32_t amount = size((int64_t)s->zone + s->margin[margin]);
	if (amount > *length)
		amount = *length;
	*length -= amount;
	if (edge == EDGE_TOP)
		area->y = coord((int64_t)area->y + amount);
	if (edge == EDGE_LEFT)
		area->x = coord((int64_t)area->x + amount);
}

static bool grow_queue(struct tp_wire_layer *l) {
	if (l->count < l->capacity)
		return true;
	unsigned capacity = l->capacity * 2;
	uint32_t *queue = malloc(capacity * sizeof(*queue));
	if (!queue)
		return false;
	for (unsigned i = 0; i < l->count; ++i)
		queue[i] = l->queue[(l->head + i) % l->capacity];
	if (l->queue != l->inline_queue)
		free(l->queue);
	l->queue = queue;
	l->capacity = capacity;
	l->head = 0;
	return true;
}

static void configure(struct tp_wire_layer *l, uint32_t width, uint32_t height,
	struct tp_wire_client **flush) {
	struct tp_wire_client *c = l->surface->client;
	if (l->count == TP_CONFIGURE_LIMIT || c->dead || c->fatal ||
		(l->sent && width == l->sent_width && height == l->sent_height))
		return;
	if (!c->dispatching) {
		c->dispatching = true;
		c->shell_flush_next = *flush;
		*flush = c;
	}
	if (!grow_queue(l)) {
		tp_wire_nomem(c);
		return;
	}
	if (++c->display->serial == 0)
		++c->display->serial;
	uint32_t serial = c->display->serial;
	union tam_wire_arg a[] = {{.u = serial}, {.u = width}, {.u = height}};
	if (tp_wire_event(c, l->id, 0, a, 3)) {
		l->queue[(l->head + l->count++) % l->capacity] = serial;
		l->sent = true;
		l->sent_width = width;
		l->sent_height = height;
	}
}

static void place(struct tp_wire_layer *l, struct tp_wire_shell_box area,
	struct tp_wire_client **flush) {
	struct tp_wire_layer_state *s = &l->current;
	int32_t width = s->width ? (int32_t)s->width : stretch(area.width, s->margin[3], s->margin[1]);
	int32_t height = s->height ? (int32_t)s->height : stretch(area.height, s->margin[0], s->margin[2]);
	configure(l, width, height, flush);
	if (s->mapped) {
		width = l->surface->current.state.width;
		height = l->surface->current.state.height;
	}
	struct tp_wire_shell_box box = {
		position(area.x, area.width, width, s->anchor & EDGE_LEFT, s->anchor & EDGE_RIGHT,
			s->margin[3], s->margin[1]),
		position(area.y, area.height, height, s->anchor & EDGE_TOP, s->anchor & EDGE_BOTTOM,
			s->margin[0], s->margin[2]),
		width, height,
	};
	if (!s->width)
		box.x = coord((int64_t)area.x + s->margin[3] +
			(stretch(area.width, s->margin[3], s->margin[1]) - width) / 2);
	if (!s->height)
		box.y = coord((int64_t)area.y + s->margin[0] +
			(stretch(area.height, s->margin[0], s->margin[2]) - height) / 2);
	if (!same_box(s->box, box)) {
		s->box = box;
		l->changed = true;
	}
}

static void arrange(struct tp_wire_layers *layers, struct tp_wire_layer_output *g,
	struct tp_wire_client **flush) {
	const struct tp_wire_output_state *o = tp_wire_output_current(g->output);
	struct tp_wire_shell_box full = {o->x, o->y, o->logical_width, o->logical_height};
	struct tp_wire_shell_box usable = g->disabled ? (struct tp_wire_shell_box){0} : full;
	if (!g->disabled) {
		for (int level = OVERLAY; level >= BACKGROUND; --level) {
			for (struct tp_wire_layer *l = g->head; l; l = l->next) {
				if (!l->initialized || l->current.layer != (unsigned)level)
					continue;
				unsigned edge = exclusive_edge(&l->current);
				if (!edge)
					continue;
				place(l, usable, flush);
				if (l->current.mapped)
					reserve(&usable, edge, &l->current);
			}
		}
		for (struct tp_wire_layer *l = g->head; l; l = l->next)
			if (l->initialized && !exclusive_edge(&l->current))
				place(l, l->current.zone == -1 ? full : usable, flush);
	}
	for (struct tp_wire_layer *l = g->head; l; l = l->next) {
		bool visible = l->current.mapped && !g->disabled;
		if (l->current.visible != visible) {
			l->current.visible = visible;
			l->changed = true;
		}
		for (struct tp_wire_window *p = l->popup; p; p = p->sibling)
			tp_wire_popup_layer_bounds(p);
		if (l->changed && layers->ops.changed)
			layers->ops.changed(l, layers->ops.data);
		l->changed = false;
	}
	if (!g->published || !same_box(g->usable, usable)) {
		g->usable = usable;
		g->published = true;
		if (layers->ops.usable)
			layers->ops.usable(g->output, &usable, layers->ops.data);
	}
}

static void dispatch_layers(void *data) {
	struct tp_wire_layers *layers = data;
	struct tp_wire_client *flush = NULL;
	for (struct tp_wire_layer_output *g = layers->outputs; g; g = g->next) {
		if (g->dirty) {
			g->dirty = false;
			arrange(layers, g, &flush);
		}
	}
	while (flush) {
		struct tp_wire_client *next = flush->shell_flush_next;
		flush->shell_flush_next = NULL;
		tp_wire_client_flush_batch(flush);
		flush = next;
	}
}

static void schedule(struct tp_wire_layers *layers, struct tp_wire_layer_output *g) {
	if (g->dirty)
		return;
	g->dirty = true;
	if (tam_loop_defer(layers->display->loop, dispatch_layers, layers) < 0) {
		g->dirty = false;
		for (struct tp_wire_layer *l = g->head; l; l = l->next)
			tp_wire_nomem(l->surface->client);
	}
}

void tp_wire_layer_focus_changed(struct tp_wire_display *d) {
	if (d->layers && d->layers->ops.focus_changed)
		d->layers->ops.focus_changed(d->layers->ops.data);
}

void tp_wire_layer_selected_output(struct tp_wire_display *d, struct tp_wire_output *o) {
	if (!d->layers || (o && tp_wire_output_display(o) != d) || d->layers->selected == o)
		return;
	d->layers->selected = o;
	tp_wire_layer_focus_changed(d);
}

static struct tp_wire_layer *owner(struct tp_wire_surface **target) {
	struct tp_wire_surface *requested = *target;
	while (requested) {
		if (requested->layer)
			return requested->layer;
		struct tp_wire_window *w = requested->window;
		if (requested->role_kind == TP_SURFACE_LAYER ||
			(w && w->state.role == TP_WIRE_POPUP && !w->state.mapped)) {
			*target = NULL;
			return NULL;
		}
		if (w && w->state.layer_parent)
			return w->state.layer_parent;
		requested = w && w->state.parent ? w->state.parent->surface :
			tp_wire_surface_parent(requested);
	}
	return NULL;
}

static struct tp_wire_layer *exclusive_on(struct tp_wire_layer_output *g, unsigned level) {
	if (!g || g->disabled)
		return NULL;
	for (struct tp_wire_layer *l = g->head; l; l = l->next) {
		struct tp_wire_client *c = l->surface->client;
		if (!l->closed && l->current.mapped && l->current.layer == level &&
			l->current.keyboard == EXCLUSIVE && !c->fatal && !c->dead &&
			(level != OVERLAY || tp_security_allow_privileged(c->context != NULL,
				c->uid, c->display->uid)))
			return l;
	}
	return NULL;
}

struct tp_wire_surface *tp_wire_layer_keyboard_focus(struct tp_wire_display *d,
	struct tp_wire_surface *requested) {
	struct tp_wire_layers *layers = d->layers;
	if (!layers)
		return requested;
	if (requested && requested->client->display != d)
		return NULL;
	struct tp_wire_layer *layer = owner(&requested);
	if (d->shell->locked)
		return layer ? NULL : requested;
	struct tp_wire_layer_output *selected = *output_link(layers, layers->selected);
	for (unsigned level = OVERLAY; level >= TOP; --level) {
		struct tp_wire_layer *winner = exclusive_on(selected, level);
		for (struct tp_wire_layer_output *g = layers->outputs; !winner && g; g = g->next)
			if (g != selected)
				winner = exclusive_on(g, level);
		if (winner)
			return layer == winner ? requested : winner->surface;
	}
	if (layer && (!layer->group || layer->group->disabled || !layer->current.mapped ||
		(layer->current.keyboard == NONE &&
			(!requested->window || !requested->window->grabbed)) ||
		(layer->current.layer == OVERLAY && layer->current.keyboard == EXCLUSIVE)))
		return NULL;
	return requested;
}

static void dismiss_popups(struct tp_wire_layer *l) {
	while (l->popup)
		tp_wire_popup_dismiss(l->popup);
}

static void unmap(struct tp_wire_layer *l) {
	l->current.mapped = l->current.visible = false;
	dismiss_popups(l);
	tp_wire_seat_shell_unmap(l->surface);
}

static void unlink_layer(struct tp_wire_layer *l) {
	struct tp_wire_layer_output *g = l->group;
	if (!g)
		return;
	*l->prev = l->next;
	if (l->next)
		l->next->prev = l->prev;
	else
		g->tail = l->prev;
	l->group = NULL;
	l->prev = NULL;
	l->next = NULL;
	l->current.output = l->pending.output = NULL;
}

static void layer_destroy(void *data) {
	struct tp_wire_layer *l = data;
	struct tp_wire_display *d = l->surface->client->display;
	unmap(l);
	struct tp_wire_layer_output *group = l->group;
	unlink_layer(l);
	l->surface->layer = NULL;
	tp_wire_shell_discard_buffer(l->surface);
	if (d->layers->ops.destroyed)
		d->layers->ops.destroyed(l, d->layers->ops.data);
	if (group)
		schedule(d->layers, group);
	tp_wire_layer_focus_changed(d);
	if (l->queue != l->inline_queue)
		free(l->queue);
	free((void *)l->current.name);
	free(l);
}

static void close_layer(struct tp_wire_layer *l) {
	l->closed = true;
	tp_wire_event(l->surface->client, l->id, 1, NULL, 0);
	unmap(l);
	unlink_layer(l);
	tp_wire_shell_discard_buffer(l->surface);
	struct tp_wire_layers *layers = l->surface->client->display->layers;
	if (layers->ops.changed)
		layers->ops.changed(l, layers->ops.data);
}

void tp_wire_layer_output_removed(struct tp_wire_output *o) {
	struct tp_wire_display *d = tp_wire_output_display(o);
	if (!d->layers)
		return;
	if (d->layers->selected == o)
		d->layers->selected = NULL;
	struct tp_wire_layer_output **link = output_link(d->layers, o);
	struct tp_wire_layer_output *g = *link;
	if (!g)
		return;
	*link = g->next;
	while (g->head)
		close_layer(g->head);
	free(g);
	tp_wire_layer_focus_changed(d);
}

void tp_wire_layer_output_changed(struct tp_wire_output *o) {
	struct tp_wire_layers *layers = tp_wire_output_display(o)->layers;
	struct tp_wire_layer_output *g = layers ? *output_link(layers, o) : NULL;
	if (g)
		schedule(layers, g);
}

void tp_wire_layer_output_enabled(struct tp_wire_output *o, bool enabled) {
	struct tp_wire_display *d = tp_wire_output_display(o);
	if (!d || !d->layers)
		return;
	struct tp_wire_layer_output *g = output_group(d->layers, o);
	if (!g || g->disabled == !enabled)
		return;
	g->disabled = !enabled;
	if (!enabled) {
		for (struct tp_wire_layer *l = g->head; l; l = l->next) {
			dismiss_popups(l);
			tp_wire_seat_shell_unmap(l->surface);
		}
	}
	schedule(d->layers, g);
	tp_wire_layer_focus_changed(d);
}

static bool invalid(struct tp_wire_layer *l, unsigned code, const char *msg) {
	tp_wire_error(l->surface->client, l->id, code, msg);
	return false;
}

bool tp_wire_layer_attach(struct tp_wire_surface *s) {
	return s->layer->sent || s->layer->closed ||
		invalid(s->layer, BAD_STATE, "buffer before layer configure");
}

bool tp_wire_layer_precommit(struct tp_wire_surface *s) {
	struct tp_wire_layer *l = s->layer;
	if (l->closed || (l->current.mapped && !s->pending.state.buffer))
		return true;
	if (s->pending.state.buffer && !l->current.serial && !l->ack)
		return invalid(l, BAD_STATE, "buffer before layer configure acknowledgment");
	const unsigned horiz = EDGE_LEFT | EDGE_RIGHT, vert = EDGE_TOP | EDGE_BOTTOM;
	if ((!l->pending.width && (l->pending.anchor & horiz) != horiz) ||
		(!l->pending.height && (l->pending.anchor & vert) != vert))
		return invalid(l, BAD_SIZE, "zero size requires opposing anchors");
	return true;
}

static bool layout_changed(const struct tp_wire_layer_state *a, const struct tp_wire_layer_state *b) {
	return a->layer != b->layer || a->anchor != b->anchor || a->zone != b->zone ||
		a->width != b->width || a->height != b->height ||
		memcmp(a->margin, b->margin, sizeof(a->margin));
}

void tp_wire_layer_committed(struct tp_wire_surface *s) {
	struct tp_wire_layer *l = s->layer;
	struct tp_wire_layers *layers = s->client->display->layers;
	if (l->closed) {
		tp_wire_shell_discard_buffer(s);
		return;
	}
	bool mapped = s->current.state.buffer != NULL;
	bool focus = mapped != l->current.mapped || l->current.layer != l->pending.layer ||
		l->current.keyboard != l->pending.keyboard;
	bool yielded = mapped && l->current.mapped && l->current.keyboard == EXCLUSIVE &&
		l->pending.keyboard == ON_DEMAND;
	if (!mapped && l->current.mapped) {
		unmap(l);
		l->current = (struct tp_wire_layer_state){.output = l->current.output,
			.name = l->current.name, .layer = l->initial_layer};
		l->pending = l->current;
		l->initialized = l->sent = false;
		l->head = l->count = 0;
		l->ack = 0;
		l->changed = true;
		schedule(layers, l->group);
	} else {
		bool layout = !l->initialized || mapped != l->current.mapped ||
			layout_changed(&l->current, &l->pending) ||
			(mapped && (l->current.box.width != s->current.state.width ||
				l->current.box.height != s->current.state.height));
		l->pending.box = l->current.box;
		l->pending.visible = l->current.visible;
		if (mapped && !l->current.mapped)
			tam_log_debug("layer surface mapped: %s (layer %u, excl %d, kb %u)",
				l->pending.name, l->pending.layer, l->pending.zone, l->pending.keyboard);
		l->pending.mapped = mapped;
		l->pending.serial = l->ack ? l->ack : l->current.serial;
		l->changed |= layout || focus || l->ack;
		l->ack = 0;
		l->current = l->pending;
		l->initialized = true;
		if (layout || l->group->dirty) {
			schedule(layers, l->group);
		} else if (l->changed) {
			if (layers->ops.changed)
				layers->ops.changed(l, layers->ops.data);
			l->changed = false;
		}
	}
	if (yielded && layers->ops.yielded)
		layers->ops.yielded(l, layers->ops.data);
	if (focus)
		tp_wire_layer_focus_changed(layers->display);
}

static void ack_configure(struct tp_wire_layer *l, uint32_t serial) {
	for (unsigned i = 0; i < l->count; ++i) {
		unsigned index = (l->head + i) % l->capacity;
		if (l->queue[index] != serial)
			continue;
		bool was_full = l->count == TP_CONFIGURE_LIMIT;
		l->ack = l->queue[index];
		l->head = (index + 1) % l->capacity;
		l->count -= i + 1;
		if (was_full)
			schedule(l->surface->client->display->layers, l->group);
		return;
	}
	invalid(l, BAD_STATE, "unknown layer configure serial");
}

static void layer_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_layer *l = data;
	const union tam_wire_arg *a = r->args;
	if (r->opcode == 7) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (l->closed)
		return;
	switch (r->opcode) {
	case 0:
		if (a[0].u > INT32_MAX || a[1].u > INT32_MAX)
			invalid(l, BAD_SIZE, "layer size exceeds coordinate range");
		else {
			l->pending.width = a[0].u;
			l->pending.height = a[1].u;
		}
		break;
	case 1:
		if (a[0].u > 15)
			invalid(l, BAD_ANCHOR, "invalid layer anchors");
		else
			l->pending.anchor = a[0].u;
		break;
	case 2: l->pending.zone = a[0].i; break;
	case 3:
		for (unsigned i = 0; i < 4; ++i)
			l->pending.margin[i] = a[i].i;
		break;
	case 4:
		if (a[0].u > (l->version >= 4 ? ON_DEMAND : EXCLUSIVE))
			invalid(l, BAD_KEYBOARD, "invalid layer keyboard interactivity");
		else
			l->pending.keyboard = a[0].u;
		break;
	case 5:
		if (!tp_wire_popup_layer_parent(c, a[0].o, l))
			invalid(l, BAD_STATE, "popup requires a live, uncommitted role with no parent");
		break;
	case 6: ack_configure(l, a[0].u); break;
	case 8:
		if (a[0].u > OVERLAY)
			invalid(l, BAD_LAYER, "invalid layer");
		else
			l->pending.layer = a[0].u;
		break;
	}
}

static const struct tp_wire_handlers layer_handlers = {
	.request = layer_request, .destroy = layer_destroy,
};

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	const union tam_wire_arg *a = r->args;
	struct tp_wire_surface *s = tp_wire_surface_get(c, a[1].o);
	if (!s || s->window || s->layer || (s->role_kind && s->role_kind != TP_SURFACE_LAYER)) {
		tp_wire_error(c, r->object_id, BAD_ROLE, "surface already has a role");
		return;
	}
	if (a[3].u > OVERLAY) {
		tp_wire_error(c, r->object_id, BAD_LAYER, "invalid layer");
		return;
	}
	if (s->pending.state.buffer || s->current.state.buffer) {
		tp_wire_error(c, r->object_id, ALREADY_CONSTRUCTED, "surface already has a buffer");
		return;
	}
	struct tp_wire_layers *layers = c->display->layers;
	struct tp_wire_output *o = a[2].o ? tp_wire_output_from_resource(c, a[2].o) : layers->selected;
	struct tp_wire_layer_output *g = o ? output_group(layers, o) : NULL;
	struct tp_wire_layer *l = calloc(1, sizeof(*l));
	char *name = strdup(a[4].s);
	if (!l || !name || (o && !g)) {
		free(l);
		free(name);
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, a[0].n, &layer_handlers, l)) {
		free(l);
		free(name);
		return;
	}
	l->id = a[0].n;
	l->version = tam_wire_object_get(c->wire, l->id)->version;
	l->surface = s;
	l->queue = l->inline_queue;
	l->capacity = sizeof(l->inline_queue) / sizeof(l->inline_queue[0]);
	l->initial_layer = a[3].u;
	l->current = (struct tp_wire_layer_state){.output = o, .layer = a[3].u, .name = name};
	l->pending = l->current;
	s->role_kind = TP_SURFACE_LAYER;
	s->layer = l;
	if (g) {
		l->group = g;
		l->prev = g->tail;
		*g->tail = l;
		g->tail = &l->next;
		if (layers->ops.created)
			layers->ops.created(l, layers->ops.data);
	} else {
		close_layer(l);
	}
}

static const struct tp_wire_handlers manager_handlers = {.request = manager_request};

static void manager_bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	tp_wire_bind_child(c, id, &manager_handlers, NULL);
}

bool tp_wire_layer_enable(struct tp_wire_display *d, const struct tp_wire_layer_options *ops) {
	if (!d || !d->shell || d->layers || d->clients || d->socket.fd >= 0)
		return false;
	struct tp_wire_layers *layers = calloc(1, sizeof(*layers));
	if (!layers)
		return false;
	if (!tp_wire_global_add(d, &tam_wire_zwlr_layer_shell_v1_interface, 4,
			manager_bind, NULL, NULL)) {
		free(layers);
		return false;
	}
	layers->display = d;
	if (ops)
		layers->ops = *ops;
	d->layers = layers;
	return true;
}

void tp_wire_layer_finish(struct tp_wire_display *d) {
	struct tp_wire_layers *layers = d->layers;
	if (!layers)
		return;
	tam_loop_defer_cancel(d->loop, dispatch_layers, layers);
	while (layers->outputs) {
		struct tp_wire_layer_output *g = layers->outputs;
		layers->outputs = g->next;
		free(g);
	}
	free(layers);
	d->layers = NULL;
}
