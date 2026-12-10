/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "server_internal.h"
#include "tam-pane/security.h"

#include <stdlib.h>
#include <string.h>
#include <tam_wire_protocol.h>

static bool visible(const struct tp_wire_global *global,
					const struct tp_wire_client *client) {
	if (global->public)
		return true;
	return tp_security_allow_privileged(client->context != NULL, client->uid,
										client->display->uid) &&
		(!global->role || (client->roles & global->role));
}

static struct tp_wire_global **find_global(struct tp_wire_display *display,
										   uint32_t name) {
	struct tp_wire_global **link = &display->globals;
	while (*link && (*link)->name != name)
		link = &(*link)->next;
	return link;
}

static void free_global(struct tp_wire_global **link) {
	struct tp_wire_global *global = *link;
	*link = global->next;
	if (global->release)
		global->release(global->data);
	free(global);
}

static void end_removal(struct tp_wire_client *client,
						struct tp_wire_removal **link) {
	struct tp_wire_removal *removal = *link;
	struct tp_wire_global *global = removal->global;
	*link = removal->next;
	free(removal);
	if (--global->pending == 0)
		free_global(find_global(client->display, global->name));
}

void tp_wire_registry_drop_client(struct tp_wire_client *client) {
	while (client->removals)
		end_removal(client, &client->removals);
}

static void registry_request(struct tp_wire_client *client,
							 struct tam_wire_closure *request, void *data) {
	struct tp_wire_global *global =
		*find_global(client->display, request->args[0].u);
	uint32_t version = request->args[2].u;
	uint32_t id = request->args[3].n;
	if (!global || !visible(global, client) || !version ||
		version > global->version ||
		strcmp(request->args[1].s, global->iface->name) != 0)
		goto invalid;

	if (global->removed) {
		struct tp_wire_removal *removal = client->removals;
		while (removal && (removal->global != global ||
						   removal->registry != request->object_id))
			removal = removal->next;
		if (!removal)
			goto invalid;
	}

	struct tam_wire_error error;
	if (tam_wire_object_add(client->wire, id, global->iface, version, NULL,
							&error) < 0) {
		if (error.code == TAM_WIRE_NOMEM) {
			tp_wire_nomem(client);
			return;
		}
		goto invalid;
	}
	if (global->bind)
		global->bind(client, id, version, global->data);
	return;

invalid:
	tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT,
				  "invalid or unavailable global in wl_registry.bind");
}

static const struct tp_wire_handlers registry_handlers = {
	.request = registry_request,
};

static bool advertise(struct tp_wire_client *client, uint32_t registry,
					  const struct tp_wire_global *global) {
	union tam_wire_arg args[] = {
		{ .u = global->name }, { .s = global->iface->name },
		{ .u = global->version },
	};
	return tp_wire_event(client, registry, 0, args, 3);
}

void tp_wire_registry_create(struct tp_wire_client *client, uint32_t id) {
	if (!tp_wire_resource_set(client, id, &registry_handlers, NULL)) {
		tp_wire_nomem(client);
		return;
	}
	for (struct tp_wire_global *global = client->display->globals;
		 global; global = global->next) {
		if (!global->removed && visible(global, client) &&
			!advertise(client, id, global))
			break;
	}
}

static void fixes_request(struct tp_wire_client *client,
						  struct tam_wire_closure *request, void *data) {
	switch (request->opcode) {
	case 0: /* destroy */
		tp_wire_resource_destroy(client, request->object_id);
		break;
	case 1: { /* destroy_registry */
		uint32_t registry = request->args[0].o;
		struct tp_wire_removal **link = &client->removals;
		while (*link) {
			if ((*link)->registry == registry)
				end_removal(client, link);
			else
				link = &(*link)->next;
		}
		tp_wire_resource_destroy(client, registry);
		break;
	}
	case 2: { /* ack_global_remove */
		struct tp_wire_removal **link = &client->removals;
		while (*link && ((*link)->global->name != request->args[1].u ||
						 (*link)->registry != request->args[0].o))
			link = &(*link)->next;
		if (*link)
			end_removal(client, link);
		else
			tp_wire_error(client, request->object_id, 0,
						  "global was not removed for this client");
		break;
	}
	}
}

static const struct tp_wire_handlers fixes_handlers = {
	.request = fixes_request,
};

static void fixes_bind(struct tp_wire_client *client, uint32_t id,
					   uint32_t version, void *data) {
	if (!tp_wire_resource_set(client, id, &fixes_handlers, NULL))
		tp_wire_nomem(client);
}

bool tp_wire_registry_init(struct tp_wire_display *display) {
	return tp_wire_global_add(display, &tam_wire_fixes_interface,
							  tam_wire_fixes_interface.version,
							  fixes_bind, NULL, NULL) != 0;
}

uint32_t tp_wire_global_add(struct tp_wire_display *display,
							const struct tam_wire_interface *iface,
							uint32_t version,
							void (*bind)(struct tp_wire_client *, uint32_t,
										 uint32_t, void *),
							void *data, void (*release)(void *)) {
	if (!iface || !iface->name || !version || version > iface->version ||
		display->global_name == UINT32_MAX)
		return 0;
	struct tp_wire_global *global = calloc(1, sizeof(*global));
	if (!global)
		return 0;

	*global = (struct tp_wire_global){
		.next = display->globals, .iface = iface, .bind = bind, .data = data,
		.release = release, .version = version, .name = ++display->global_name,
		.public = tp_security_classify_global(iface->name) ==
			TP_GLOBAL_UNPRIVILEGED,
	};
	switch (tp_security_global_role(iface->name)) {
	case TP_GLOBAL_ROLE_LOCKER:
		global->role = TP_WIRE_ROLE_LOCKER;
		break;
	case TP_GLOBAL_ROLE_CAPTURE:
		global->role = TP_WIRE_ROLE_CAPTURE;
		break;
	case TP_GLOBAL_ROLE_NONE:
		break;
	}
	display->globals = global;
	for (struct tp_wire_client *client = display->clients;
		 client; client = client->next) {
		if (!visible(global, client))
			continue;
		for (struct tp_wire_resource *res = client->resources; res; res = res->next) {
			if (res->handlers == &registry_handlers && !advertise(client, res->id, global))
				break;
		}
	}
	return global->name;
}

void tp_wire_global_remove(struct tp_wire_display *display, uint32_t name) {
	struct tp_wire_global **link = find_global(display, name);
	struct tp_wire_global *global = *link;
	if (!global || global->removed)
		return;
	global->removed = true;

	for (struct tp_wire_client *client = display->clients;
		 client; client = client->next) {
		if (client->dead || client->fatal || !visible(global, client))
			continue;
		for (struct tp_wire_resource *res = client->resources; res; res = res->next) {
			if (res->handlers != &registry_handlers)
				continue;
			struct tp_wire_removal *removal = malloc(sizeof(*removal));
			if (!removal) {
				tp_wire_nomem(client);
				break;
			}
			*removal = (struct tp_wire_removal){
				.next = client->removals, .global = global, .registry = res->id,
			};
			client->removals = removal;
			global->pending++;
			union tam_wire_arg arg = { .u = name };
			if (!tp_wire_event(client, res->id, 1, &arg, 1))
				break;
		}
	}
	if (!global->pending)
		free_global(link);
}

void tp_wire_registry_finish(struct tp_wire_display *display) {
	while (display->globals)
		free_global(&display->globals);
}
