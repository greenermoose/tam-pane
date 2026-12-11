/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "capture_internal.h"
#include "desktop_internal.h"
#include "tam-pane/wire/ext-foreign-toplevel-list-v1.h"
#include "tam-pane/wire/wlr-foreign-toplevel-management-unstable-v1.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

struct tp_wire_foreign {
	struct tp_wire_foreign *next, **prev;
	struct tp_wire_window *window;
	struct tp_wire_output *output;
	struct foreign_handle *handles;
	char identifier[33];
	bool activated, fullscreen;
};

struct foreign_manager {
	struct foreign_manager *next, **prev;
	struct tp_wire_client *client;
	uint64_t binding;
	uint32_t id, version;
	bool ext;
};

struct foreign_handle {
	struct foreign_handle *next, **prev;
	struct tp_wire_foreign *foreign;
	struct tp_wire_client *client;
	uint64_t binding;
	uint32_t id, version;
	bool ext;
};

static void send_done(struct foreign_handle *h) {
	tp_wire_event(h->client, h->id, h->ext ? 1 : 5, NULL, 0);
}

static void send_state(struct foreign_handle *h) {
	struct tp_wire_foreign *f = h->foreign;
	uint32_t values[2];
	size_t n = 0;
	if (f->activated)
		values[n++] = 2;
	if (f->fullscreen && h->version >= 2)
		values[n++] = 3;
	tp_wire_event(h->client, h->id, 4,
		&(union tam_wire_arg){.a = {values, n * sizeof(*values)}}, 1);
}

static void send_parent(struct foreign_handle *h) {
	if (h->ext || h->version < 3)
		return;
	struct tp_wire_window *parent = h->foreign->window->state.parent;
	struct foreign_handle *p = parent && parent->foreign ? parent->foreign->handles : NULL;
	while (p && p->binding != h->binding)
		p = p->next;
	desktop_object(h->client, h->id, 7, p ? p->id : 0);
}

static void output_enter(uint32_t id, void *data) {
	struct foreign_handle *h = data;
	desktop_object(h->client, h->id, 2, id);
}

static void output_leave(uint32_t id, void *data) {
	struct foreign_handle *h = data;
	desktop_object(h->client, h->id, 3, id);
}

static void snapshot(struct foreign_handle *h) {
	struct tp_wire_foreign *f = h->foreign;
	const struct tp_wire_window_state *s = &f->window->state;
	if (h->ext)
		desktop_string(h->client, h->id, 4, f->identifier);
	desktop_string(h->client, h->id, h->ext ? 2 : 0, s->title);
	desktop_string(h->client, h->id, h->ext ? 3 : 1, s->app_id);
	if (!h->ext) {
		tp_wire_outputs_for_client(f->output, h->client, output_enter, h);
		send_state(h);
		send_parent(h);
	}
	send_done(h);
}

static void handle_unlink(struct foreign_handle *h) {
	if (!h->prev)
		return;
	*h->prev = h->next;
	if (h->next)
		h->next->prev = h->prev;
	h->prev = NULL;
	h->foreign = NULL;
}

static void handle_destroy(void *data) {
	struct foreign_handle *h = data;
	handle_unlink(h);
	free(h);
}

static void handle_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	struct foreign_handle *h = data;
	if (r->opcode == (h->ext ? 0 : 7)) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!h->foreign)
		return;
	if (r->opcode == 6 && (r->args[3].i < 0 || r->args[4].i < 0)) {
		tp_wire_error(c, h->id, 0, "negative toplevel rectangle dimensions");
		return;
	}
	const struct tp_wire_desktop_options *ops = &c->display->desktop->options;
	if (c->display->shell->locked || !ops->window_request)
		return;
	struct tp_wire_window *w = h->foreign->window;
	switch (r->opcode) {
	case 4:
		if (tp_wire_seat_has_resource(c, r->args[0].o))
			ops->window_request(w, TP_WIRE_DESKTOP_ACTIVATE, NULL, true, ops->data);
		break;
	case 5:
		ops->window_request(w, TP_WIRE_DESKTOP_CLOSE, NULL, true, ops->data);
		break;
	case 8:
	case 9: {
		uint32_t id = r->opcode == 8 ? r->args[0].o : 0;
		struct tp_wire_output *output = id ? tp_wire_output_from_resource(c, id) : NULL;
		if (!id || output)
			ops->window_request(w, TP_WIRE_DESKTOP_FULLSCREEN, output,
				r->opcode == 8, ops->data);
		break;
	}
	}
}

static const struct tp_wire_handlers handle_handlers = {
	.request = handle_request, .destroy = handle_destroy,
};

static struct foreign_handle *announce(struct foreign_manager *m, struct tp_wire_foreign *f) {
	struct tp_wire_client *c = m->client;
	if (c->dead || c->fatal)
		return NULL;
	struct foreign_handle *h = calloc(1, sizeof(*h));
	const struct tam_wire_interface *iface = m->ext ?
		&tam_wire_ext_foreign_toplevel_handle_v1_interface :
		&tam_wire_zwlr_foreign_toplevel_handle_v1_interface;
	uint32_t id = h ? tam_wire_object_new(c->wire, iface, m->version, NULL, NULL) : 0;
	if (!id || !tp_wire_bind_child(c, id, &handle_handlers, h)) {
		free(h);
		if (!id)
			tp_wire_nomem(c);
		return NULL;
	}
	*h = (struct foreign_handle){.next = f->handles, .prev = &f->handles,
		.foreign = f, .client = c, .binding = m->binding, .id = id,
		.version = m->version, .ext = m->ext};
	if (h->next)
		h->next->prev = &h->next;
	f->handles = h;
	desktop_new_id(c, m->id, 0, id);
	return h;
}

static void manager_unlink(struct foreign_manager *m) {
	if (!m->prev)
		return;
	*m->prev = m->next;
	if (m->next)
		m->next->prev = m->prev;
	m->prev = NULL;
}

static void manager_destroy(void *data) {
	struct foreign_manager *m = data;
	manager_unlink(m);
	free(m);
}

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct foreign_manager *m = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
	} else if (m->prev) {
		tp_wire_event(c, m->id, 1, NULL, 0);
		manager_unlink(m);
		if (!m->ext)
			tp_wire_resource_destroy(c, r->object_id);
	}
}

static const struct tp_wire_handlers manager_handlers = {
	.request = manager_request, .destroy = manager_destroy,
};

static void bind_manager(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	struct tp_wire_desktop *d = c->display->desktop;
	struct foreign_manager *m = calloc(1, sizeof(*m));
	if (!m) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &manager_handlers, m)) {
		free(m);
		return;
	}
	*m = (struct foreign_manager){.next = d->foreign, .prev = &d->foreign,
		.client = c, .id = id, .version = version, .ext = data != NULL,
		.binding = ++d->manager_id};
	if (m->next)
		m->next->prev = &m->next;
	d->foreign = m;
	/* Version 3 parent events can reference another window in this snapshot. */
	bool separate_parents = !m->ext && m->version >= 3;
	for (struct tp_wire_foreign *f = d->windows; f; f = f->next) {
		struct foreign_handle *h = announce(m, f);
		if (h && !separate_parents)
			snapshot(h);
	}
	if (separate_parents) {
		for (struct tp_wire_foreign *f = d->windows; f; f = f->next)
			if (f->handles && f->handles->binding == m->binding)
				snapshot(f->handles);
	}
}

bool tp_wire_foreign_enable(struct tp_wire_display *d, uint32_t globals[2]) {
	static const char ext = 1;
	globals[0] = tp_wire_global_add(d, &tam_wire_zwlr_foreign_toplevel_manager_v1_interface,
		3, bind_manager, NULL, NULL);
	globals[1] = tp_wire_global_add(d, &tam_wire_ext_foreign_toplevel_list_v1_interface,
		1, bind_manager, (void *)&ext, NULL);
	return globals[0] && globals[1];
}

void tp_wire_foreign_map(struct tp_wire_window *w) {
	struct tp_wire_client *c = w->base->client;
	struct tp_wire_desktop *d = c->display->desktop;
	if (!d || w->state.role != TP_WIRE_TOPLEVEL)
		return;
	struct tp_wire_foreign *f = calloc(1, sizeof(*f));
	if (!f || d->window_id == UINT64_MAX) {
		free(f);
		tp_wire_nomem(c);
		return;
	}
	*f = (struct tp_wire_foreign){.window = w, .next = d->windows, .prev = &d->windows};
	snprintf(f->identifier, sizeof(f->identifier), "%016" PRIx64 "%016" PRIx64,
		d->generation, ++d->window_id);
	if (f->next)
		f->next->prev = &f->next;
	d->windows = w->foreign = f;
}

void tp_wire_foreign_publish(struct tp_wire_window *w) {
	struct tp_wire_foreign *f = w->foreign;
	if (!f)
		return;
	struct tp_wire_desktop *d = w->base->client->display->desktop;
	for (struct foreign_manager *m = d->foreign; m; m = m->next) {
		struct foreign_handle *h = announce(m, f);
		if (h)
			snapshot(h);
	}
}

void tp_wire_foreign_unmap(struct tp_wire_window *w) {
	struct tp_wire_foreign *f = w->foreign;
	if (!f)
		return;
	tp_wire_capture_forget(w->base->client->display, w);
	while (f->handles) {
		struct foreign_handle *h = f->handles;
		tp_wire_event(h->client, h->id, h->ext ? 0 : 6, NULL, 0);
		handle_unlink(h);
	}
	*f->prev = f->next;
	if (f->next)
		f->next->prev = f->prev;
	w->foreign = NULL;
	free(f);
}

void tp_wire_foreign_metadata(struct tp_wire_window *w, bool title) {
	if (!w->foreign)
		return;
	for (struct foreign_handle *h = w->foreign->handles; h; h = h->next) {
		desktop_string(h->client, h->id, (h->ext ? 2 : 0) + !title,
			title ? w->state.title : w->state.app_id);
		send_done(h);
	}
}

void tp_wire_foreign_parent(struct tp_wire_window *w) {
	if (!w->foreign || !w->state.mapped)
		return;
	for (struct foreign_handle *h = w->foreign->handles; h; h = h->next) {
		if (!h->ext && h->version >= 3) {
			send_parent(h);
			send_done(h);
		}
	}
}

bool tp_wire_desktop_window_state(struct tp_wire_window *w, struct tp_wire_output *output,
	bool activated, bool fullscreen) {
	struct tp_wire_foreign *f = w ? w->foreign : NULL;
	if (!f || (output && tp_wire_output_display(output) != w->base->client->display))
		return false;
	struct tp_wire_output *old = f->output;
	bool focus_changed = f->activated != activated;
	bool fullscreen_changed = f->fullscreen != fullscreen;
	if (old == output && !focus_changed && !fullscreen_changed)
		return true;
	f->output = output;
	f->activated = activated;
	f->fullscreen = fullscreen;
	for (struct foreign_handle *h = f->handles; h; h = h->next) {
		if (h->ext)
			continue;
		bool changed = focus_changed || (fullscreen_changed && h->version >= 2);
		if (old != output) {
			changed |= tp_wire_outputs_for_client(old, h->client, output_leave, h);
			changed |= tp_wire_outputs_for_client(output, h->client, output_enter, h);
		}
		if (focus_changed || (fullscreen_changed && h->version >= 2))
			send_state(h);
		if (changed)
			send_done(h);
	}
	return true;
}

void tp_wire_foreign_output_bound(struct tp_wire_output *o, struct tp_wire_client *c, uint32_t id) {
	for (struct tp_wire_foreign *f = c->display->desktop->windows; f; f = f->next) {
		if (f->output != o)
			continue;
		for (struct foreign_handle *h = f->handles; h; h = h->next) {
			if (!h->ext && h->client == c) {
				output_enter(id, h);
				send_done(h);
			}
		}
	}
}

void tp_wire_foreign_output_removed(struct tp_wire_output *o) {
	struct tp_wire_desktop *d = tp_wire_output_display(o)->desktop;
	for (struct tp_wire_foreign *f = d->windows; f; f = f->next)
		if (f->output == o)
			tp_wire_desktop_window_state(f->window, NULL, f->activated, f->fullscreen);
}

struct tp_wire_window *tp_wire_foreign_from_resource(struct tp_wire_client *c, uint32_t id) {
	struct foreign_handle *h = tp_wire_resource_data(c, id, &handle_handlers);
	return h && h->ext && h->foreign ? h->foreign->window : NULL;
}
