/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "output_control_internal.h"
#include "layer_internal.h"
#include "tam-pane/wire/wlr-output-management-unstable-v1.h"

#include <stdlib.h>
#include <string.h>

struct tp_wire_output_manager {
	struct tp_wire_output_manager *next, **prev;
	struct tp_wire_output_control *control;
	struct tp_wire_client *client;
	uint32_t id, version;
};

struct mode_binding {
	struct tp_wire_head_binding *head;
	struct tp_wire_output_mode mode;
	uint32_t id;
	size_t slot;
};

struct tp_wire_head_binding {
	struct tp_wire_head_binding *next, **prev;
	struct tp_wire_control_head *head;
	struct tp_wire_output_manager *manager;
	struct tp_wire_client *client;
	uint32_t id, version;
	struct mode_binding *modes[TP_WIRE_OUTPUT_MAX_MODES + 1];
	size_t mode_count;
};

struct configuration {
	struct tp_wire_output_control *control;
	struct tp_wire_client *client;
	struct tp_wire_output_config *states;
	struct configuration_head *children;
	uint8_t *fields;
	size_t count, seen;
	uint32_t serial;
	bool used;
};

struct configuration_head {
	struct configuration_head *next, **prev;
	struct configuration *config;
	uint32_t id;
	size_t index;
};

enum field {
	HEAD_ENABLED = 1, HEAD_MODE = 2, HEAD_POSITION = 4, HEAD_TRANSFORM = 8,
	HEAD_SCALE = 16, HEAD_ADAPTIVE = 32, HEAD_ALL = 63, HEAD_SEEN = 64,
};

static bool mode_equal(const struct tp_wire_output_mode *a,
	const struct tp_wire_output_mode *b) {
	return a->key == b->key && a->width == b->width &&
		a->height == b->height && a->refresh_mhz == b->refresh_mhz &&
		a->preferred == b->preferred;
}

static bool valid_mode(const struct tp_wire_output_mode *mode) {
	return mode->width > 0 && mode->height > 0 && mode->refresh_mhz >= 0;
}

static unsigned differences(const struct tp_wire_output_config *a,
	const struct tp_wire_output_config *b) {
	return (a->enabled != b->enabled ? HEAD_ENABLED : 0) |
		(!mode_equal(&a->mode, &b->mode) ? HEAD_MODE : 0) |
		(a->x != b->x || a->y != b->y ? HEAD_POSITION : 0) |
		(a->transform != b->transform ? HEAD_TRANSFORM : 0) |
		(a->scale != b->scale ? HEAD_SCALE : 0) |
		(a->adaptive_sync != b->adaptive_sync ? HEAD_ADAPTIVE : 0);
}

static void manager_done(struct tp_wire_output_manager *m) {
	tp_wire_event(m->client, m->id, 1,
		&(union tam_wire_arg){.u = m->control->serial}, 1);
}

static void publish_done(struct tp_wire_output_control *c) {
	c->serial = ++c->display->serial;
	for (struct tp_wire_output_manager *m = c->managers; m; m = m->next)
		manager_done(m);
}

static void head_maybe_free(struct tp_wire_head_binding *b) {
	if (!b->id && b->mode_count == 0) {
		if (b->prev) {
			*b->prev = b->next;
			if (b->next)
				b->next->prev = b->prev;
		}
		free(b);
	}
}

static void mode_detach(struct mode_binding *mode) {
	struct tp_wire_head_binding *b = mode->head;
	if (!b)
		return;
	b->modes[mode->slot] = NULL;
	--b->mode_count;
	mode->head = NULL;
	head_maybe_free(b);
}

static void mode_destroy(void *data) {
	struct mode_binding *mode = data;
	mode_detach(mode);
	free(mode);
}

static void head_destroy(void *data) {
	struct tp_wire_head_binding *b = data;
	b->id = 0;
	head_maybe_free(b);
}

static const struct tp_wire_handlers head_handlers = {
	.request = tp_wire_destroy_request, .destroy = head_destroy,
};
static const struct tp_wire_handlers mode_handlers = {
	.request = tp_wire_destroy_request, .destroy = mode_destroy,
};

/* Server-created children must have their parent's negotiated version. */
static uint32_t new_resource(struct tp_wire_client *client,
	const struct tam_wire_interface *iface, uint32_t version,
	const struct tp_wire_handlers *handlers, void *data) {
	uint32_t id = tam_wire_object_new(client->wire, iface, version, NULL, NULL);
	if (!id) {
		tp_wire_nomem(client);
		return 0;
	}
	return tp_wire_bind_child(client, id, handlers, data) ? id : 0;
}

static void head_event(struct tp_wire_head_binding *b, uint16_t op,
	const union tam_wire_arg *args, size_t count) {
	tp_wire_event(b->client, b->id, op, args, count);
}

static void mode_send(struct tp_wire_head_binding *b, size_t slot,
	const struct tp_wire_output_mode *state) {
	struct mode_binding *mode = calloc(1, sizeof(*mode));
	if (!mode) {
		tp_wire_nomem(b->client);
		return;
	}
	uint32_t id = new_resource(b->client, &tam_wire_zwlr_output_mode_v1_interface,
		b->version, &mode_handlers, mode);
	if (!id) {
		free(mode);
		return;
	}
	*mode = (struct mode_binding){.head = b, .mode = *state, .id = id, .slot = slot};
	b->modes[slot] = mode;
	++b->mode_count;
	head_event(b, 3, &(union tam_wire_arg){.n = id}, 1);
	union tam_wire_arg size[] = {{.i = state->width}, {.i = state->height}};
	tp_wire_event(b->client, id, 0, size, 2);
	if (state->refresh_mhz)
		tp_wire_event(b->client, id, 1, &(union tam_wire_arg){.i = state->refresh_mhz}, 1);
	if (state->preferred)
		tp_wire_event(b->client, id, 2, NULL, 0);
}

static size_t mode_slot(const struct tp_wire_control_head *h, uint32_t key) {
	for (size_t i = 0; i < h->mode_count; ++i)
		if (h->modes[i].key == key)
			return i;
	return TP_WIRE_OUTPUT_MAX_MODES;
}

static void send_state(struct tp_wire_head_binding *b, unsigned changed) {
	const struct tp_wire_control_head *h = b->head;
	const struct tp_wire_output_config *s = &h->state;
	if (changed & HEAD_ENABLED)
		head_event(b, 4, &(union tam_wire_arg){.i = s->enabled}, 1);
	if (!s->enabled)
		return;
	if (changed & HEAD_MODE) {
		size_t slot = h->current_slot;
		if (!b->modes[slot])
			mode_send(b, slot, &s->mode);
		if (b->modes[slot])
			head_event(b, 5, &(union tam_wire_arg){.o = b->modes[slot]->id}, 1);
	}
	if (changed & HEAD_POSITION) {
		union tam_wire_arg pos[] = {{.i = s->x}, {.i = s->y}};
		head_event(b, 6, pos, 2);
	}
	if (changed & HEAD_TRANSFORM)
		head_event(b, 7, &(union tam_wire_arg){.i = s->transform}, 1);
	if (changed & HEAD_SCALE)
		head_event(b, 8, &(union tam_wire_arg){.f = s->scale}, 1);
	if ((changed & HEAD_ADAPTIVE) && b->version >= 4)
		head_event(b, 13, &(union tam_wire_arg){.u = s->adaptive_sync}, 1);
}

static void send_head(struct tp_wire_output_manager *m, struct tp_wire_control_head *h) {
	struct tp_wire_head_binding *b = calloc(1, sizeof(*b));
	if (!b) {
		tp_wire_nomem(m->client);
		return;
	}
	uint32_t id = new_resource(m->client, &tam_wire_zwlr_output_head_v1_interface,
		m->version, &head_handlers, b);
	if (!id) {
		free(b);
		return;
	}
	b->head = h;
	b->manager = m;
	b->client = m->client;
	b->id = id;
	b->version = m->version;
	b->next = h->bindings;
	b->prev = &h->bindings;
	if (b->next)
		b->next->prev = &b->next;
	h->bindings = b;
	tp_wire_event(m->client, m->id, 0, &(union tam_wire_arg){.n = id}, 1);
	const struct tp_wire_output_state *core = tp_wire_output_current(h->state.output);
	head_event(b, 0, &(union tam_wire_arg){.s = core->name}, 1);
	head_event(b, 1, &(union tam_wire_arg){.s = h->description}, 1);
	if (h->mm_width > 0 && h->mm_height > 0) {
		union tam_wire_arg mm[] = {{.i = h->mm_width}, {.i = h->mm_height}};
		head_event(b, 2, mm, 2);
	}
	if (b->version >= 2) {
		head_event(b, 10, &(union tam_wire_arg){.s = h->make}, 1);
		head_event(b, 11, &(union tam_wire_arg){.s = h->model}, 1);
		if (*h->serial_number)
			head_event(b, 12, &(union tam_wire_arg){.s = h->serial_number}, 1);
	}
	for (size_t i = 0; i < h->mode_count; ++i)
		mode_send(b, i, &h->modes[i]);
	send_state(b, HEAD_ALL);
}

static void finish_mode(struct mode_binding *mode) {
	tp_wire_event(mode->head->client, mode->id, 3, NULL, 0);
	mode_detach(mode);
}

static void update_binding(struct tp_wire_head_binding *b, unsigned changes,
	bool inventory) {
	const struct tp_wire_control_head *h = b->head;
	++b->mode_count;
	struct mode_binding *modes[TP_WIRE_OUTPUT_MAX_MODES + 1] = {0};
	if (inventory || (changes & (HEAD_MODE | HEAD_ENABLED))) {
		for (size_t i = 0; i <= TP_WIRE_OUTPUT_MAX_MODES; ++i) {
			struct mode_binding *mode = b->modes[i];
			if (!mode)
				continue;
			size_t slot = mode_slot(h, mode->mode.key);
			bool exists = slot < TP_WIRE_OUTPUT_MAX_MODES ?
				mode_equal(&mode->mode, &h->modes[slot]) :
				!mode->mode.key && h->state.enabled &&
				mode_equal(&mode->mode, &h->state.mode);
			if (exists)
				modes[slot] = mode;
			else if (b->manager)
				finish_mode(mode);
			else
				mode_detach(mode);
		}
		memcpy(b->modes, modes, sizeof(modes));
		for (size_t i = 0; i <= TP_WIRE_OUTPUT_MAX_MODES; ++i)
			if (b->modes[i])
				b->modes[i]->slot = i;
		if (inventory && b->id && b->manager)
			for (size_t i = 0; i < h->mode_count; ++i)
				if (!b->modes[i])
					mode_send(b, i, &h->modes[i]);
	}
	if (b->id && b->manager)
		send_state(b, changes);
	--b->mode_count;
	head_maybe_free(b);
}

static bool different_inventory(const struct tp_wire_control_head *h,
	const struct tp_wire_output_mode *modes, size_t count) {
	if (h->mode_count != count)
		return true;
	for (size_t i = 0; i < count; ++i)
		if (!mode_equal(&h->modes[i], &modes[i]))
			return true;
	return false;
}

static bool update_head(struct tp_wire_control_head *h,
	const struct tp_wire_output_config *state,
	const struct tp_wire_output_mode *modes, size_t count) {
	unsigned changes = differences(&h->state, state);
	bool inventory = different_inventory(h, modes, count);
	if (!changes && !inventory)
		return false;
	h->state = *state;
	if (inventory) {
		if (count)
			memcpy(h->modes, modes, count * sizeof(*modes));
		h->mode_count = count;
	}
	if (inventory || (changes & HEAD_MODE))
		h->current_slot = mode_slot(h, state->mode.key);
	if ((changes & HEAD_ENABLED) && state->enabled)
		changes = HEAD_ALL;
	for (struct tp_wire_head_binding *b = h->bindings, *next; b; b = next) {
		next = b->next;
		update_binding(b, changes, inventory);
	}
	return true;
}

static void retire_head(struct tp_wire_control_head *h) {
	tp_wire_power_gamma_remove(h);
	while (h->bindings) {
		struct tp_wire_head_binding *b = h->bindings;
		/* Detach before dropping the last mode, which can free a released head. */
		h->bindings = b->next;
		if (b->next)
			b->next->prev = &h->bindings;
		b->prev = NULL;
		b->next = NULL;
		b->head = NULL;
		bool live = b->id != 0;
		size_t remaining = b->mode_count;
		for (size_t i = 0; remaining && i <= TP_WIRE_OUTPUT_MAX_MODES; ++i)
			if (b->modes[i]) {
				--remaining;
				if (b->manager)
					finish_mode(b->modes[i]);
				else
					mode_detach(b->modes[i]);
			}
		if (live && b->manager)
			head_event(b, 9, NULL, 0);
	}
	tp_wire_output_control_set_head(h->state.output, NULL);
	*h->prev = h->next;
	if (h->next)
		h->next->prev = h->prev;
	--h->control->head_count;
	free(h);
}

void tp_wire_output_control_remove(struct tp_wire_output *o) {
	struct tp_wire_control_head *h = tp_wire_output_control_head(o);
	if (!h)
		return;
	struct tp_wire_output_control *c = h->control;
	retire_head(h);
	size_t index = 0;
	for (h = c->heads; h; h = h->next)
		h->index = index++;
	if (!c->stopping)
		publish_done(c);
}

static bool validate_head(struct tp_wire_display *d,
	const struct tp_wire_output_head *spec, struct tp_wire_output_config *result) {
	*result = spec->config;
	if (tp_wire_output_display(result->output) != d ||
		spec->mode_count > TP_WIRE_OUTPUT_MAX_MODES ||
		(spec->mode_count && !spec->modes) || result->scale <= 0 ||
		result->transform < 0 || result->transform > 7 ||
		(spec->serial_number && strlen(spec->serial_number) > 255) ||
		spec->gamma_size > TP_WIRE_OUTPUT_MAX_GAMMA)
		return false;
	struct tp_wire_control_head *h = tp_wire_output_control_head(result->output);
	if (h && result->mode.key == h->state.mode.key &&
		!different_inventory(h, spec->modes, spec->mode_count)) {
		if (result->mode.key)
			result->mode = h->state.mode;
		else if (!valid_mode(&result->mode))
			return false;
		else
			result->mode.preferred = false;
		return true;
	}
	const struct tp_wire_output_mode *mode = NULL;
	for (size_t i = 0; i < spec->mode_count; ++i) {
		const struct tp_wire_output_mode *m = &spec->modes[i];
		if (!m->key || !valid_mode(m))
			return false;
		for (size_t j = 0; j < i; ++j)
			if (m->key == spec->modes[j].key)
				return false;
		if (m->key == result->mode.key)
			mode = m;
	}
	if (mode)
		result->mode = *mode;
	else if (result->mode.key || !valid_mode(&result->mode))
		return false;
	else
		result->mode.preferred = false;
	return true;
}

static bool unchanged(const struct tp_wire_output_head *spec) {
	struct tp_wire_control_head *h = tp_wire_output_control_head(spec->config.output);
	return h && h->power_supported == spec->power_supported &&
		h->powered == spec->powered && h->gamma_size == spec->gamma_size &&
		(!spec->serial_number || strlen(spec->serial_number) <= 255) &&
		!differences(&h->state, &spec->config) &&
		(!spec->mode_count || spec->modes) &&
		!different_inventory(h, spec->modes, spec->mode_count);
}

bool tp_wire_output_control_publish(struct tp_wire_display *d,
	const struct tp_wire_output_head *specs, size_t count) {
	struct tp_wire_output_control *c = d ? d->output_control : NULL;
	if (!c || c->stopping || (count && !specs))
		return false;
	struct tp_wire_control_head *pending = NULL;
	bool unchanged_batch = true;
	for (size_t i = 0; i < count; ++i) {
		struct tp_wire_output_config state;
		if (tp_wire_output_display(specs[i].config.output) == d && unchanged(&specs[i]))
			state = specs[i].config;
		else {
			if (!validate_head(d, &specs[i], &state))
				goto fail;
			unchanged_batch = false;
		}
		for (size_t j = 0; j < i; ++j)
			if (state.output == specs[j].config.output)
				goto fail;
		if (tp_wire_output_control_head(state.output))
			continue;
		struct tp_wire_control_head *h = calloc(1, sizeof(*h));
		if (!h)
			goto fail;
		const struct tp_wire_output_state *core = tp_wire_output_current(state.output);
		h->state = state;
		h->current_slot = TP_WIRE_OUTPUT_MAX_MODES;
		h->control = c;
		h->mm_width = core->mm_width;
		h->mm_height = core->mm_height;
		strcpy(h->description, core->description);
		strcpy(h->make, core->make);
		strcpy(h->model, core->model);
		if (specs[i].serial_number)
			strcpy(h->serial_number, specs[i].serial_number);
		h->next = pending;
		pending = h;
	}
	if (unchanged_batch)
		return true;
	bool topology = pending != NULL;
	bool changed = topology;
	while (pending) {
		struct tp_wire_control_head *h = pending;
		pending = h->next;
		h->next = c->heads;
		h->prev = &c->heads;
		if (h->next)
			h->next->prev = &h->next;
		c->heads = h;
		++c->head_count;
	}
	if (topology) {
		/* Newly prepared heads are linked but remain unadvertised until their
		 * complete mode and capability state has been installed. */
		for (struct tp_wire_control_head *h = c->heads; h; h = h->next)
			if (!tp_wire_output_control_head(h->state.output))
				tp_wire_output_control_set_head(h->state.output, h);
		size_t index = 0;
		for (struct tp_wire_control_head *h = c->heads; h; h = h->next)
			h->index = index++;
	}
	for (size_t i = 0; i < count; ++i) {
		if (unchanged(&specs[i]))
			continue;
		struct tp_wire_output_config state;
		validate_head(d, &specs[i], &state);
		struct tp_wire_control_head *h = tp_wire_output_control_head(state.output);
		changed |= update_head(h, &state, specs[i].modes, specs[i].mode_count);
		tp_wire_power_gamma_update(h, specs[i].power_supported, specs[i].powered,
			specs[i].gamma_size);
	}
	if (topology) {
		for (struct tp_wire_control_head *h = c->heads; h; h = h->next) {
			if (!h->announced) {
				h->announced = true;
				for (struct tp_wire_output_manager *m = c->managers; m; m = m->next)
					send_head(m, h);
			}
		}
	}
	if (changed)
		publish_done(c);
	return true;

fail:
	while (pending) {
		struct tp_wire_control_head *h = pending;
		pending = h->next;
		free(h);
	}
	return false;
}

static void configuration_head_destroy(void *data) {
	struct configuration_head *child = data;
	if (!child)
		return;
	*child->prev = child->next;
	if (child->next)
		child->next->prev = child->prev;
	free(child);
}

static bool stale(const struct configuration *config) {
	return config->serial != config->control->serial;
}

static void set_property(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	struct configuration_head *child = data;
	if (!child || child->index == SIZE_MAX || stale(child->config))
		return;
	struct configuration *config = child->config;
	struct tp_wire_output_config *state = &config->states[child->index];
	const union tam_wire_arg *a = r->args;
	static const uint8_t fields[] = {
		HEAD_MODE, HEAD_MODE, HEAD_POSITION, HEAD_TRANSFORM, HEAD_SCALE, HEAD_ADAPTIVE,
	};
	uint8_t field = fields[r->opcode];
	uint8_t *assigned = &config->fields[child->index];
	if (*assigned & field) {
		tp_wire_error(c, r->object_id, 1, "property was already set");
		return;
	}
	uint32_t error = 0;
	switch (r->opcode) {
	case 0: { /* set_mode */
		struct mode_binding *mode = tp_wire_resource_data(c, a[0].o, &mode_handlers);
		struct tp_wire_control_head *h = tp_wire_output_control_head(state->output);
		if (!mode || !mode->head || mode->head->head != h) {
			error = 2;
			break;
		}
		size_t slot = mode_slot(h, mode->mode.key);
		const struct tp_wire_output_mode *current = slot < TP_WIRE_OUTPUT_MAX_MODES ?
			&h->modes[slot] : &h->state.mode;
		if (!mode_equal(&mode->mode, current))
			error = 2;
		else
			state->mode = mode->mode;
		break;
	}
	case 1: { /* set_custom_mode */
		struct tp_wire_output_mode mode = {
			.width = a[0].i, .height = a[1].i, .refresh_mhz = a[2].i,
		};
		if (!valid_mode(&mode))
			error = 3;
		else
			state->mode = mode;
		break;
	}
	case 2:
		state->x = a[0].i;
		state->y = a[1].i;
		break;
	case 3:
		if (a[0].i < 0 || a[0].i > 7)
			error = 4;
		else
			state->transform = a[0].i;
		break;
	case 4:
		if (a[0].f <= 0)
			error = 5;
		else
			state->scale = a[0].f;
		break;
	case 5:
		if (a[0].u > 1)
			error = 6;
		else
			state->adaptive_sync = a[0].u;
		break;
	}
	if (error)
		tp_wire_error(c, r->object_id, error, "invalid head configuration property");
	else
		*assigned |= field;
}

static const struct tp_wire_handlers configuration_head_handlers = {
	.request = set_property, .destroy = configuration_head_destroy,
};

static void configuration_destroy(void *data) {
	struct configuration *config = data;
	while (config->children)
		tp_wire_resource_destroy(config->client, config->children->id);
	free(config->fields);
	free(config->states);
	free(config);
}

static bool create_configuration_head(struct configuration *config,
	uint32_t id, size_t index) {
	struct tp_wire_client *c = config->client;
	struct configuration_head *child = malloc(sizeof(*child));
	if (!child) {
		tp_wire_nomem(c);
		return false;
	}
	if (!tp_wire_bind_child(c, id, &configuration_head_handlers, child)) {
		free(child);
		return false;
	}
	*child = (struct configuration_head){.next = config->children,
		.prev = &config->children, .config = config, .id = id, .index = index};
	if (config->children)
		config->children->prev = &child->next;
	config->children = child;
	return true;
}

static void select_head(struct configuration *config, struct tam_wire_closure *r,
	bool enabled) {
	struct tp_wire_client *c = config->client;
	struct tp_wire_head_binding *b = tp_wire_resource_data(c,
		r->args[enabled ? 1 : 0].o, &head_handlers);
	if (stale(config) || !b || !b->head) {
		if (enabled)
			create_configuration_head(config, r->args[0].n, SIZE_MAX);
		return;
	}
	size_t i = b->head->index;
	if (config->fields[i] & HEAD_SEEN) {
		tp_wire_error(c, r->object_id, 1, "head was already configured");
		return;
	}
	if (enabled && !create_configuration_head(config, r->args[0].n, i))
		return;
	config->fields[i] = HEAD_SEEN;
	config->states[i].enabled = enabled;
	++config->seen;
}

static void submit(struct configuration *config, uint32_t id, bool test) {
	struct tp_wire_client *c = config->client;
	struct tp_wire_output_control *control = config->control;
	config->used = true;
	while (config->children)
		tp_wire_resource_destroy(c, config->children->id);
	if (stale(config)) {
		tp_wire_event(c, id, 2, NULL, 0); /* cancelled */
		return;
	}
	if (config->seen != config->count) {
		tp_wire_error(c, id, 2, "configuration omitted an output head");
		return;
	}
	bool ok = control->options.configure &&
		control->options.configure(config->states, config->count, test, control->options.data);
	tp_wire_event(c, id, ok ? 0 : 1, NULL, 0);
	if (ok && !test) {
		bool changed = false;
		for (struct tp_wire_control_head *h = control->heads; h; h = h->next)
			changed |= update_head(h, &config->states[h->index], h->modes, h->mode_count);
		if (changed)
			publish_done(control);
	}
}

static void configuration_request(struct tp_wire_client *c,
	struct tam_wire_closure *r, void *data) {
	struct configuration *config = data;
	if (r->opcode == 4) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (config->used) {
		tp_wire_error(c, r->object_id, 3, "configuration was already used");
		return;
	}
	switch (r->opcode) {
	case 0: select_head(config, r, true); break;
	case 1: select_head(config, r, false); break;
	case 2: submit(config, r->object_id, false); break;
	case 3: submit(config, r->object_id, true); break;
	}
}

static const struct tp_wire_handlers configuration_handlers = {
	.request = configuration_request, .destroy = configuration_destroy,
};

static void manager_destroy(void *data) {
	struct tp_wire_output_manager *m = data;
	for (struct tp_wire_control_head *h = m->control->heads; h; h = h->next)
		for (struct tp_wire_head_binding *b = h->bindings; b; b = b->next)
			if (b->manager == m)
				b->manager = NULL;
	*m->prev = m->next;
	if (m->next)
		m->next->prev = m->prev;
	free(m);
}

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	struct tp_wire_output_manager *m = data;
	if (r->opcode == 1) {
		tp_wire_event(c, m->id, 2, NULL, 0);
		tp_wire_resource_destroy(c, m->id);
		return;
	}
	struct configuration *config = calloc(1, sizeof(*config));
	if (!config) {
		tp_wire_nomem(c);
		return;
	}
	config->client = c;
	config->control = m->control;
	config->serial = r->args[1].u;
	if (!stale(config)) {
		config->count = m->control->head_count;
		if (config->count) {
			config->states = calloc(config->count, sizeof(*config->states));
			config->fields = calloc(config->count, sizeof(*config->fields));
			if (!config->states || !config->fields) {
				configuration_destroy(config);
				tp_wire_nomem(c);
				return;
			}
			for (struct tp_wire_control_head *h = m->control->heads; h; h = h->next)
				config->states[h->index] = h->state;
		}
	}
	if (!tp_wire_bind_child(c, r->args[0].n, &configuration_handlers, config))
		configuration_destroy(config);
}

static const struct tp_wire_handlers manager_handlers = {
	.request = manager_request, .destroy = manager_destroy,
};

static void manager_bind(struct tp_wire_client *c, uint32_t id, uint32_t version,
	void *data) {
	struct tp_wire_output_control *control = c->display->output_control;
	if (!control) {
		tp_wire_resource_destroy(c, id);
		return;
	}
	struct tp_wire_output_manager *m = calloc(1, sizeof(*m));
	if (!m) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &manager_handlers, m)) {
		free(m);
		return;
	}
	*m = (struct tp_wire_output_manager){.next = control->managers,
		.prev = &control->managers, .control = control, .client = c,
		.id = id, .version = version};
	if (m->next)
		m->next->prev = &m->next;
	control->managers = m;
	for (struct tp_wire_control_head *h = control->heads; h; h = h->next)
		send_head(m, h);
	manager_done(m);
}

bool tp_wire_output_control_init(struct tp_wire_display *d,
	const struct tp_wire_output_control_options *options) {
	if (!d || d->output_control || !options)
		return false;
	struct tp_wire_output_control *c = calloc(1, sizeof(*c));
	if (!c)
		return false;
	*c = (struct tp_wire_output_control){.display = d, .options = *options,
		.serial = ++d->serial};
	uint32_t manager = tp_wire_global_add(d, &tam_wire_zwlr_output_manager_v1_interface,
		4, manager_bind, NULL, NULL);
	uint32_t globals[2] = {0};
	if (!manager || !tp_wire_power_gamma_init(c, globals)) {
		/* A removed global may still accept a racing bind. These fallback
		 * manager binds obtain the control from the display. */
		if (manager)
			tp_wire_global_remove(d, manager);
		for (size_t i = 0; i < 2; ++i)
			if (globals[i])
				tp_wire_global_remove(d, globals[i]);
		free(c);
		return false;
	}
	d->output_control = c;
	return true;
}

void tp_wire_output_control_finish(struct tp_wire_display *d) {
	struct tp_wire_output_control *c = d->output_control;
	if (!c)
		return;
	while (c->heads)
		retire_head(c->heads);
	tp_wire_gamma_reader_finish(c);
	free(c);
	d->output_control = NULL;
}
