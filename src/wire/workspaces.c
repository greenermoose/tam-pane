/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "desktop_internal.h"
#include "tam-pane/tags.h"
#include "tam-pane/wire/ext-workspace-v1.h"
#include "tam-pane/wire/output.h"
#include <stdio.h>
#include <stdlib.h>
#include <tam.h>

#define REQUEST_LIMIT 256

struct workspace_manager {
	struct workspace_manager *next, **prev;
	struct workspace_binding *bindings;
	struct tp_wire_client *client;
	struct tp_wire_workspace_request *requests;
	size_t count, capacity;
	uint32_t id;
	bool dirty;
};

struct workspace_group {
	struct workspace_group *next, **prev;
	struct workspace_binding *bindings;
	struct tp_wire_output *output;
	uint32_t active;
};

struct workspace_binding {
	struct workspace_binding *group_next, **group_prev;
	struct workspace_binding *manager_next, **manager_prev;
	struct workspace_manager *manager;
	struct workspace_group *group;
	struct tp_wire_client *client;
	uint32_t id, tags[TP_TAG_COUNT];
	unsigned refs;
};

struct workspace_handle {
	struct workspace_binding *binding;
	unsigned index;
};

static void finish_updates(struct tp_wire_desktop *d) {
	if (d->committing)
		return;
	for (struct workspace_manager *m = d->workspaces; m; m = m->next) {
		if (!m->dirty)
			continue;
		m->dirty = false;
		tp_wire_event(m->client, m->id, 2, NULL, 0);
	}
}

static void binding_unref(struct workspace_binding *b) {
	if (--b->refs == 0) {
		if (b->group_prev) {
			*b->group_prev = b->group_next;
			if (b->group_next)
				b->group_next->group_prev = b->group_prev;
		}
		if (b->manager_prev) {
			*b->manager_prev = b->manager_next;
			if (b->manager_next)
				b->manager_next->manager_prev = b->manager_prev;
		}
		free(b);
	}
}

static void group_destroy(void *data) {
	struct workspace_binding *b = data;
	b->id = 0;
	binding_unref(b);
}

static void workspace_destroy(void *data) {
	struct workspace_handle *h = data;
	h->binding->tags[h->index] = 0;
	binding_unref(h->binding);
	free(h);
}

static void group_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1)
		tp_wire_destroy_request(c, r, data);
}

static void workspace_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct workspace_handle *h = data;
	struct workspace_binding *b = h->binding;
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct workspace_manager *m = b->manager;
	if (!m || !b->group || r->opcode > 2 || c->display->shell->locked ||
		!c->display->desktop->options.workspace_commit)
		return;
	if (m->count == m->capacity) {
		size_t capacity = m->capacity ? 2 * m->capacity : 8;
		struct tp_wire_workspace_request *requests = capacity <= REQUEST_LIMIT ?
			realloc(m->requests, capacity * sizeof(*requests)) : NULL;
		if (!requests) {
			tp_wire_nomem(c);
			return;
		}
		m->requests = requests;
		m->capacity = capacity;
	}
	m->requests[m->count++] = (struct tp_wire_workspace_request){
		.output = b->group->output, .tag = h->index + 1, .activate = r->opcode == 1,
	};
}

static const struct tp_wire_handlers group_handlers = {
	.request = group_request, .destroy = group_destroy,
};
static const struct tp_wire_handlers workspace_handlers = {
	.request = workspace_request, .destroy = workspace_destroy,
};

static void output_enter(uint32_t id, void *data) {
	struct workspace_binding *b = data;
	desktop_object(b->client, b->id, 1, id);
}

static void output_leave(uint32_t id, void *data) {
	struct workspace_binding *b = data;
	desktop_object(b->client, b->id, 2, id);
}

static void announce_workspace(struct workspace_binding *b, unsigned index) {
	struct tp_wire_client *c = b->client;
	if (c->dead || c->fatal)
		return;
	struct workspace_handle *h = malloc(sizeof(*h));
	if (!h) {
		tp_wire_nomem(c);
		return;
	}
	uint32_t id = tp_wire_resource_new(c, &tam_wire_ext_workspace_handle_v1_interface);
	if (!id || !tp_wire_bind_child(c, id, &workspace_handlers, h)) {
		free(h);
		return;
	}
	*h = (struct workspace_handle){.binding = b, .index = index};
	++b->refs;
	b->tags[index] = id;
	char name[16], stable[272];
	snprintf(name, sizeof(name), "%u", index + 1);
	snprintf(stable, sizeof(stable), "%s:%s", tp_wire_output_current(b->group->output)->name, name);
	desktop_new_id(c, b->manager->id, 1, id);
	desktop_string(c, id, 0, stable);
	desktop_string(c, id, 1, name);
	uint32_t coord = index;
	tp_wire_event(c, id, 2, &(union tam_wire_arg){.a = {&coord, sizeof(coord)}}, 1);
	desktop_uint(c, id, 3, (b->group->active >> index) & 1u);
	desktop_uint(c, id, 4, c->display->desktop->options.workspace_commit ? 3 : 0);
	desktop_object(c, b->id, 3, id);
}

static void announce_group(struct workspace_manager *m, struct workspace_group *g) {
	struct tp_wire_client *c = m->client;
	if (c->dead || c->fatal)
		return;
	struct workspace_binding *b = calloc(1, sizeof(*b));
	if (!b) {
		tp_wire_nomem(c);
		return;
	}
	uint32_t id = tp_wire_resource_new(c, &tam_wire_ext_workspace_group_handle_v1_interface);
	if (!id || !tp_wire_bind_child(c, id, &group_handlers, b)) {
		free(b);
		return;
	}
	*b = (struct workspace_binding){.group = g, .manager = m, .client = c,
		.group_next = g->bindings, .group_prev = &g->bindings,
		.manager_next = m->bindings, .manager_prev = &m->bindings,
		.id = id, .refs = 1};
	if (b->group_next)
		b->group_next->group_prev = &b->group_next;
	if (b->manager_next)
		b->manager_next->manager_prev = &b->manager_next;
	g->bindings = m->bindings = b;
	desktop_new_id(c, m->id, 0, id);
	desktop_uint(c, id, 0, 0);
	tp_wire_outputs_for_client(g->output, c, output_enter, b);
	for (unsigned i = 0; i < TP_TAG_COUNT; ++i)
		announce_workspace(b, i);
	m->dirty = true;
}

static void manager_destroy(void *data) {
	struct workspace_manager *m = data;
	while (m->bindings) {
		struct workspace_binding *b = m->bindings;
		m->bindings = b->manager_next;
		b->manager = NULL;
		b->manager_prev = NULL;
		if (b->group_prev) {
			*b->group_prev = b->group_next;
			if (b->group_next)
				b->group_next->group_prev = b->group_prev;
			b->group_prev = NULL;
			b->group = NULL;
		}
	}
	*m->prev = m->next;
	if (m->next)
		m->next->prev = m->prev;
	free(m->requests);
	free(m);
}

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct workspace_manager *m = data;
	struct tp_wire_desktop *d = c->display->desktop;
	if (r->opcode == 1) {
		tp_wire_event(c, m->id, 3, NULL, 0);
		tp_wire_resource_destroy(c, m->id);
		return;
	}
	if (m->count && !c->display->shell->locked && d->options.workspace_commit) {
		d->committing = true;
		d->options.workspace_commit(m->requests, m->count, d->options.data);
		d->committing = false;
		finish_updates(d);
	}
	m->count = 0;
}

static const struct tp_wire_handlers manager_handlers = {
	.request = manager_request, .destroy = manager_destroy,
};

static void bind_manager(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	struct tp_wire_desktop *d = c->display->desktop;
	struct workspace_manager *m = calloc(1, sizeof(*m));
	if (!m) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &manager_handlers, m)) {
		free(m);
		return;
	}
	*m = (struct workspace_manager){.next = d->workspaces, .prev = &d->workspaces,
		.client = c, .id = id, .dirty = true};
	if (m->next)
		m->next->prev = &m->next;
	d->workspaces = m;
	for (struct workspace_group *g = d->groups; g; g = g->next)
		announce_group(m, g);
	m->dirty = false;
	tp_wire_event(c, id, 2, NULL, 0);
}

bool tp_wire_workspace_enable(struct tp_wire_display *d, uint32_t *global) {
	*global = tp_wire_global_add(d, &tam_wire_ext_workspace_manager_v1_interface,
		1, bind_manager, NULL, NULL);
	return *global != 0;
}

static struct workspace_group *find_group(struct tp_wire_desktop *d, struct tp_wire_output *o) {
	for (struct workspace_group *g = d->groups; g; g = g->next)
		if (g->output == o)
			return g;
	return NULL;
}

bool tp_wire_desktop_tags(struct tp_wire_output *o, uint32_t active) {
	struct tp_wire_display *display = tp_wire_output_display(o);
	if (!display || !display->desktop || (active & ~TP_TAG_ALL))
		return false;
	struct tp_wire_desktop *d = display->desktop;
	struct workspace_group *g = find_group(d, o);
	if (!g) {
		g = calloc(1, sizeof(*g));
		if (!g)
			return false;
		*g = (struct workspace_group){.next = d->groups, .prev = &d->groups,
			.output = o, .active = active};
		if (g->next)
			g->next->prev = &g->next;
		d->groups = g;
		for (struct workspace_manager *m = d->workspaces; m; m = m->next)
			announce_group(m, g);
	} else {
		uint32_t changed = g->active ^ active;
		if (!changed)
			return true;
		g->active = active;
		for (struct workspace_binding *b = g->bindings; b; b = b->group_next) {
			for (unsigned i = 0; i < TP_TAG_COUNT; ++i) {
				if ((changed & (1u << i)) && b->tags[i]) {
					desktop_uint(b->client, b->tags[i], 3, (active >> i) & 1u);
					b->manager->dirty = true;
				}
			}
		}
	}
	finish_updates(d);
	return true;
}

void tp_wire_workspace_output_bound(struct tp_wire_output *o, struct tp_wire_client *c, uint32_t id) {
	struct tp_wire_desktop *d = c->display->desktop;
	struct workspace_group *g = find_group(d, o);
	if (!g)
		return;
	for (struct workspace_binding *b = g->bindings; b; b = b->group_next) {
		if (b->client == c && b->id) {
			output_enter(id, b);
			b->manager->dirty = true;
		}
	}
	finish_updates(d);
}

static void drop_group(struct workspace_group *g) {
	*g->prev = g->next;
	if (g->next)
		g->next->prev = g->prev;
	free(g);
}

void tp_wire_workspace_output_removed(struct tp_wire_output *o) {
	struct tp_wire_desktop *d = tp_wire_output_display(o)->desktop;
	struct workspace_group *g = find_group(d, o);
	if (!g)
		return;
	for (struct workspace_manager *m = d->workspaces; m; m = m->next) {
		size_t keep = 0;
		for (size_t i = 0; i < m->count; ++i)
			if (m->requests[i].output != o)
				m->requests[keep++] = m->requests[i];
		m->count = keep;
	}
	while (g->bindings) {
		struct workspace_binding *b = g->bindings;
		if (b->id)
			tp_wire_outputs_for_client(o, b->client, output_leave, b);
		for (unsigned i = 0; i < TP_TAG_COUNT; ++i) {
			if (!b->tags[i])
				continue;
			if (b->id)
				desktop_object(b->client, b->id, 4, b->tags[i]);
			tp_wire_event(b->client, b->tags[i], 5, NULL, 0);
		}
		if (b->id)
			tp_wire_event(b->client, b->id, 5, NULL, 0);
		b->manager->dirty = true;
		g->bindings = b->group_next;
		b->group_prev = NULL;
		b->group = NULL;
	}
	drop_group(g);
	finish_updates(d);
}

void tp_wire_workspace_lock(struct tp_wire_display *display) {
	if (display->desktop)
		for (struct workspace_manager *m = display->desktop->workspaces; m; m = m->next)
			m->count = 0;
}

void tp_wire_workspace_finish(struct tp_wire_display *display) {
	while (display->desktop->groups)
		drop_group(display->desktop->groups);
}

bool tp_wire_desktop_enable(struct tp_wire_display *display, const struct tp_wire_desktop_options *ops) {
	if (!display || !display->shell || display->desktop || display->clients || display->socket.fd >= 0)
		return false;
	struct tp_wire_desktop *d = calloc(1, sizeof(*d));
	if (!d)
		return false;
	if (tam_random_bytes(&d->generation, sizeof(d->generation)) != 0) {
		free(d);
		return false;
	}
	if (ops)
		d->options = *ops;
	uint32_t globals[3] = {0};
	if (tp_wire_foreign_enable(display, globals) &&
		tp_wire_workspace_enable(display, &globals[2])) {
		display->desktop = d;
		return true;
	}
	for (unsigned i = 0; i < 3; ++i)
		if (globals[i])
			tp_wire_global_remove(display, globals[i]);
	free(d);
	return false;
}
