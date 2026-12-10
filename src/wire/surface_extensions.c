/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "surface_state.h"
#include <stdlib.h>
#include <tam_wire_protocol.h>

struct tp_wire_presentation {
	struct tp_wire_callback *resources;
};

static void viewport_destroy(void *data) {
	struct tp_wire_extension *viewport = data;
	if (viewport->surface) {
		struct tp_wire_surface *s = viewport->surface;
		s->viewport = NULL;
		s->pending.state.has_source = false;
		s->pending.has_destination = false;
		s->pending.viewport_id = 0;
	}
	free(viewport);
}

static void viewport_request(struct tp_wire_client *client,
							 struct tam_wire_closure *r, void *data) {
	struct tp_wire_extension *viewport = data;
	if (!r->opcode) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	if (!viewport->surface) {
		tp_wire_error(client, r->object_id, 3, "viewport has no surface");
		return;
	}
	const union tam_wire_arg *a = r->args;
	struct tp_wire_update *u = &viewport->surface->pending;
	if (r->opcode == 1) { /* set_source */
		bool unset = a[0].f == -256 && a[1].f == -256 &&
			a[2].f == -256 && a[3].f == -256;
		if (!unset && (a[0].f < 0 || a[1].f < 0 || a[2].f <= 0 || a[3].f <= 0)) {
			tp_wire_error(client, r->object_id, 0, "invalid viewport source");
			return;
		}
		u->state.has_source = !unset;
		for (size_t i = 0; i < 4; i++)
			u->state.source[i] = tam_wire_fixed_to_double(a[i].f);
	} else { /* set_destination */
		bool unset = a[0].i == -1 && a[1].i == -1;
		if (!unset && (a[0].i <= 0 || a[1].i <= 0)) {
			tp_wire_error(client, r->object_id, 0, "invalid viewport destination");
			return;
		}
		u->has_destination = !unset;
		u->destination[0] = a[0].i;
		u->destination[1] = a[1].i;
	}
}

static void fractional_destroy(void *data) {
	struct tp_wire_extension *fractional = data;
	if (fractional->surface)
		fractional->surface->fractional = NULL;
	free(fractional);
}

static const struct tp_wire_handlers viewport_handlers = {
	.request = viewport_request, .destroy = viewport_destroy,
};
static const struct tp_wire_handlers fractional_scale_handlers = {
	.request = tp_wire_destroy_request, .destroy = fractional_destroy,
};

static void get_extension(struct tp_wire_client *client, struct tam_wire_closure *r,
						  bool fractional) {
	if (!r->opcode) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	struct tp_wire_surface *s = tp_wire_surface_get(client, r->args[1].o);
	if (!s) {
		tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT,
					  "expected a native surface");
		return;
	}
	struct tp_wire_extension **slot = fractional ? &s->fractional : &s->viewport;
	if (*slot) {
		tp_wire_error(client, r->object_id, 0, "surface already has this extension");
		return;
	}
	struct tp_wire_extension *extension = calloc(1, sizeof(*extension));
	if (!extension) {
		tp_wire_nomem(client);
		return;
	}
	uint32_t id = r->args[0].n;
	if (!tp_wire_bind_child(client, id,
		fractional ? &fractional_scale_handlers : &viewport_handlers, extension)) {
		free(extension);
		return;
	}
	*extension = (struct tp_wire_extension){ .surface = s, .client = client, .id = id };
	*slot = extension;
	if (fractional && s->preferred_fractional) {
		union tam_wire_arg arg = { .u = s->preferred_fractional };
		tp_wire_event(client, id, 0, &arg, 1);
	}
	if (!fractional)
		s->pending.viewport_id = id;
}

static void viewporter_request(struct tp_wire_client *c, struct tam_wire_closure *r,
							   void *data) {
	get_extension(c, r, false);
}

static void fractional_request(struct tp_wire_client *c, struct tam_wire_closure *r,
							   void *data) {
	get_extension(c, r, true);
}

const struct tp_wire_handlers tp_wire_viewporter_handlers = { .request = viewporter_request };
const struct tp_wire_handlers tp_wire_fractional_handlers = { .request = fractional_request };

void tp_wire_surface_preferred(struct tp_wire_surface *s, int32_t scale,
							   uint32_t transform, uint32_t fractional) {
	if (scale > 0 && (uint32_t)scale != s->preferred_scale) {
		s->preferred_scale = scale;
		union tam_wire_arg arg = { .i = scale };
		if (s->version >= 6)
			tp_wire_event(s->client, s->id, 2, &arg, 1);
	}
	if (transform <= 7 && transform != s->preferred_transform) {
		s->preferred_transform = transform;
		union tam_wire_arg arg = { .u = transform };
		if (s->version >= 6)
			tp_wire_event(s->client, s->id, 3, &arg, 1);
	}
	if (fractional && fractional != s->preferred_fractional) {
		s->preferred_fractional = fractional;
		union tam_wire_arg arg = { .u = fractional };
		if (s->fractional)
			tp_wire_event(s->client, s->fractional->id, 0, &arg, 1);
	}
}

void tp_wire_surface_extensions_finish(struct tp_wire_surface *s) {
	if (s->viewport)
		s->viewport->surface = NULL;
	if (s->fractional)
		s->fractional->surface = NULL;
}

static void feedback_destroy(void *data) {
	struct tp_wire_callback *cb = data;
	if (cb->next)
		cb->next->prev = cb->prev;
	*cb->prev = cb->next;
	free(cb);
}

static const struct tp_wire_handlers feedback_handlers = { .destroy = feedback_destroy };

static void presentation_request(struct tp_wire_client *client,
								 struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	struct tp_wire_surface *s = tp_wire_surface_get(client, r->args[0].o);
	if (!s) {
		tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT,
					  "expected a native surface");
		return;
	}
	if (!s->pending.feedback)
		s->pending.feedback = calloc(1, sizeof(*s->pending.feedback));
	struct tp_wire_callback *cb = calloc(1, sizeof(*cb));
	if (!s->pending.feedback || !cb) {
		free(cb);
		tp_wire_nomem(client);
		return;
	}
	uint32_t id = r->args[1].n;
	if (!tp_wire_bind_child(client, id, &feedback_handlers, cb)) {
		free(cb);
		return;
	}
	struct tp_wire_callback **at = &s->pending.feedback->resources;
	*cb = (struct tp_wire_callback){ .id = id, .client = client, .prev = at, .next = *at };
	if (*at)
		(*at)->prev = &cb->next;
	*at = cb;
}

const struct tp_wire_handlers tp_wire_presentation_handlers = { .request = presentation_request };

struct tp_wire_presentation *tp_wire_surface_sample(struct tp_wire_surface *s) {
	struct tp_wire_presentation *p = s->current.feedback;
	s->current.feedback = NULL;
	return p;
}

void tp_wire_presentation_finish(struct tp_wire_presentation *p,
	const struct tp_wire_presented *result, const uint32_t *outputs, size_t count) {
	if (!p)
		return;
	while (p->resources) {
		struct tp_wire_callback *cb = p->resources;
		struct tp_wire_client *c = cb->client;
		if (result) {
			for (size_t i = 0; i < count; i++) {
				const struct tam_wire_object *output = tam_wire_object_get(c->wire, outputs[i]);
				if (output && output->iface == &tam_wire_output_interface) {
					union tam_wire_arg arg = { .o = outputs[i] };
					tp_wire_event(c, cb->id, 0, &arg, 1);
				}
			}
			const struct tam_wire_object *object = tam_wire_object_get(c->wire, cb->id);
			uint64_t sec = (uint64_t)result->timestamp.tv_sec;
			uint64_t seq = result->sequence;
			uint32_t refresh = result->variable_refresh && object->version < 2 ?
				0 : result->refresh_ns;
			union tam_wire_arg args[] = {
				{ .u = sec >> 32 }, { .u = sec }, { .u = result->timestamp.tv_nsec },
				{ .u = refresh }, { .u = seq >> 32 }, { .u = seq }, { .u = result->flags },
			};
			tp_wire_event(c, cb->id, 1, args, 7);
		} else
			tp_wire_event(c, cb->id, 2, NULL, 0);
		tp_wire_resource_destroy(c, cb->id);
	}
	free(p);
}
