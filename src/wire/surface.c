/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ime_internal.h"
#include "lock_idle_internal.h"
#include "layer_internal.h"
#include "data_internal.h"
#include "tam-pane/wire/linux-dmabuf-v1.h"
#include "tam-pane/wire/presentation-time.h"
#include <stdlib.h>
#include <tam_time.h>
#include <tam_wire_fractional_protocol.h>
#include <tam_wire_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <unistd.h>

struct tp_wire_subsurface {
	struct tp_wire_surface *child, *parent;
	struct tp_wire_subsurface *next, *pending_next;
	size_t refs;
	int32_t x, y, pending_x, pending_y;
	bool above, pending_above, sync, added;
};

struct tp_wire_dependency {
	struct tp_wire_dependency *next;
	struct tp_wire_subsurface *role;
	struct tp_wire_update *through;
	int32_t x, y;
	bool above;
};

static const struct tp_wire_handlers surface_handlers, region_handlers;

bool tp_wire_bind_child(struct tp_wire_client *client, uint32_t id,
						const struct tp_wire_handlers *handlers, void *data) {
	if (tp_wire_resource_set(client, id, handlers, data))
		return true;
	tp_wire_nomem(client);
	return false;
}

struct tp_wire_surface *tp_wire_surface_get(struct tp_wire_client *client,
										   uint32_t id) {
	return tp_wire_resource_data(client, id, &surface_handlers);
}

static void update_init(struct tp_wire_update *u) {
	tp_region_init(&u->damage);
	tp_region_init(&u->buffer_damage);
	tp_region_init(&u->input);
	tp_region_init(&u->opaque);
	u->state.scale = 1;
}

static void role_unref(struct tp_wire_subsurface *role) {
	if (!--role->refs)
		free(role);
}

static void update_finish(struct tp_wire_update *u, bool pending) {
	if (u->dirty & TP_ATTACH) {
		if (pending)
			tp_wire_buffer_unref(u->state.buffer);
		else
			tp_wire_buffer_unlock(u->state.buffer);
	}
	tp_region_fini(&u->damage);
	tp_region_fini(&u->buffer_damage);
	tp_region_fini(&u->input);
	tp_region_fini(&u->opaque);
	tp_wire_frames_finish(&u->frames, false, 0);
	tp_wire_presentation_finish(u->feedback, NULL, NULL);
	if (u->claim)
		u->claim->through = NULL;
	while (u->children) {
		struct tp_wire_dependency *d = u->children;
		u->children = d->next;
		if (d->through)
			d->through->claim = NULL;
		role_unref(d->role);
		free(d);
	}
}

static void frames_append(struct tp_wire_callback **dest,
						  struct tp_wire_callback **src) {
	if (!*src)
		return;
	while (*dest)
		dest = &(*dest)->next;
	*dest = *src;
	(*dest)->prev = dest;
	*src = NULL;
}

/* Clients, Chromium among them, send pointer images whose size does not divide
 * by their scale (B55). An error would end the whole client, so round the size
 * down instead, as wlroots does. The image may come before set_cursor gives
 * the surface its role. */
static bool may_have_odd_size(const struct tp_wire_surface *s) {
	return s->role_kind == TP_SURFACE_CURSOR ||
		(s->role_kind == TP_SURFACE_NO_ROLE && !s->window);
}

static bool validate(struct tp_wire_surface *s) {
	struct tp_wire_update *u = &s->pending;
	struct tp_wire_buffer *b = u->state.buffer;
	int32_t scale = u->state.scale;
	int32_t width = b ? b->width : 0, height = b ? b->height : 0;
	if (u->state.transform & 1) {
		int32_t tmp = width;
		width = height;
		height = tmp;
	}
	if ((width % scale || height % scale) && !may_have_odd_size(s)) {
		tp_wire_error(s->client, s->id, 2, "buffer extent is not divisible by scale");
		return false;
	}
	width /= scale;
	height /= scale;
	if (u->state.has_source) {
		const double *src = u->state.source;
		if (!u->has_destination &&
			(src[2] != (int32_t)src[2] || src[3] != (int32_t)src[3])) {
			tp_wire_error(s->client, u->viewport_id, 1, "fractional source without destination");
			return false;
		}
		if (b && (src[0] + src[2] > width || src[1] + src[3] > height)) {
			tp_wire_error(s->client, u->viewport_id, 2, "viewport outside buffer");
			return false;
		}
		width = (int32_t)src[2];
		height = (int32_t)src[3];
	}
	if (u->has_destination) {
		width = u->destination[0];
		height = u->destination[1];
	}
	u->state.width = b ? width : 0;
	u->state.height = b ? height : 0;
	return true;
}

struct commit_batch {
	struct tp_wire_surface *first, *last;
};

static void apply_update(struct tp_wire_surface *s, struct tp_wire_update *u,
						 bool queued, struct commit_batch *batch);

static void drain(struct tp_wire_surface *s, struct tp_wire_update *through,
				  struct commit_batch *batch) {
	while (s->first) {
		struct tp_wire_update *u = s->first;
		bool done = u == through;
		s->first = u->next;
		if (!s->first)
			s->last = NULL;
		s->client->surface_updates--;
		apply_update(s, u, true, batch);
		update_finish(u, false);
		free(u);
		if (done)
			return;
	}
}

static void apply_update(struct tp_wire_surface *s, struct tp_wire_update *u,
						 bool queued, struct commit_batch *batch) {
	struct tp_wire_update *current = &s->current;
	struct tp_wire_buffer *old = current->state.buffer;
	uint64_t attachment = current->state.attachment;
	current->state = u->state;
	current->state.attachment = attachment + !!(u->dirty & TP_ATTACH);
	if (u->dirty & TP_ATTACH) {
		/* Allow the first layout and tiling configure to settle. Repainting
		 * an existing window must never renew its opening request. */
		if (!old && current->state.buffer)
			s->warp_until_ms = tam_monotonic_ms() + 2000;
		else if (!current->state.buffer)
			s->warp_until_ms = 0;
		if (current->committed_buffer)
			tp_wire_buffer_unlock(old);
		else
			tp_wire_buffer_unref(old);
		current->committed_buffer = u->state.buffer != NULL;
		current->dirty |= TP_ATTACH;
		u->dirty &= ~TP_ATTACH;
	}
	if (u->dirty & TP_INPUT) {
		tp_region_move(&current->input, &u->input);
		current->input_set = u->input_set;
	}
	if (u->dirty & TP_OPAQUE)
		tp_region_move(&current->opaque, &u->opaque);
	if (s->notify_pending) {
		if ((tp_region_not_empty(&u->damage) &&
			 !tp_region_union(&current->damage, &current->damage, &u->damage)) ||
			(tp_region_not_empty(&u->buffer_damage) &&
			 !tp_region_union(&current->buffer_damage,
									&current->buffer_damage, &u->buffer_damage)))
			tp_wire_nomem(s->client);
	} else {
		tp_region_move(&current->damage, &u->damage);
		tp_region_move(&current->buffer_damage, &u->buffer_damage);
	}
	current->state.damage = &current->damage;
	current->state.buffer_damage = &current->buffer_damage;
	current->state.opaque = &current->opaque;
	if (s->role_kind == TP_SURFACE_CURSOR || s->role_kind == TP_SURFACE_DRAG_ICON) {
		tp_region_clear(&current->input);
		current->input_set = true;
	}
	current->state.input = current->input_set ? &current->input : NULL;
	frames_append(&s->frames, &u->frames);
	tp_wire_presentation_finish(current->feedback, NULL, NULL);
	current->feedback = u->feedback;
	u->feedback = NULL;

	if (!s->notify_pending) {
		s->notify_pending = true;
		if (batch->last)
			batch->last->notify_next = s;
		else
			batch->first = s;
		batch->last = s;
	}
	struct tp_wire_subsurface **tail = &s->children;
	if (!queued) {
		for (struct tp_wire_subsurface *role = s->pending_children; role;
			 role = role->pending_next) {
			role->x = role->pending_x;
			role->y = role->pending_y;
			role->above = role->pending_above;
			role->added = true;
			*tail = role;
			tail = &role->next;
			struct tp_wire_update *target = role->child->last;
			if (target && !target->claim)
				drain(role->child, target, batch);
		}
	} else {
		for (struct tp_wire_dependency *d = u->children; d; d = d->next) {
			struct tp_wire_subsurface *role = d->role;
			if (role->parent != s)
				continue;
			role->x = d->x;
			role->y = d->y;
			role->above = d->above;
			role->added = true;
			*tail = role;
			tail = &role->next;
			if (d->through)
				drain(role->child, d->through, batch);
		}
	}
	*tail = NULL;
}

static void finish_notification(struct commit_batch *batch) {
	for (struct tp_wire_surface *s = batch->first; s;) {
		struct tp_wire_surface *next = s->notify_next;
		s->notify_next = NULL;
		s->notify_pending = false;
		struct tp_wire_surface_options *opts = &s->client->display->surface_server->options;
		if (s->role_kind == TP_SURFACE_CURSOR)
			tp_wire_seat_surface_committed(s);
		if (s->role_kind == TP_SURFACE_DRAG_ICON)
			tp_wire_data_icon_commit(s);
		tp_wire_shell_committed(s);
		if (s->layer)
			tp_wire_layer_committed(s);
		tp_wire_lock_surface_committed(s);
		tp_wire_ime_popup_committed(s);
		if (opts->committed && !s->client->fatal)
			opts->committed(s, opts->data);
		if (s->idle_inhibitors)
			tp_wire_idle_recheck(s->client->display);
		s = next;
	}
}

static bool synchronized(const struct tp_wire_surface *s) {
	for (const struct tp_wire_subsurface *r = s->role; r && r->parent;
		 r = r->parent->role)
		if (r->sync)
			return true;
	return false;
}

static bool snapshot_children(struct tp_wire_surface *s, struct tp_wire_update *u) {
	struct tp_wire_dependency **tail = &u->children;
	for (struct tp_wire_subsurface *r = s->pending_children; r; r = r->pending_next) {
		struct tp_wire_dependency *d = calloc(1, sizeof(*d));
		if (!d)
			return false;
		r->refs++;
		*d = (struct tp_wire_dependency){
			.role = r, .through = r->child->last, .x = r->pending_x,
			.y = r->pending_y, .above = r->pending_above,
		};
		if (d->through && d->through->claim)
			d->through = NULL;
		if (d->through)
			d->through->claim = d;
		*tail = d;
		tail = &d->next;
	}
	return true;
}

static void commit(struct tp_wire_surface *s) {
	struct tp_wire_update *pending = &s->pending;
	bool defer = synchronized(s);
	if (!validate(s) || (defer && !snapshot_children(s, pending))) {
		if (!s->client->fatal)
			tp_wire_nomem(s->client);
		return;
	}
	if ((s->window && !tp_wire_shell_precommit(s)) ||
		(s->layer && !tp_wire_layer_precommit(s)) || !tp_wire_lock_precommit(s))
		return;
	if (s->role)
		pending->state.dx = pending->state.dy = 0;
	if (pending->state.buffer)
		s->had_buffer = true;
	if (pending->dirty & TP_ATTACH) {
		tp_wire_buffer_lock(pending->state.buffer);
		tp_wire_buffer_unref(pending->state.buffer);
		pending->committed_buffer = true;
	}
	if (defer) {
		struct tp_wire_update *u = NULL;
		if (s->client->surface_updates < TP_SURFACE_LIMIT)
			u = malloc(sizeof(*u));
		if (!u) {
			tp_wire_nomem(s->client);
			return;
		}
		*u = *pending;
		if (u->frames)
			u->frames->prev = &u->frames;
		if (s->last)
			s->last->next = u;
		else
			s->first = u;
		s->last = u;
		s->client->surface_updates++;
		*pending = (struct tp_wire_update){
			.state = u->state, .has_destination = u->has_destination,
			.destination = { u->destination[0], u->destination[1] },
			.viewport_id = u->viewport_id,
		};
		update_init(pending);
		pending->state.scale = u->state.scale;
	} else {
		struct commit_batch batch = {0};
		apply_update(s, pending, false, &batch);
		update_finish(pending, false);
		pending->children = NULL;
		pending->committed_buffer = false;
		pending->dirty = 0;
		int32_t scale = pending->state.scale;
		update_init(pending);
		pending->state.scale = scale;
		finish_notification(&batch);
	}
	pending->state.dx = pending->state.dy = 0;
}

static bool add_rect(struct tp_region *region, const union tam_wire_arg *a,
					 bool subtract) {
	int32_t x = a[0].i, y = a[1].i;
	if (a[2].i <= 0 || a[3].i <= 0)
		return true;
	uint32_t width = (uint32_t)a[2].i, height = (uint32_t)a[3].i;
	if (!subtract)
		return tp_region_union_rect(region, region, x, y, width, height);
	struct tp_region rect;
	tp_region_init_rect(&rect, x, y, width, height);
	bool ok = tp_region_subtract(region, region, &rect);
	tp_region_fini(&rect);
	return ok;
}

static void region_request(struct tp_wire_client *client, struct tam_wire_closure *r,
						   void *data) {
	if (!r->opcode)
		tp_wire_resource_destroy(client, r->object_id);
	else if (!add_rect(data, r->args, r->opcode == 2))
		tp_wire_nomem(client);
}

static void region_destroy(void *data) {
	tp_region_fini(data);
	free(data);
}

static const struct tp_wire_handlers region_handlers = {
	.request = region_request, .destroy = region_destroy,
};

static void unlink_role(struct tp_wire_subsurface **link,
						struct tp_wire_subsurface *role, bool pending) {
	while (*link && *link != role)
		link = pending ? &(*link)->pending_next : &(*link)->next;
	if (*link)
		*link = pending ? role->pending_next : role->next;
}

static void drop_role(struct tp_wire_subsurface *role) {
	if (!role->parent)
		return;
	unlink_role(&role->parent->children, role, false);
	unlink_role(&role->parent->pending_children, role, true);
	bool was_added = role->added;
	role->parent = NULL;
	role->added = false;
	struct tp_wire_surface *child = role->child;
	struct tp_wire_surface_options *opts =
		&child->client->display->surface_server->options;
	if (was_added && opts->subsurface_detached)
		opts->subsurface_detached(child, opts->data);
}

static void forget_queue(struct tp_wire_surface *s) {
	while (s->first) {
		struct tp_wire_update *u = s->first;
		s->first = u->next;
		s->client->surface_updates--;
		update_finish(u, false);
		free(u);
	}
	s->last = NULL;
	s->pending.state.buffer = s->pending.dirty & TP_ATTACH ?
		s->pending.state.buffer : s->current.state.buffer;
}

static void surface_destroy(void *data) {
	struct tp_wire_surface *s = data;
	struct tp_wire_surface_options *opts = &s->client->display->surface_server->options;
	tp_wire_idle_surface_gone(s);
	tp_wire_lock_surface_gone(s);
	tp_wire_ime_popup_gone(s);
	tp_wire_shortcut_surface_gone(s);
	tp_wire_data_surface_gone(s, true);
	tp_wire_seat_surface_destroyed(s);
	tp_wire_shell_surface_destroyed(s);
	if (s->layer)
		tp_wire_resource_destroy(s->client, s->layer->id);
	tp_wire_surface_outputs_finish(s);
	if (s->role) {
		drop_role(s->role);
		s->role->child = NULL;
	}
	while (s->pending_children) {
		struct tp_wire_subsurface *child = s->pending_children;
		drop_role(child);
		forget_queue(child->child);
	}
	if (opts->destroyed)
		opts->destroyed(s, opts->data);
	forget_queue(s);
	update_finish(&s->pending, !s->pending.committed_buffer);
	update_finish(&s->current, !s->current.committed_buffer);
	tp_wire_frames_finish(&s->frames, false, 0);
	tp_wire_surface_extensions_finish(s);
	s->client->surface_count--;
	free(s);
}

static void callback_destroy(void *data) {
	struct tp_wire_callback *cb = data;
	if (cb->next)
		cb->next->prev = cb->prev;
	*cb->prev = cb->next;
	free(cb);
}
static const struct tp_wire_handlers callback_handlers = { .destroy = callback_destroy };

void tp_wire_frames_finish(struct tp_wire_callback **list, bool send, uint32_t ms) {
	while (*list) {
		struct tp_wire_callback *cb = *list;
		if (send) {
			union tam_wire_arg arg = { .u = ms };
			tp_wire_event(cb->client, cb->id, 0, &arg, 1);
		}
		tp_wire_resource_destroy(cb->client, cb->id);
	}
}

static void surface_request(struct tp_wire_client *client,
							struct tam_wire_closure *r, void *data) {
	struct tp_wire_surface *s = data;
	struct tp_wire_update *u = &s->pending;
	const union tam_wire_arg *a = r->args;
	switch (r->opcode) {
	case 0: /* destroy */
		if (s->role || s->layer || s->lock_surface || s->ime_popup)
			tp_wire_error(client, s->id, 4, "destroy the surface role first");
		else if (tp_wire_shell_surface_destroy_request(s))
			tp_wire_resource_destroy(client, s->id);
		break;
	case 1: { /* attach */
		if (s->version >= 5 && (a[1].i || a[2].i)) {
			tp_wire_error(client, s->id, 3, "use wl_surface.offset");
			return;
		}
		struct tp_wire_buffer *buffer = tp_wire_resource_data(client, a[0].o,
															 &tp_wire_buffer_handlers);
		if (a[0].o && !buffer) {
			tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT,
						  "attach requires a native buffer");
			return;
		}
		if (buffer && (!tp_wire_shell_attach(s) ||
			(s->layer && !tp_wire_layer_attach(s))))
			return;
		tp_wire_buffer_ref(buffer);
		if (u->dirty & TP_ATTACH)
			tp_wire_buffer_unref(u->state.buffer);
		u->state.buffer = buffer;
		u->dirty |= TP_ATTACH;
		if (s->version < 5) {
			u->state.dx = a[1].i;
			u->state.dy = a[2].i;
		}
		break;
	}
	case 2: /* damage */
	case 9: /* damage_buffer */
		if (!add_rect(r->opcode == 2 ? &u->damage : &u->buffer_damage, a, false))
			tp_wire_nomem(client);
		break;
	case 3: { /* frame */
		struct tp_wire_callback *cb = calloc(1, sizeof(*cb));
		if (!cb) {
			tp_wire_nomem(client);
			return;
		}
		if (!tp_wire_bind_child(client, a[0].n, &callback_handlers, cb)) {
			free(cb);
			return;
		}
		struct tp_wire_callback **tail = &u->frames;
		while (*tail)
			tail = &(*tail)->next;
		*cb = (struct tp_wire_callback){ .client = client, .id = a[0].n, .prev = tail };
		*tail = cb;
		break;
	}
	case 4: /* opaque */
	case 5: { /* input */
		struct tp_region *region = tp_wire_resource_data(client, a[0].o, &region_handlers);
		struct tp_region *dest = r->opcode == 4 ? &u->opaque : &u->input;
		if (region) {
			if (!tp_region_copy(dest, region))
				tp_wire_nomem(client);
		} else
			tp_region_clear(dest);
		u->dirty |= r->opcode == 4 ? TP_OPAQUE : TP_INPUT;
		if (r->opcode == 5)
			u->input_set = region != NULL;
		break;
	}
	case 6:
		commit(s);
		break;
	case 7:
		if (a[0].i < 0 || a[0].i > 7)
			tp_wire_error(client, s->id, 1, "invalid buffer transform");
		else
			u->state.transform = a[0].i;
		break;
	case 8:
		if (a[0].i < 1)
			tp_wire_error(client, s->id, 0, "invalid buffer scale");
		else
			u->state.scale = a[0].i;
		break;
	case 10:
		u->state.dx = a[0].i;
		u->state.dy = a[1].i;
		break;
	}
}

static const struct tp_wire_handlers surface_handlers = {
	.request = surface_request, .destroy = surface_destroy,
};

static void compositor_request(struct tp_wire_client *client,
							   struct tam_wire_closure *r, void *data) {
	uint32_t id = r->args[0].n;
	if (r->opcode == 1) {
		struct tp_region *region = malloc(sizeof(*region));
		if (!region) {
			tp_wire_nomem(client);
			return;
		}
		tp_region_init(region);
		if (!tp_wire_bind_child(client, id, &region_handlers, region))
			region_destroy(region);
		return;
	}
	struct tp_wire_surface *s = NULL;
	if (client->surface_count < TP_SURFACE_LIMIT)
		s = calloc(1, sizeof(*s));
	if (!s) {
		tp_wire_nomem(client);
		return;
	}
	s->client = client;
	s->id = id;
	s->identity = ++client->display->surface_identity;
	s->version = r->object->version;
	s->preferred_scale = 1;
	if (!tp_wire_bind_child(client, id, &surface_handlers, s)) {
		free(s);
		return;
	}
	client->surface_count++;
	update_init(&s->pending);
	update_init(&s->current);
	struct tp_wire_surface_options *opts = &client->display->surface_server->options;
	if (opts->created)
		opts->created(s, opts->data);
}

static const struct tp_wire_handlers compositor_handlers = { .request = compositor_request };

static void subsurface_destroy(void *data) {
	struct tp_wire_subsurface *role = data;
	drop_role(role);
	if (role->child) {
		struct tp_wire_surface *s = role->child;
		s->role = NULL;
		forget_queue(s);
	}
	role_unref(role);
}

static void drain_desynchronized(struct tp_wire_surface *s,
								 struct commit_batch *batch) {
	if (synchronized(s))
		return;
	/* Deferred parents are synchronized updates. With no waiting
	 * desynchronized transaction, this subtree can now apply on its own.
	 * Finishing each update severs any dependency from a cached parent. */
	drain(s, NULL, batch);
	for (struct tp_wire_subsurface *r = s->pending_children; r; r = r->pending_next)
		drain_desynchronized(r->child, batch);
}

static void subsurface_request(struct tp_wire_client *client,
							   struct tam_wire_closure *r, void *data) {
	struct tp_wire_subsurface *role = data;
	if (r->opcode == 0) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	if (!role->parent)
		return;
	switch (r->opcode) {
	case 1:
		role->pending_x = r->args[0].i;
		role->pending_y = r->args[1].i;
		break;
	case 2:
	case 3: {
		struct tp_wire_surface *anchor = tp_wire_surface_get(client, r->args[0].o);
		struct tp_wire_surface *parent = role->parent;
		if (!anchor || anchor == role->child || (anchor != parent &&
			(!anchor->role || anchor->role->parent != parent))) {
			tp_wire_error(client, r->object_id, 0, "stacking target must be parent or sibling");
			return;
		}
		unlink_role(&parent->pending_children, role, true);
		struct tp_wire_subsurface **at = &parent->pending_children;
		if (anchor == parent) {
			while (*at && !(*at)->pending_above)
				at = &(*at)->pending_next;
			role->pending_above = r->opcode == 2;
		} else {
			while (*at != anchor->role)
				at = &(*at)->pending_next;
			if (r->opcode == 2)
				at = &(*at)->pending_next;
			role->pending_above = anchor->role->pending_above;
		}
		role->pending_next = *at;
		*at = role;
		break;
	}
	case 4:
		role->sync = true;
		break;
	case 5: {
		role->sync = false;
		struct commit_batch batch = {0};
		drain_desynchronized(role->child, &batch);
		finish_notification(&batch);
		break;
	}
	}
}

static const struct tp_wire_handlers subsurface_handlers = {
	.request = subsurface_request, .destroy = subsurface_destroy,
};

static void subcompositor_request(struct tp_wire_client *client,
								  struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	struct tp_wire_surface *child = tp_wire_surface_get(client, r->args[1].o);
	struct tp_wire_surface *parent = tp_wire_surface_get(client, r->args[2].o);
	bool allowed = child && parent && !child->role &&
		(child->role_kind == TP_SURFACE_NO_ROLE ||
		 child->role_kind == TP_SURFACE_SUBSURFACE) && !child->window;
	for (struct tp_wire_surface *p = parent; allowed && p;
		 p = p->role ? p->role->parent : NULL)
		allowed = p != child;
	if (!allowed) {
		tp_wire_error(client, r->object_id, 0, "invalid subsurface parent or role");
		return;
	}
	struct tp_wire_subsurface *role = calloc(1, sizeof(*role));
	if (!role) {
		tp_wire_nomem(client);
		return;
	}
	if (!tp_wire_bind_child(client, r->args[0].n, &subsurface_handlers, role)) {
		free(role);
		return;
	}
	*role = (struct tp_wire_subsurface){
		.child = child, .parent = parent, .refs = 1, .sync = true, .pending_above = true,
	};
	struct tp_wire_subsurface **tail = &parent->pending_children;
	while (*tail)
		tail = &(*tail)->pending_next;
	*tail = role;
	child->role = role;
	child->role_kind = TP_SURFACE_SUBSURFACE;
}

static const struct tp_wire_handlers subcompositor_handlers = { .request = subcompositor_request };

static void bind(struct tp_wire_client *client, uint32_t id,
				 uint32_t version, void *data) {
	if (tp_wire_bind_child(client, id, data, NULL) &&
		data == &tp_wire_presentation_handlers) {
		union tam_wire_arg clock = { .u = CLOCK_MONOTONIC };
		tp_wire_event(client, id, 0, &clock, 1);
	}
}

bool tp_wire_surface_enable(struct tp_wire_display *display,
							const struct tp_wire_surface_options *options) {
	if (!display || display->surface_server || display->clients || display->socket.fd >= 0)
		return false;
	size_t formats = options ? options->format_count : 0;
	if (formats > 4096 || (formats && !options->formats))
		return false;
	struct tp_wire_surface_server *server =
		calloc(1, sizeof(*server) + formats * sizeof(server->formats[0]));
	if (!server)
		return false;
	if (options)
		server->options = *options;
	server->options.formats = NULL;
	server->format_fd = -1;
	display->surface_server = server;
	uint32_t globals[7] = {0};
	globals[0] = tp_wire_global_add(display, &tam_wire_compositor_interface,
									6, bind, (void *)&compositor_handlers, NULL);
	globals[1] = tp_wire_global_add(display, &tam_wire_subcompositor_interface,
									1, bind, (void *)&subcompositor_handlers, NULL);
	globals[2] = tp_wire_shm_global(display);
	globals[3] = tp_wire_global_add(display, &tam_wire_wp_viewporter_interface,
									1, bind, (void *)&tp_wire_viewporter_handlers, NULL);
	globals[4] = tp_wire_global_add(display, &tam_wire_wp_fractional_scale_manager_v1_interface,
									1, bind, (void *)&tp_wire_fractional_handlers, NULL);
	globals[5] = tp_wire_global_add(display, &tam_wire_wp_presentation_interface,
									2, bind, (void *)&tp_wire_presentation_handlers, NULL);
	bool dmabuf = formats && options->device && options->importable;
	if (dmabuf && tp_wire_dmabuf_prepare(server, options->formats, formats))
		globals[6] = tp_wire_dmabuf_global(display);
	for (size_t i = 0; i < (dmabuf ? 7u : 6u); i++) {
		if (!globals[i]) {
			for (size_t j = 0; j < 7; j++)
				if (globals[j])
					tp_wire_global_remove(display, globals[j]);
			tp_wire_surface_server_finish(display);
			return false;
		}
	}
	return true;
}

void tp_wire_surface_server_finish(struct tp_wire_display *display) {
	struct tp_wire_surface_server *server = display->surface_server;
	if (!server)
		return;
	if (server->format_fd >= 0)
		close(server->format_fd);
	free(server);
	display->surface_server = NULL;
}

const struct tp_wire_surface_state *tp_wire_surface_current(const struct tp_wire_surface *s) {
	return &s->current.state;
}

void tp_wire_buffer_size(const struct tp_wire_buffer *buffer, int32_t *width,
	int32_t *height) {
	*width = buffer->width;
	*height = buffer->height;
}

static void release_shm(struct tp_wire_surface *s, struct tp_wire_buffer *buffer) {
	tp_wire_buffer_ref(buffer);
	s->current.committed_buffer = false;
	tp_wire_buffer_unlock(buffer);
}

bool tp_wire_surface_snapshot_shm(struct tp_wire_surface *s, void *pixels, size_t size,
	uint32_t *format, struct tp_box32 *damage) {
	struct tp_wire_buffer *buffer = s->current.state.buffer;
	if (!s->current.committed_buffer || !buffer)
		return false;
	if (*format != buffer->format)
		*damage = (struct tp_box32){0};
	if (!tp_wire_shm_snapshot(buffer, pixels, size, damage))
		return false;
	*format = buffer->format;
	release_shm(s, buffer);
	return true;
}

bool tp_wire_surface_consume_shm(struct tp_wire_surface *s,
	bool (*visit)(const void *, uint32_t, size_t, void *), void *data) {
	struct tp_wire_buffer *buffer = s->current.state.buffer;
	if (!s->current.committed_buffer || !tp_wire_buffer_read_shm(buffer, visit, data))
		return false;
	release_shm(s, buffer);
	return true;
}

void tp_wire_surface_set_data(struct tp_wire_surface *s, void *data) {
	s->host_data = data;
}

void *tp_wire_surface_data(const struct tp_wire_surface *s) {
	return s ? s->host_data : NULL;
}

struct tp_wire_surface *tp_wire_surface_parent(const struct tp_wire_surface *s) {
	return s->role && s->role->added ? s->role->parent : NULL;
}

void tp_wire_surface_for_each_child(struct tp_wire_surface *s,
	void (*visit)(struct tp_wire_surface *, int32_t, int32_t, bool, void *), void *data) {
	for (struct tp_wire_subsurface *r = s->children; r; r = r->next)
		visit(r->child, r->x, r->y, r->above, data);
}

bool tp_wire_surface_has_frame(const struct tp_wire_surface *s) {
	return s->frames != NULL;
}

void tp_wire_surface_frame_done(struct tp_wire_surface *s, uint32_t msec) {
	tp_wire_frames_finish(&s->frames, true, msec);
}

void tp_wire_shell_discard_buffer(struct tp_wire_surface *s) {
	if (s->current.committed_buffer)
		tp_wire_buffer_unlock(s->current.state.buffer);
	else
		tp_wire_buffer_unref(s->current.state.buffer);
	s->current.committed_buffer = false;
	s->current.state.buffer = NULL;
	s->current.state.width = s->current.state.height = 0;
	if (s->pending.dirty & TP_ATTACH) {
		tp_wire_buffer_unref(s->pending.state.buffer);
		s->pending.dirty &= ~TP_ATTACH;
	}
	s->pending.state.buffer = NULL;
	tp_wire_presentation_finish(s->current.feedback, NULL, NULL);
	s->current.feedback = NULL;
}
