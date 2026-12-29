/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "layer_internal.h"
#include "desktop_internal.h"
#include "data_internal.h"
#include <tam_chk.h>
#include <stdlib.h>
#include <string.h>

enum {
	DECORATION_UNCONFIGURED, DECORATION_DUPLICATE, DECORATION_ORPHAN, DECORATION_MODE,
	DECORATION_CLIENT = 1, DECORATION_SERVER = 2,
};

static uint64_t millis(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void tp_wire_shell_input(struct tp_wire_surface *focus, uint32_t serial, uint32_t code,
	bool pointer, bool pressed) {
	struct tp_wire_shell *s = focus->client->display->shell;
	if (s->locked)
		return;
	if (!pressed) {
		for (unsigned i = 0; i < TP_INPUT_HISTORY; ++i)
			if (s->input[i].focus == focus && s->input[i].pointer == pointer &&
				s->input[i].code == code)
				s->input[i].pressed = false;
	}
	s->input[s->input_next++ % TP_INPUT_HISTORY] = (struct tp_wire_input_stamp){
		.focus = focus, .serial = serial, .code = code, .pointer = pointer,
		.pressed = pressed, .was_press = pressed, .when = millis(),
	};
}

void tp_wire_shell_forget_input(struct tp_wire_surface *surface, bool pointer) {
	struct tp_wire_shell *s = surface ? surface->client->display->shell : NULL;
	if (!s)
		return;
	for (unsigned i = 0; i < TP_INPUT_HISTORY; ++i)
		if (s->input[i].focus == surface && s->input[i].pointer == pointer)
			s->input[i].focus = NULL;
}

const struct tp_wire_input_stamp *tp_wire_shell_serial(struct tp_wire_client *c,
	uint32_t seat, uint32_t serial, struct tp_wire_surface *origin, bool require_press) {
	struct tp_wire_shell *s = c->display->shell;
	if (!serial || s->locked || !tp_wire_seat_has_resource(c, seat))
		return NULL;
	uint64_t now = millis();
	for (unsigned i = 0; i < TP_INPUT_HISTORY; ++i) {
		const struct tp_wire_input_stamp *stamp = &s->input[i];
		if (stamp->serial == serial && stamp->focus && stamp->focus->client == c &&
			(!origin || origin == stamp->focus) && stamp->when &&
			now - stamp->when <= 5000 && (!require_press || stamp->pressed))
			return stamp;
	}
	return NULL;
}

static void toplevel_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_window *w = data;
	const union tam_wire_arg *a = r->args;
	const struct tp_wire_shell_options *ops = &c->display->shell->options;
	struct tp_wire_window_request request = {0};
	switch (r->opcode) {
	case 0:
		if (w->decoration_id && !c->dead) {
			tp_wire_error(c, w->decoration_id, DECORATION_ORPHAN, "destroy decoration first");
			return;
		}
		tp_wire_destroy_request(c, r, data);
		return;
	case 1: {
		struct tp_wire_window *parent = tp_wire_resource_data(c, a[0].o, &tp_wire_toplevel_handlers);
		for (struct tp_wire_window *p = parent; p; p = p->state.parent) {
			if (p == w) {
				tp_wire_error(c, w->role_id, 1, "cyclic toplevel parent");
				return;
			}
		}
		tp_wire_shell_parent(w, parent && parent->state.mapped ? parent : NULL);
		tp_wire_shell_changed(w);
		return;
	}
	case 2:
	case 3: {
		char **slot = r->opcode == 2 ? &w->title : &w->app_id;
		bool changed = strcmp(*slot ? *slot : "", a[0].s) != 0;
		char *copy = strdup(a[0].s);
		if (!copy) {
			tp_wire_nomem(c);
			return;
		}
		free(*slot);
		*slot = copy;
		w->state.title = w->title;
		w->state.app_id = w->app_id;
		if (changed)
			tp_wire_foreign_metadata(w, r->opcode == 2);
		tp_wire_shell_changed(w);
		return;
	}
	case 4:
	case 5:
	case 6: {
		if (r->opcode == 6 && (a[2].u == 0 || a[2].u > 10 || a[2].u == 7)) {
			tp_wire_error(c, w->role_id, 0, "invalid resize edge");
			return;
		}
		const struct tp_wire_input_stamp *input = tp_wire_shell_serial(c,
			a[0].o, a[1].u, NULL, r->opcode != 4);
		struct tp_wire_surface *origin = input ? input->focus : NULL;
		while (origin && origin != w->surface)
			origin = tp_wire_surface_parent(origin);
		if (!origin || !w->state.mapped || (r->opcode != 4 && !input->pointer))
			return;
		request.action = r->opcode - 4;
		request.serial = a[1].u;
		if (r->opcode == 4) {
			request.x = a[2].i;
			request.y = a[3].i;
		} else if (r->opcode == 6) {
			request.edges = a[2].u;
		}
		break;
	}
	case 7:
	case 8: {
		if (a[0].i < 0 || a[1].i < 0) {
			tp_wire_error(c, w->role_id, 2, "negative size limit");
			return;
		}
		unsigned at = r->opcode == 7 ? 2 : 0;
		w->pending_limits[at] = a[0].i;
		w->pending_limits[at + 1] = a[1].i;
		return;
	}
	case 9:
	case 10:
		request.action = TP_WIRE_WINDOW_MAXIMIZE;
		request.enabled = r->opcode == 9;
		break;
	case 11:
	case 12:
		request.action = TP_WIRE_WINDOW_FULLSCREEN;
		w->state.requested_fullscreen = r->opcode == 11;
		request.enabled = r->opcode == 11;
		if (request.enabled && a[0].o)
			request.output = tp_wire_output_from_resource(c, a[0].o);
		break;
	case 13:
		request.action = TP_WIRE_WINDOW_MINIMIZE;
		request.enabled = true;
		break;
	}
	if (ops->request)
		ops->request(w, &request, ops->data);
	if (r->opcode >= 9 && r->opcode <= 12)
		tp_wire_shell_schedule(w, true);
}

const struct tp_wire_handlers tp_wire_toplevel_handlers = {
	.request = toplevel_request, .destroy = tp_wire_shell_role_destroy,
};

uint32_t tp_wire_shell_decoration_mode(const struct tp_wire_window *w) {
	if (!w->decoration_id)
		return 0;
	return w->desired.floating && w->requested_mode == DECORATION_CLIENT ?
		DECORATION_CLIENT : DECORATION_SERVER;
}

static void decoration_destroy(void *data) {
	struct tp_wire_window *w = data;
	w->decoration_id = w->requested_mode = 0;
	w->decoration_sent = false;
	w->decoration_reset = true;
}

static void decoration_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_window *w = data;
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	uint32_t mode = r->opcode == 1 ? r->args[0].u : 0;
	if (r->opcode == 1 && mode != DECORATION_CLIENT && mode != DECORATION_SERVER) {
		tp_wire_error(c, r->object_id, DECORATION_MODE, "invalid decoration mode");
		return;
	}
	if (mode != w->requested_mode) {
		w->requested_mode = mode;
		tp_wire_shell_schedule(w, true);
	}
}

static const struct tp_wire_handlers decoration_handlers = {
	.request = decoration_request, .destroy = decoration_destroy,
};

static void decoration_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_window *w = tp_wire_resource_data(c, r->args[1].o, &tp_wire_toplevel_handlers);
	if (!w || !w->role_id || !w->surface) {
		tp_wire_error(c, r->object_id, DECORATION_ORPHAN, "missing toplevel");
		return;
	}
	if (w->decoration_id) {
		tp_wire_error(c, r->object_id, DECORATION_DUPLICATE, "decoration already exists");
		return;
	}
	if (r->object->version == 1 &&
		(w->surface->pending.state.buffer || w->surface->current.state.buffer)) {
		tp_wire_error(c, r->object_id, DECORATION_UNCONFIGURED, "decoration v1 requires a bufferless surface");
		return;
	}
	if (!tp_wire_bind_child(c, r->args[0].n, &decoration_handlers, w))
		return;
	w->decoration_id = r->args[0].n;
	w->decoration_version = r->object->version;
	++w->decoration_epoch;
	w->decoration_reset = false;
	tp_wire_shell_schedule(w, true);
}

const struct tp_wire_handlers tp_wire_decoration_manager_handlers = {
	.request = decoration_manager_request,
};

struct token_request {
	char *app_id;
	uint64_t origin;
	uint32_t seat, serial;
	bool committed;
};

static void token_destroy(void *data) {
	struct token_request *token = data;
	free(token->app_id);
	free(token);
}

static void clear_grant(struct tp_wire_activation_grant *grant) {
	free(grant->app_id);
	*grant = (struct tp_wire_activation_grant){0};
}

static bool new_token(char token[33]) {
	unsigned char random[16];
	if (tam_random_bytes(random, sizeof(random)) != 0)
		return false;
	static const char hex[] = "0123456789abcdef";
	for (unsigned i = 0; i < sizeof(random); ++i) {
		token[2 * i] = hex[random[i] >> 4];
		token[2 * i + 1] = hex[random[i] & 15];
	}
	token[32] = 0;
	return true;
}

static void token_commit(struct tp_wire_client *c, uint32_t id, struct token_request *request) {
	request->committed = true;
	char token[33];
	if (!new_token(token)) {
		tp_wire_nomem(c);
		return;
	}
	struct tp_wire_shell *s = c->display->shell;
	const struct tp_wire_input_stamp *stamp =
		tp_wire_shell_serial(c, request->seat, request->serial, NULL, false);
	if (stamp && (!request->origin || stamp->focus->identity == request->origin)) {
		uint64_t now = millis();
		for (unsigned i = 0; i < TP_ACTIVATION_LIMIT; ++i) {
			struct tp_wire_activation_grant *grant = &s->grants[i];
			if (grant->until > now)
				continue;
			clear_grant(grant);
			memcpy(grant->token, token, sizeof(token));
			grant->app_id = request->app_id;
			request->app_id = NULL;
			grant->until = now + 30000;
			break;
		}
	}
	union tam_wire_arg arg = {.s = token};
	tp_wire_event(c, id, 0, &arg, 1);
}

static void token_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct token_request *token = data;
	if (r->opcode == 4) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (token->committed) {
		tp_wire_error(c, r->object_id, 0, "token already committed");
		return;
	}
	switch (r->opcode) {
	case 0:
		token->seat = r->args[1].o;
		token->serial = tp_wire_seat_has_resource(c, token->seat) ? r->args[0].u : 0;
		break;
	case 1: {
		char *copy = strdup(r->args[0].s);
		if (!copy)
			tp_wire_nomem(c);
		else {
			free(token->app_id);
			token->app_id = copy;
		}
		break;
	}
	case 2: {
		struct tp_wire_surface *surface = tp_wire_surface_get(c, r->args[0].o);
		token->origin = surface ? surface->identity : UINT64_MAX;
		break;
	}
	case 3:
		token_commit(c, r->object_id, token);
		break;
	}
}

static const struct tp_wire_handlers token_handlers = {
	.request = token_request, .destroy = token_destroy,
};

static void activate(struct tp_wire_client *c, const char *token, uint32_t id) {
	struct tp_wire_shell *s = c->display->shell;
	struct tp_wire_surface *target = tp_wire_surface_get(c, id);
	if (target && target->window && target->window->state.role == TP_WIRE_TOPLEVEL &&
		s->options.launched && s->options.launched(target->window, token, s->options.data))
		return;
	uint64_t now = millis();
	for (unsigned i = 0; i < TP_ACTIVATION_LIMIT; ++i) {
		struct tp_wire_activation_grant *grant = &s->grants[i];
		if (grant->until <= now || strcmp(grant->token, token))
			continue;
		char *app_id = grant->app_id;
		*grant = (struct tp_wire_activation_grant){0};
		struct tp_wire_surface *surface = tp_wire_surface_get(c, id);
		struct tp_wire_window *w = surface ? surface->window : NULL;
		if (!s->locked && w && w->state.role == TP_WIRE_TOPLEVEL &&
			w->state.mapped && s->options.activate)
			s->options.activate(w, app_id, s->options.data);
		free(app_id);
		return;
	}
}

static void activation_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
	} else if (r->opcode == 1) {
		struct token_request *token = calloc(1, sizeof(*token));
		if (!token)
			tp_wire_nomem(c);
		else if (!tp_wire_bind_child(c, r->args[0].n, &token_handlers, token))
			free(token);
	} else {
		activate(c, r->args[0].s, r->args[1].o);
	}
}

const struct tp_wire_handlers tp_wire_activation_handlers = {.request = activation_request};

void tp_wire_shell_locked(struct tp_wire_display *d, bool locked) {
	tp_wire_data_locked(d, locked);
	struct tp_wire_shell *s = d->shell;
	if (!s || s->locked == locked)
		return;
	s->locked = locked;
	if (locked)
		tp_wire_workspace_lock(d);
	if (!locked) {
		tp_wire_layer_focus_changed(d);
		return;
	}
	while (s->grab)
		tp_wire_popup_dismiss(s->grab);
	memset(s->input, 0, sizeof(s->input));
	for (unsigned i = 0; i < TP_ACTIVATION_LIMIT; ++i)
		clear_grant(&s->grants[i]);
	tp_wire_layer_focus_changed(d);
}
