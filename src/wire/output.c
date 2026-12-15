/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "capture_internal.h"
#include "lock_idle_internal.h"
#include "layer_internal.h"
#include "desktop_internal.h"
#include "output_control_internal.h"
#include <tam_wire_protocol.h>
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/xdg-output-unstable-v1.h"
#include <stdlib.h>
#include <string.h>

struct output_binding {
	struct output_binding *next, **prev;
	struct tp_wire_output *output;
	/* Only xdg-output bindings have a core association. */
	struct output_binding *core;
	struct tp_wire_client *client;
	uint32_t id, version;
	bool needs_done;
};

struct tp_wire_membership {
	struct tp_wire_membership *next_output, **prev_output;
	struct tp_wire_membership *next_surface, **prev_surface;
	struct tp_wire_surface *surface;
	struct tp_wire_output *output;
};

struct tp_wire_output {
	struct tp_wire_display *display;
	struct tp_wire_output *next, **prev;
	uint32_t global;
	struct tp_wire_output_state state;
	struct output_binding *bindings, *xdg;
	struct tp_wire_membership *members;
	struct tp_wire_control_head *control_head;
	uint64_t lock_token;
	bool lock_presented, lock_quiescent;
};

enum output_changes {
	GEOMETRY = 1, MODE = 2, SCALE = 4, NAME = 8, DESCRIPTION = 16,
	POSITION = 32, LOGICAL_SIZE = 64,
};

static void output_event(struct output_binding *b, uint16_t op,
	const union tam_wire_arg *args, size_t count) {
	tp_wire_event(b->client, b->id, op, args, count);
}

static void send_core(struct output_binding *b, unsigned changes) {
	const struct tp_wire_output_state *s = &b->output->state;
	if (changes & GEOMETRY) {
		union tam_wire_arg args[] = {{.i = 0}, {.i = 0}, {.i = s->mm_width},
			{.i = s->mm_height}, {.i = s->subpixel}, {.s = s->make},
			{.s = s->model}, {.i = s->transform}};
		output_event(b, 0, args, 8);
	}
	if (changes & MODE) {
		union tam_wire_arg args[] = {{.u = 1}, {.i = s->width},
			{.i = s->height}, {.i = s->refresh_mhz}};
		output_event(b, 1, args, 4);
	}
	if ((changes & SCALE) && b->version >= 2)
		output_event(b, 3, &(union tam_wire_arg){.i = s->scale}, 1);
	if ((changes & NAME) && b->version >= 4)
		output_event(b, 4, &(union tam_wire_arg){.s = s->name}, 1);
	if ((changes & DESCRIPTION) && b->version >= 4)
		output_event(b, 5, &(union tam_wire_arg){.s = s->description}, 1);
}

static bool send_xdg(struct output_binding *b, unsigned changes) {
	const struct tp_wire_output_state *s = &b->output->state;
	if (b->version >= 2 && (changes & NAME))
		output_event(b, 3, &(union tam_wire_arg){.s = s->name}, 1);
	bool description = ((changes & NAME) && b->version >= 2) ||
		((changes & DESCRIPTION) && b->version >= 3);
	if (description)
		output_event(b, 4, &(union tam_wire_arg){.s = s->description}, 1);
	if (changes & POSITION) {
		union tam_wire_arg args[] = {{.i = s->x}, {.i = s->y}};
		output_event(b, 0, args, 2);
	}
	if (changes & LOGICAL_SIZE) {
		union tam_wire_arg args[] = {{.i = s->logical_width}, {.i = s->logical_height}};
		output_event(b, 1, args, 2);
	}
	return description || (changes & (POSITION | LOGICAL_SIZE));
}

static void core_done(struct output_binding *b) {
	if (b->version >= 2)
		output_event(b, 2, NULL, 0);
}

static void binding_unlink(struct output_binding *b) {
	if (!b->prev)
		return;
	*b->prev = b->next;
	if (b->next)
		b->next->prev = b->prev;
	b->prev = NULL;
	b->next = NULL;
	b->output = NULL;
}

static void core_destroy(void *data) {
	struct output_binding *b = data;
	if (!b)
		return;
	if (b->output)
		for (struct output_binding *x = b->output->xdg; x; x = x->next)
			if (x->core == b)
				x->core = NULL;
	binding_unlink(b);
	free(b);
}

static void xdg_destroy(void *data) {
	struct output_binding *b = data;
	if (b) {
		binding_unlink(b);
		free(b);
	}
}

static const struct tp_wire_handlers core_handlers = {
	.request = tp_wire_destroy_request, .destroy = core_destroy,
};
static const struct tp_wire_handlers xdg_handlers = {
	.request = tp_wire_destroy_request, .destroy = xdg_destroy,
};

static struct output_binding *bind_output(struct tp_wire_client *c,
	uint32_t id, uint32_t version, struct tp_wire_output *output,
	struct output_binding **list, const struct tp_wire_handlers *handlers) {
	if (!output) {
		tp_wire_bind_child(c, id, handlers, NULL);
		return NULL;
	}
	struct output_binding *b = calloc(1, sizeof(*b));
	if (!b) {
		tp_wire_nomem(c);
		return NULL;
	}
	if (!tp_wire_bind_child(c, id, handlers, b)) {
		free(b);
		return NULL;
	}
	*b = (struct output_binding){.next = *list, .prev = list, .output = output,
		.client = c, .id = id, .version = version};
	if (*list)
		(*list)->prev = &b->next;
	*list = b;
	return b;
}

static void surface_event(struct tp_wire_surface *s, struct output_binding *b,
	bool enter) {
	tp_wire_event(s->client, s->id, enter ? 0 : 1,
		&(union tam_wire_arg){.o = b->id}, 1);
}

static void core_bind(struct tp_wire_client *c, uint32_t id, uint32_t version,
	void *data) {
	struct tp_wire_output *output = data;
	struct output_binding *b = bind_output(c, id, version,
		output->prev ? output : NULL, &output->bindings, &core_handlers);
	if (!b)
		return;
	send_core(b, GEOMETRY | MODE | SCALE | NAME | DESCRIPTION);
	core_done(b);
	if (c->display->desktop) {
		tp_wire_foreign_output_bound(output, c, id);
		tp_wire_workspace_output_bound(output, c, id);
	}
	for (struct tp_wire_membership *m = output->members; m; m = m->next_output)
		if (m->surface->client == c)
			surface_event(m->surface, b, true);
}

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct output_binding *core = tp_wire_resource_data(c, r->args[1].o, &core_handlers);
	struct tp_wire_output *output = core ? core->output : NULL;
	struct output_binding *b = bind_output(c, r->args[0].n, r->object->version,
		output, output ? &output->xdg : NULL, &xdg_handlers);
	if (!b)
		return;
	b->core = core;
	send_xdg(b, NAME | DESCRIPTION | POSITION | LOGICAL_SIZE);
	if (b->version < 3 || core->version < 2)
		output_event(b, 2, NULL, 0);
	else
		core_done(core);
}

static const struct tp_wire_handlers manager_handlers = {.request = manager_request};

static void manager_bind(struct tp_wire_client *c, uint32_t id, uint32_t version,
	void *data) {
	tp_wire_bind_child(c, id, &manager_handlers, NULL);
}

static bool valid_state(const struct tp_wire_output_state *s) {
	return s && s->name && *s->name && strlen(s->name) <= 255 &&
		s->description && strlen(s->description) <= 255 &&
		s->make && strlen(s->make) <= 255 && s->model && strlen(s->model) <= 255 &&
		s->width > 0 && s->height > 0 && s->refresh_mhz >= 0 &&
		s->mm_width >= 0 && s->mm_height >= 0 && s->scale > 0 &&
		s->logical_width > 0 && s->logical_height > 0 &&
		s->subpixel >= 0 && s->subpixel <= 5 && s->transform >= 0 && s->transform <= 7;
}

static void free_state(struct tp_wire_output_state *s) {
	free((void *)s->name);
	free((void *)s->make);
	free((void *)s->model);
	free((void *)s->description);
}

static bool store_state(struct tp_wire_output *o, const struct tp_wire_output_state *s) {
	struct tp_wire_output_state copy = *s;
	copy.name = strdup(s->name);
	copy.description = strdup(s->description);
	copy.make = strdup(s->make);
	copy.model = strdup(s->model);
	if (!copy.name || !copy.description || !copy.make || !copy.model) {
		free_state(&copy);
		return false;
	}
	free_state(&o->state);
	o->state = copy;
	return true;
}

static void output_free(void *data) {
	struct tp_wire_output *o = data;
	free_state(&o->state);
	free(o);
}

static void reset_lock_frame(struct tp_wire_output *o) {
	if (++o->display->lock_token == 0)
		++o->display->lock_token;
	o->lock_token = o->display->lock_token;
	o->lock_presented = false;
}

static void schedule_lock_frame(struct tp_wire_output *o) {
	struct tp_wire_lock_idle *lock = o->display->lock_idle;
	if (!o->lock_quiescent && lock->options.lock_frame_needed)
		lock->options.lock_frame_needed(o, lock->options.data);
}

void tp_wire_lock_outputs_reset(struct tp_wire_display *d) {
	for (struct tp_wire_output *o = d->outputs; o; o = o->next)
		reset_lock_frame(o);
	for (struct tp_wire_output *o = d->outputs; o; o = o->next)
		schedule_lock_frame(o);
}

bool tp_wire_lock_outputs_ready(struct tp_wire_display *d) {
	for (struct tp_wire_output *o = d->outputs; o; o = o->next)
		if (!o->lock_quiescent && !o->lock_presented)
			return false;
	return true;
}

void tp_wire_lock_output_quiescent(struct tp_wire_output *o, bool quiescent) {
	if (!o || !o->prev || o->lock_quiescent == quiescent)
		return;
	o->lock_quiescent = quiescent;
	if (!tp_wire_session_locked(o->display))
		return;
	reset_lock_frame(o);
	if (quiescent)
		tp_wire_lock_maybe_ack(o->display);
	else
		schedule_lock_frame(o);
}

uint64_t tp_wire_lock_frame_token(const struct tp_wire_output *o) {
	return o && o->prev && !o->lock_quiescent && !o->lock_presented &&
		tp_wire_session_locked(o->display) ? o->lock_token : 0;
}

void tp_wire_lock_frame_presented(struct tp_wire_output *o, uint64_t token) {
	if (token && token == tp_wire_lock_frame_token(o) && !o->lock_presented) {
		o->lock_presented = true;
		tp_wire_lock_maybe_ack(o->display);
	}
}

struct tp_wire_output *tp_wire_output_create(struct tp_wire_display *d,
	const struct tp_wire_output_state *s) {
	if (!d || !valid_state(s))
		return NULL;
	for (struct tp_wire_output *o = d->outputs; o; o = o->next)
		if (!strcmp(o->state.name, s->name))
			return NULL;
	if (!d->xdg_output_global)
		d->xdg_output_global = tp_wire_global_add(d,
			&tam_wire_zxdg_output_manager_v1_interface, 3, manager_bind, NULL, NULL);
	if (!d->xdg_output_global)
		return NULL;
	struct tp_wire_output *o = calloc(1, sizeof(*o));
	if (!o)
		return NULL;
	o->display = d;
	if (!store_state(o, s) || !(o->global = tp_wire_global_add(d,
			&tam_wire_output_interface, 4, core_bind, o, output_free))) {
		output_free(o);
		return NULL;
	}
	o->next = d->outputs;
	o->prev = &d->outputs;
	if (o->next)
		o->next->prev = &o->next;
	d->outputs = o;
	if (tp_wire_session_locked(d)) {
		reset_lock_frame(o);
		schedule_lock_frame(o);
	}
	return o;
}

bool tp_wire_output_update(struct tp_wire_output *o,
	const struct tp_wire_output_state *s) {
	if (!o || !o->prev || !valid_state(s) || strcmp(s->name, o->state.name))
		return false;
	const struct tp_wire_output_state *old = &o->state;
	bool capture_geometry = s->width != old->width || s->height != old->height ||
		s->transform != old->transform || s->scale != old->scale ||
		s->logical_width != old->logical_width || s->logical_height != old->logical_height;
	unsigned changes = 0;
	if (s->mm_width != old->mm_width || s->mm_height != old->mm_height ||
		s->subpixel != old->subpixel || s->transform != old->transform ||
		strcmp(s->make, old->make) || strcmp(s->model, old->model))
		changes |= GEOMETRY;
	if (s->width != old->width || s->height != old->height || s->refresh_mhz != old->refresh_mhz)
		changes |= MODE;
	if (s->scale != old->scale)
		changes |= SCALE;
	if (strcmp(s->description, old->description))
		changes |= DESCRIPTION;
	if (s->x != old->x || s->y != old->y)
		changes |= POSITION;
	if (s->logical_width != old->logical_width || s->logical_height != old->logical_height)
		changes |= LOGICAL_SIZE;
	if (!changes)
		return true;
	if (!store_state(o, s))
		return false;
	if (capture_geometry)
		tp_wire_capture_output_geometry(o->display, o);
	if (tp_wire_session_locked(o->display) &&
		(changes & (GEOMETRY | MODE | SCALE | POSITION | LOGICAL_SIZE))) {
		reset_lock_frame(o);
		tp_wire_lock_output_changed(o);
		schedule_lock_frame(o);
	}

	for (struct output_binding *b = o->bindings; b; b = b->next)
		send_core(b, changes);
	for (struct output_binding *b = o->xdg; b; b = b->next) {
		if (!send_xdg(b, changes))
			continue;
		if (b->version < 3 || !b->core || b->core->version < 2)
			output_event(b, 2, NULL, 0);
		else
			b->core->needs_done = true;
	}
	for (struct output_binding *b = o->bindings; b; b = b->next) {
		if (b->needs_done || (changes & (GEOMETRY | MODE | SCALE)) ||
			((changes & DESCRIPTION) && b->version >= 4))
			core_done(b);
		b->needs_done = false;
	}
	if (changes & (POSITION | LOGICAL_SIZE))
		tp_wire_layer_output_changed(o);
	return true;
}

static void membership_drop(struct tp_wire_membership *m, bool leave) {
	if (leave)
		for (struct output_binding *b = m->output->bindings; b; b = b->next)
			if (b->client == m->surface->client)
				surface_event(m->surface, b, false);
	*m->prev_output = m->next_output;
	if (m->next_output)
		m->next_output->prev_output = m->prev_output;
	*m->prev_surface = m->next_surface;
	if (m->next_surface)
		m->next_surface->prev_surface = m->prev_surface;
	free(m);
}

void tp_wire_output_remove(struct tp_wire_output *o) {
	if (!o || !o->prev)
		return;
	tp_wire_capture_forget(o->display, o);
	tp_wire_output_control_remove(o);
	tp_wire_lock_output_gone(o);
	tp_wire_layer_output_removed(o);
	if (o->display->desktop) {
		tp_wire_foreign_output_removed(o);
		tp_wire_workspace_output_removed(o);
	}
	while (o->members)
		membership_drop(o->members, true);
	while (o->xdg) {
		o->xdg->core = NULL;
		binding_unlink(o->xdg);
	}
	while (o->bindings)
		binding_unlink(o->bindings);
	*o->prev = o->next;
	if (o->next)
		o->next->prev = o->prev;
	o->prev = NULL;
	tp_wire_lock_maybe_ack(o->display);
	free_state(&o->state);
	o->state = (struct tp_wire_output_state){0};
	tp_wire_global_remove(o->display, o->global);
}

bool tp_wire_surface_output(struct tp_wire_surface *s, struct tp_wire_output *o,
	bool enter) {
	if (!s || !o || !o->prev || s->client->display != o->display)
		return false;
	for (struct tp_wire_membership *m = s->outputs; m; m = m->next_surface) {
		if (m->output != o)
			continue;
		if (!enter)
			membership_drop(m, true);
		return true;
	}
	if (!enter)
		return true;
	struct tp_wire_membership *m = malloc(sizeof(*m));
	if (!m)
		return false;
	*m = (struct tp_wire_membership){.surface = s, .output = o,
		.next_output = o->members, .prev_output = &o->members,
		.next_surface = s->outputs, .prev_surface = &s->outputs};
	if (o->members)
		o->members->prev_output = &m->next_output;
	if (s->outputs)
		s->outputs->prev_surface = &m->next_surface;
	o->members = s->outputs = m;
	for (struct output_binding *b = o->bindings; b; b = b->next)
		if (b->client == s->client)
			surface_event(s, b, true);
	return true;
}

bool tp_wire_surface_on_output(const struct tp_wire_surface *s,
	const struct tp_wire_output *o) {
	if (!s || !o)
		return false;
	for (struct tp_wire_membership *m = s->outputs; m; m = m->next_surface)
		if (m->output == o)
			return true;
	return false;
}

void tp_wire_surface_outputs_finish(struct tp_wire_surface *s) {
	while (s->outputs)
		membership_drop(s->outputs, false);
}

void tp_wire_output_sync(struct tp_wire_output *o, struct tp_wire_client *c,
	uint32_t feedback) {
	if (!o || o->display != c->display)
		return;
	for (struct output_binding *b = o->bindings; b; b = b->next)
		if (b->client == c)
			tp_wire_event(c, feedback, 0, &(union tam_wire_arg){.o = b->id}, 1);
}

struct tp_wire_output *tp_wire_output_from_resource(struct tp_wire_client *c, uint32_t id) {
	struct output_binding *binding = tp_wire_resource_data(c, id, &core_handlers);
	return binding ? binding->output : NULL;
}

const struct tp_wire_output_state *tp_wire_output_current(const struct tp_wire_output *o) {
	return o && o->prev ? &o->state : NULL;
}

struct tp_wire_display *tp_wire_output_display(const struct tp_wire_output *o) {
	return o && o->prev ? o->display : NULL;
}

bool tp_wire_outputs_for_client(struct tp_wire_output *o, struct tp_wire_client *c,
	void (*visit)(uint32_t, void *), void *data) {
	bool found = false;
	for (struct output_binding *b = o ? o->bindings : NULL; b; b = b->next) {
		if (b->client == c) {
			visit(b->id, data);
			found = true;
		}
	}
	return found;
}

struct tp_wire_control_head *tp_wire_output_control_head(struct tp_wire_output *o) {
	return o && o->prev ? o->control_head : NULL;
}

void tp_wire_output_control_set_head(struct tp_wire_output *o,
	struct tp_wire_control_head *head) {
	o->control_head = head;
}
