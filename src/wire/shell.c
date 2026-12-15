/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "layer_internal.h"
#include "desktop_internal.h"
#include "tam-pane/wire/xdg-activation-v1.h"
#include "tam-pane/wire/xdg-decoration-unstable-v1.h"
#include <tam_wire_xdg_protocol.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const struct tp_wire_handlers xdg_surface_handlers;

static struct tp_wire_shell *shell(const struct tp_wire_window *w) {
	return w->base->client->display->shell;
}

static uint32_t serial_next(struct tp_wire_display *d) {
	if (++d->serial == 0)
		++d->serial;
	return d->serial;
}

const struct tp_wire_window_state *tp_wire_window_current(const struct tp_wire_window *w) {
	return &w->state;
}

struct tp_wire_surface *tp_wire_window_surface(const struct tp_wire_window *w) {
	return w->surface;
}

struct tp_wire_window *tp_wire_surface_window(const struct tp_wire_surface *surface) {
	return surface ? surface->window : NULL;
}

struct tp_wire_client *tp_wire_window_client(const struct tp_wire_window *w) {
	return w && w->surface ? w->surface->client : NULL;
}

void tp_wire_shell_changed(struct tp_wire_window *w) {
	const struct tp_wire_shell_options *ops = &shell(w)->options;
	if (w->announced && ops->changed)
		ops->changed(w, ops->data);
}

void tp_wire_shell_parent(struct tp_wire_window *w, struct tp_wire_window *parent) {
	if (w->state.parent == parent && !w->state.layer_parent)
		return;
	if (w->child_prev) {
		*w->child_prev = w->sibling;
		if (w->sibling)
			w->sibling->child_prev = w->child_prev;
	}
	w->child_prev = NULL;
	w->sibling = NULL;
	w->state.parent = parent;
	w->state.layer_parent = NULL;
	if (parent) {
		w->child_prev = &parent->child;
		w->sibling = parent->child;
		if (w->sibling)
			w->sibling->child_prev = &w->sibling;
		parent->child = w;
	}
	tp_wire_foreign_parent(w);
}

static void dequeue(struct tp_wire_window *w) {
	if (!w->queue_prev)
		return;
	*w->queue_prev = w->queue_next;
	if (w->queue_next)
		w->queue_next->queue_prev = w->queue_prev;
	else
		shell(w)->tail = w->queue_prev;
	w->queue_next = NULL;
	w->queue_prev = NULL;
}

static uint32_t versioned_states(const struct tp_wire_window *w) {
	uint32_t allowed = w->version >= 7 ? 0x3ffe :
		w->version >= 6 ? 0x3fe : w->version >= 2 ? 0x1fe : 0x1e;
	return w->desired.states & allowed;
}

static void send_toplevel(struct tp_wire_window *w, uint32_t states) {
	struct tp_wire_client *c = w->base->client;
	bool initial = !w->configured;
	if (w->version >= 5 && (initial || w->sent.capabilities != w->desired.capabilities)) {
		uint32_t caps[4];
		size_t n = 0;
		for (unsigned i = 1; i <= 4; ++i)
			if (w->desired.capabilities & (1u << i))
				caps[n++] = i;
		union tam_wire_arg arg = {.a = {caps, n * sizeof(*caps)}};
		tp_wire_event(c, w->role_id, 3, &arg, 1);
	}
	if (w->version >= 4 &&
		(initial || w->sent.bounds_width != w->desired.bounds_width ||
		 w->sent.bounds_height != w->desired.bounds_height)) {
		union tam_wire_arg a[] = {{.i = w->desired.bounds_width}, {.i = w->desired.bounds_height}};
		tp_wire_event(c, w->role_id, 2, a, 2);
	}
	uint32_t values[13];
	size_t n = 0;
	for (unsigned i = 1; i <= 13; ++i)
		if (states & (1u << i))
			values[n++] = i;
	union tam_wire_arg a[] = {{.i = w->desired.width}, {.i = w->desired.height},
		{.a = {values, n * sizeof(*values)}}};
	tp_wire_event(c, w->role_id, 0, a, 3);
}

static bool same_box(struct tp_wire_shell_box a, struct tp_wire_shell_box b) {
	return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

static bool reserve_configure(struct tp_wire_window *w) {
	if (w->count < w->capacity)
		return true;
	unsigned cap = w->capacity * 2;
	struct tp_wire_configure *queue = malloc(cap * sizeof(*queue));
	if (!queue)
		return false;
	for (unsigned i = 0; i < w->count; ++i)
		queue[i] = w->configures[(w->head + i) % w->capacity];
	if (w->configures != w->inline_queue)
		free(w->configures);
	w->configures = queue;
	w->head = 0;
	w->capacity = cap;
	return true;
}

static void dispatch_configures(void *data) {
	struct tp_wire_shell *s = data;
	struct tp_wire_client *flush = NULL;
	while (s->queued) {
		struct tp_wire_window *w = s->queued;
		dequeue(w);
		struct tp_wire_client *c = w->base->client;
		if (c->dead || c->fatal || w->dismissed)
			continue;
		if (!c->dispatching) {
			c->dispatching = true;
			c->shell_flush_next = flush;
			flush = c;
		}
		struct tp_wire_configure next = {0};
		bool toplevel = w->state.role == TP_WIRE_TOPLEVEL;
		if (toplevel) {
			next.states = versioned_states(w);
			next.decoration = tp_wire_shell_decoration_mode(w);
			next.decoration_id = w->decoration_id ? w->decoration_epoch : 0;
			if (w->configured && !w->force && next.states == w->sent.states &&
				w->desired.width == w->sent.width && w->desired.height == w->sent.height &&
				(w->version < 4 || (w->desired.bounds_width == w->sent.bounds_width &&
				 w->desired.bounds_height == w->sent.bounds_height)) &&
				(w->version < 5 || w->desired.capabilities == w->sent.capabilities) &&
				(!w->decoration_id || (w->decoration_sent && next.decoration == w->sent_mode)))
				continue;
		} else {
			if (!tp_wire_positioner_place(w, &next.popup)) {
				tp_wire_error(c, w->base->id, TP_XDG_POSITIONER, "invalid popup placement");
				continue;
			}
			if (w->configured && !w->force && !w->reposition_pending &&
				same_box(next.popup, w->sent_popup))
				continue;
		}
		if (!reserve_configure(w)) {
			tp_wire_nomem(c);
			continue;
		}
		next.serial = serial_next(s->display);
		if (toplevel) {
			send_toplevel(w, next.states);
			if (w->decoration_id && (!w->decoration_sent || next.decoration != w->sent_mode)) {
				union tam_wire_arg mode = {.u = next.decoration};
				tp_wire_event(c, w->decoration_id, 0, &mode, 1);
				w->decoration_sent = true;
			}
			next.width = w->desired.width;
			next.height = w->desired.height;
			w->sent = w->desired;
			w->sent.states = next.states;
			w->sent_mode = next.decoration;
		} else {
			if (w->reposition_pending) {
				union tam_wire_arg token = {.u = w->reposition};
				tp_wire_event(c, w->role_id, 2, &token, 1);
				w->reposition_pending = false;
			}
			union tam_wire_arg a[] = {{.i = next.popup.x}, {.i = next.popup.y},
				{.i = next.popup.width}, {.i = next.popup.height}};
			tp_wire_event(c, w->role_id, 0, a, 4);
			w->sent_popup = next.popup;
		}
		union tam_wire_arg serial = {.u = next.serial};
		if (tp_wire_event(c, w->id, 0, &serial, 1)) {
			if (toplevel && s->options.configured)
				s->options.configured(w, next.serial, s->options.data);
			w->configures[(w->head + w->count++) % w->capacity] = next;
			w->configured = true;
			w->force = false;
		}
	}
	while (flush) {
		struct tp_wire_client *next = flush->shell_flush_next;
		flush->shell_flush_next = NULL;
		tp_wire_client_flush_batch(flush);
		flush = next;
	}
}

void tp_wire_shell_schedule(struct tp_wire_window *w, bool force) {
	w->force |= force;
	if (!w->initialized || w->dismissed || w->queue_prev || w->count == TP_CONFIGURE_LIMIT ||
		w->base->client->dead || w->base->client->fatal)
		return;
	struct tp_wire_shell *s = shell(w);
	if (!s->queued && tam_loop_defer(s->display->loop, dispatch_configures, s) < 0) {
		tp_wire_nomem(w->base->client);
		return;
	}
	w->queue_prev = s->tail;
	*s->tail = w;
	s->tail = &w->queue_next;
}

bool tp_wire_window_configure(struct tp_wire_window *w, const struct tp_wire_toplevel_configure *cfg) {
	if (!w || !cfg || w->state.role != TP_WIRE_TOPLEVEL || !w->role_id ||
		cfg->width < 0 || cfg->height < 0 || cfg->bounds_width < 0 || cfg->bounds_height < 0)
		return false;
	w->desired = *cfg;
	tp_wire_shell_schedule(w, false);
	return true;
}

void tp_wire_window_close(struct tp_wire_window *w) {
	if (w->role_id && w->state.role == TP_WIRE_TOPLEVEL)
		tp_wire_event(w->base->client, w->role_id, 1, NULL, 0);
}

int tp_wire_window_pid(const struct tp_wire_window *w) {
	pid_t pid = 0;
	if (w)
		tam_wire_peer_cred(tam_wire_fd(w->base->client->wire), &pid, NULL, NULL);
	return pid;
}

bool tp_wire_window_ping(struct tp_wire_window *w) {
	if (!w->role_id || w->base->ping)
		return false;
	union tam_wire_arg a = {.u = serial_next(shell(w)->display)};
	if (!tp_wire_event(w->base->client, w->base->id, 0, &a, 1))
		return false;
	w->base->ping = a.u;
	w->base->ping_window = w;
	return true;
}

static void reset_window(struct tp_wire_window *w) {
	w->pending_grab_seat = 0;
	dequeue(w);
	w->initialized = w->configured = w->ack_pending = w->force = false;
	w->reposition_pending = w->decoration_sent = w->decoration_reset = false;
	w->head = w->count = 0;
	w->state.serial = w->state.states = w->state.decoration = 0;
	w->state.mapped = false;
	w->state.configured_width = w->state.configured_height = 0;
	w->state.requested_fullscreen = false;
	if (w->surface)
		tp_wire_seat_shell_unmap(w->surface);
	w->geometry_dirty = w->has_geometry = false;
	w->state.geometry = (struct tp_wire_shell_box){0};
	w->state.popup = (struct tp_wire_shell_box){0};
	w->desired = (struct tp_wire_toplevel_configure){0};
	w->requested_mode = 0;
	w->state.min_width = w->state.min_height = w->state.max_width = w->state.max_height = 0;
	memset(w->pending_limits, 0, sizeof(w->pending_limits));
	free(w->title);
	free(w->app_id);
	w->title = w->app_id = NULL;
	w->state.title = w->state.app_id = NULL;
	while (w->child) {
		struct tp_wire_window *child = w->child;
		if (child->state.role == TP_WIRE_POPUP)
			tp_wire_popup_dismiss(child);
		else {
			tp_wire_shell_parent(child, w->state.parent);
			tp_wire_shell_changed(child);
		}
	}
	tp_wire_popup_reset_grab(w);
	tp_wire_shell_parent(w, NULL);
	tp_wire_foreign_unmap(w);
}

void tp_wire_shell_role_destroy(void *data) {
	struct tp_wire_window *w = data;
	bool notify = w->announced;
	w->role_id = 0;
	/* Discard the content first, so the handler's scene update drops its
	 * hold on the client's buffer. Notify while title/app_id are still
	 * live: handlers may emit events (window.close) that read them. */
	if (w->surface)
		tp_wire_shell_discard_buffer(w->surface);
	const struct tp_wire_shell_options *ops = &shell(w)->options;
	if (notify && ops->destroyed)
		ops->destroyed(w, ops->data);
	reset_window(w);
	w->dismissed = false;
	w->announced = false;
}

static void xdg_surface_destroy(void *data) {
	struct tp_wire_window *w = data;
	if (w->role_id)
		tp_wire_resource_destroy(w->base->client, w->role_id);
	dequeue(w);
	if (w->base->ping_window == w) {
		w->base->ping_window = NULL;
		w->base->ping = 0;
	}
	*w->base_prev = w->base_next;
	if (w->base_next)
		w->base_next->base_prev = w->base_prev;
	if (w->surface)
		w->surface->window = NULL;
	if (w->configures != w->inline_queue)
		free(w->configures);
	free(w);
}

bool tp_wire_shell_surface_destroy_request(struct tp_wire_surface *s) {
	if (!s->window)
		return true;
	tp_wire_error(s->client, s->id, 4, "destroy xdg_surface first");
	return false;
}

void tp_wire_shell_surface_destroyed(struct tp_wire_surface *s) {
	if (!s->window)
		return;
	struct tp_wire_window *w = s->window;
	if (w->role_id)
		tp_wire_shell_role_destroy(w);
	w->surface = NULL;
	s->window = NULL;
}

bool tp_wire_shell_attach(struct tp_wire_surface *s) {
	struct tp_wire_window *w = s->window;
	if (!w)
		return true;
	if (w->decoration_id && w->decoration_version == 1 && !w->decoration_sent) {
		tp_wire_error(s->client, w->decoration_id, 0, "buffer before decoration configure");
		return false;
	}
	if (!w->configured && !w->dismissed) {
		tp_wire_error(s->client, w->id, TP_XDG_BUFFER, "buffer before xdg configure");
		return false;
	}
	return true;
}

bool tp_wire_shell_precommit(struct tp_wire_surface *s) {
	struct tp_wire_window *w = s->window;
	if (!w->role_id) {
		tp_wire_error(s->client, w->id, TP_XDG_NOT_CONSTRUCTED, "xdg surface has no role");
		return false;
	}
	if (w->dismissed)
		return true;
	if (s->pending.state.buffer && !w->ack_pending && !w->state.serial) {
		tp_wire_error(s->client, w->id, TP_XDG_BUFFER, "buffer before acknowledging configure");
		return false;
	}
	bool has_parent = w->state.parent || w->state.layer_parent;
	bool parent_mapped = w->state.parent ? w->state.parent->state.mapped :
		w->state.layer_parent && w->state.layer_parent->current.mapped;
	if (w->state.role == TP_WIRE_POPUP &&
		(!has_parent || (s->pending.state.buffer && !parent_mapped))) {
		tp_wire_error(s->client, w->base->id, TP_XDG_POPUP_PARENT, "popup needs a mapped parent");
		return false;
	}
	for (unsigned i = 0; i < 2; ++i) {
		if (w->pending_limits[i + 2] && w->pending_limits[i] > w->pending_limits[i + 2]) {
			tp_wire_error(s->client, w->role_id, 2, "minimum size exceeds maximum");
			return false;
		}
	}
	return true;
}

struct geometry_bounds {
	int64_t x1, y1, x2, y2, x, y;
	bool valid;
};

static void geometry_child(struct tp_wire_surface *s, int32_t x, int32_t y,
	bool above, void *data) {
	struct geometry_bounds *bounds = data;
	bounds->x += x;
	bounds->y += y;
	const struct tp_wire_surface_state *state = tp_wire_surface_current(s);
	if (state->width > 0 && state->height > 0) {
		int64_t right = bounds->x + state->width, bottom = bounds->y + state->height;
		if (!bounds->valid || bounds->x < bounds->x1) bounds->x1 = bounds->x;
		if (!bounds->valid || bounds->y < bounds->y1) bounds->y1 = bounds->y;
		if (!bounds->valid || right > bounds->x2) bounds->x2 = right;
		if (!bounds->valid || bottom > bounds->y2) bounds->y2 = bottom;
		bounds->valid = true;
	}
	tp_wire_surface_for_each_child(s, geometry_child, bounds);
	bounds->x -= x;
	bounds->y -= y;
}

static int32_t clamp_i32(int64_t n) {
	if (n > INT32_MAX) return INT32_MAX;
	if (n < INT32_MIN) return INT32_MIN;
	return (int32_t)n;
}

static void window_geometry(struct tp_wire_window *w) {
	struct geometry_bounds b = {0};
	geometry_child(w->surface, 0, 0, true, &b);
	if (!b.valid)
		return;
	if (w->has_geometry) {
		struct tp_wire_shell_box g = w->geometry;
		int64_t right = (int64_t)g.x + g.width, bottom = (int64_t)g.y + g.height;
		if (g.x > b.x1) b.x1 = g.x;
		if (g.y > b.y1) b.y1 = g.y;
		if (right < b.x2) b.x2 = right;
		if (bottom < b.y2) b.y2 = bottom;
	}
	if (b.x2 <= b.x1 || b.y2 <= b.y1) {
		tp_wire_error(w->base->client, w->id, TP_XDG_SIZE, "window geometry misses surface");
		return;
	}
	w->state.geometry = (struct tp_wire_shell_box){clamp_i32(b.x1), clamp_i32(b.y1),
		clamp_i32(b.x2 - b.x1), clamp_i32(b.y2 - b.y1)};
}

static void reconstrain_children(struct tp_wire_window *w) {
	tp_wire_popup_layer_bounds(w);
	for (struct tp_wire_window *child = w->child; child; child = child->sibling)
		if (child->state.role == TP_WIRE_POPUP && child->rules.reactive)
			tp_wire_shell_schedule(child, false);
}

void tp_wire_shell_committed(struct tp_wire_surface *s) {
	struct tp_wire_window *w = s->window;
	if (!w) {
		if (!s->client->display->shell)
			return;
		for (s = tp_wire_surface_parent(s); s; s = tp_wire_surface_parent(s)) {
			w = s->window;
			if (w && w->state.mapped && !w->has_geometry) {
				struct tp_wire_shell_box old = w->state.geometry;
				window_geometry(w);
				if (!same_box(old, w->state.geometry)) {
					reconstrain_children(w);
					tp_wire_shell_changed(w);
				}
				return;
			}
		}
		return;
	}
	if (w->dismissed) {
		tp_wire_shell_discard_buffer(s);
		return;
	}
	bool has_buffer = s->current.state.buffer != NULL;
	if (!has_buffer && w->state.mapped) {
		if (w->state.role == TP_WIRE_POPUP)
			tp_wire_popup_dismiss(w);
		else {
			reset_window(w);
			tp_wire_shell_changed(w);
		}
		return;
	}
	if (!w->initialized) {
		w->initialized = w->announced = true;
		const struct tp_wire_shell_options *ops = &shell(w)->options;
		if (ops->initial)
			ops->initial(w, ops->data);
		tp_wire_shell_schedule(w, true);
	}
	bool first_map = has_buffer && !w->state.mapped;
	struct tp_wire_shell_box old_popup = w->state.popup;
	if (w->ack_pending) {
		w->state.serial = w->ack.serial;
		w->state.configured_width = w->ack.width;
		w->state.configured_height = w->ack.height;
		w->state.states = w->ack.states;
		w->state.popup = w->ack.popup;
		if (w->decoration_id && w->ack.decoration_id == w->decoration_epoch)
			w->state.decoration = w->ack.decoration;
		w->ack_pending = false;
	}
	if (w->decoration_reset) {
		w->state.decoration = 0;
		w->decoration_reset = false;
	}
	struct tp_wire_shell_box old = w->state.geometry;
	bool geometry_dirty = w->geometry_dirty;
	if (geometry_dirty) {
		w->geometry = w->pending_geometry;
		w->geometry_dirty = false;
		w->has_geometry = true;
	}
	if (has_buffer && (first_map || geometry_dirty || !w->has_geometry))
		window_geometry(w);
	if (s->client->fatal)
		return;
	w->state.mapped = has_buffer;
	if (first_map)
		tp_wire_foreign_map(w);
	if (!same_box(old, w->state.geometry) || !same_box(old_popup, w->state.popup))
		reconstrain_children(w);
	w->state.min_width = w->pending_limits[0];
	w->state.min_height = w->pending_limits[1];
	w->state.max_width = w->pending_limits[2];
	w->state.max_height = w->pending_limits[3];
	tp_wire_shell_changed(w);
	if (first_map)
		tp_wire_foreign_publish(w);
}

static void ack_configure(struct tp_wire_window *w, uint32_t serial) {
	for (unsigned i = 0; i < w->count; ++i) {
		unsigned at = (w->head + i) % w->capacity;
		if (w->configures[at].serial != serial)
			continue;
		w->ack = w->configures[at];
		w->ack_pending = true;
		bool full = w->count == TP_CONFIGURE_LIMIT;
		w->head = (at + 1) % w->capacity;
		w->count -= i + 1;
		if (full)
			tp_wire_shell_schedule(w, false);
		return;
	}
	tp_wire_error(w->base->client, w->id, TP_XDG_SERIAL, "unknown configure serial");
}

static void xdg_surface_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_window *w = data;
	const union tam_wire_arg *a = r->args;
	if (r->opcode == 0) {
		if (w->role_id)
			tp_wire_error(c, w->id, TP_XDG_DEFUNCT_ROLE, "destroy the xdg role first");
		else
			tp_wire_resource_destroy(c, w->id);
		return;
	}
	if (r->opcode == 1 || r->opcode == 2) {
		if (w->role_id) {
			tp_wire_error(c, w->id, TP_XDG_ALREADY_CONSTRUCTED, "xdg role already exists");
			return;
		}
		bool popup = r->opcode == 2;
		enum tp_wire_surface_role kind = popup ? TP_SURFACE_XDG_POPUP : TP_SURFACE_XDG_TOPLEVEL;
		if (w->surface->role_kind && w->surface->role_kind != kind) {
			tp_wire_error(c, w->base->id, TP_XDG_ROLE, "surface has another role");
			return;
		}
		struct tp_wire_window *parent = NULL;
		if (popup) {
			if (!tp_wire_popup_rules(w, a[2].o))
				return;
			parent = tp_wire_resource_data(c, a[1].o, &xdg_surface_handlers);
			if (a[1].o && (!parent || parent == w || !parent->role_id)) {
				tp_wire_error(c, w->base->id, TP_XDG_POPUP_PARENT, "invalid popup parent");
				return;
			}
		}
		if (!tp_wire_bind_child(c, a[0].n, popup ? &tp_wire_popup_handlers :
				&tp_wire_toplevel_handlers, w))
			return;
		w->state.role = popup ? TP_WIRE_POPUP : TP_WIRE_TOPLEVEL;
		w->surface->role_kind = kind;
		w->role_id = a[0].n;
		if (popup)
			w->popup_order = ++shell(w)->popup_order;
		tp_wire_shell_parent(w, parent);
		if (parent && parent->dismissed)
			tp_wire_popup_dismiss(w);
		else if (popup)
			tp_wire_popup_layer_bounds(w);
		return;
	}
	if (!w->role_id) {
		tp_wire_error(c, w->id, TP_XDG_NOT_CONSTRUCTED, "xdg surface has no role");
		return;
	}
	if (w->dismissed)
		return;
	if (r->opcode == 3) {
		if (a[2].i <= 0 || a[3].i <= 0) {
			tp_wire_error(c, w->id, TP_XDG_SIZE, "invalid window geometry");
			return;
		}
		w->pending_geometry = (struct tp_wire_shell_box){a[0].i, a[1].i, a[2].i, a[3].i};
		w->geometry_dirty = true;
	} else {
		ack_configure(w, a[0].u);
	}
}

static const struct tp_wire_handlers xdg_surface_handlers = {
	.request = xdg_surface_request, .destroy = xdg_surface_destroy,
};

static void base_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_xdg_base *base = data;
	const union tam_wire_arg *a = r->args;
	if (r->opcode == 0) {
		if (base->windows)
			tp_wire_error(c, base->id, TP_XDG_DEFUNCT, "xdg surfaces still exist");
		else
			tp_wire_resource_destroy(c, base->id);
	} else if (r->opcode == 1) {
		struct tp_wire_positioner *p = calloc(1, sizeof(*p));
		if (!p)
			tp_wire_nomem(c);
		else if (!tp_wire_bind_child(c, a[0].n, &tp_wire_positioner_handlers, p))
			free(p);
	} else if (r->opcode == 2) {
		struct tp_wire_surface *s = tp_wire_surface_get(c, a[1].o);
		if (!s || s->window || (s->role_kind &&
			s->role_kind != TP_SURFACE_XDG_TOPLEVEL && s->role_kind != TP_SURFACE_XDG_POPUP)) {
			tp_wire_error(c, base->id, TP_XDG_ROLE, "surface already has a role");
			return;
		}
		if (s->pending.state.buffer || s->current.state.buffer) {
			tp_wire_error(c, base->id, TP_XDG_SURFACE_STATE, "surface already has a buffer");
			return;
		}
		struct tp_wire_window *w = calloc(1, sizeof(*w));
		if (!w) {
			tp_wire_nomem(c);
			return;
		}
		if (!tp_wire_bind_child(c, a[0].n, &xdg_surface_handlers, w)) {
			free(w);
			return;
		}
		w->base = base;
		w->surface = s;
		w->id = a[0].n;
		w->version = r->object->version;
		w->configures = w->inline_queue;
		w->capacity = sizeof(w->inline_queue) / sizeof(w->inline_queue[0]);
		w->base_prev = &base->windows;
		w->base_next = base->windows;
		if (w->base_next)
			w->base_next->base_prev = &w->base_next;
		base->windows = s->window = w;
	} else if (base->ping && a[0].u == base->ping) {
		struct tp_wire_window *w = base->ping_window;
		base->ping = 0;
		base->ping_window = NULL;
		const struct tp_wire_shell_options *ops = &c->display->shell->options;
		if (w && ops->pong)
			ops->pong(w, ops->data);
	}
}

static const struct tp_wire_handlers base_handlers = {.request = base_request, .destroy = free};

static void bind_shell(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	if (data != &base_handlers) {
		tp_wire_bind_child(c, id, data, NULL);
		return;
	}
	struct tp_wire_xdg_base *base = calloc(1, sizeof(*base));
	if (!base)
		tp_wire_nomem(c);
	else if (!tp_wire_bind_child(c, id, &base_handlers, base))
		free(base);
	else {
		base->client = c;
		base->id = id;
	}
}

bool tp_wire_shell_enable(struct tp_wire_display *d, const struct tp_wire_shell_options *ops) {
	if (!d || d->shell || !d->surface_server || d->clients || d->socket.fd >= 0)
		return false;
	struct tp_wire_shell *s = calloc(1, sizeof(*s));
	if (!s)
		return false;
	s->display = d;
	s->tail = &s->queued;
	if (ops)
		s->options = *ops;
	uint32_t globals[] = {
		tp_wire_global_add(d, &tam_wire_xdg_wm_base_interface, 7, bind_shell,
			(void *)&base_handlers, NULL),
		tp_wire_global_add(d, &tam_wire_zxdg_decoration_manager_v1_interface, 2, bind_shell,
			(void *)&tp_wire_decoration_manager_handlers, NULL),
		tp_wire_global_add(d, &tam_wire_xdg_activation_v1_interface, 1, bind_shell,
			(void *)&tp_wire_activation_handlers, NULL),
	};
	if (globals[0] && globals[1] && globals[2]) {
		d->shell = s;
		return true;
	}
	for (unsigned i = 0; i < 3; ++i)
		if (globals[i])
			tp_wire_global_remove(d, globals[i]);
	free(s);
	return false;
}

void tp_wire_shell_finish(struct tp_wire_display *d) {
	if (!d->shell)
		return;
	tam_loop_defer_cancel(d->loop, dispatch_configures, d->shell);
	for (unsigned i = 0; i < TP_ACTIVATION_LIMIT; ++i)
		free(d->shell->grants[i].app_id);
	free(d->shell);
}
