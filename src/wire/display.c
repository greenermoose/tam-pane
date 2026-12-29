/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ime_internal.h"
#include "capture_internal.h"
#include "lock_idle_internal.h"
#include "layer_internal.h"
#include "desktop_internal.h"
#include "data_internal.h"
#include "output_control_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void client_ready(int fd, unsigned events, void *data);
static void watch_output(struct tp_wire_client *client);

static void resource_free(struct tp_wire_resource *resource) {
	*resource->prev = resource->next;
	if (resource->next)
		resource->next->prev = resource->prev;
	if (resource->handlers->destroy)
		resource->handlers->destroy(resource->data);
	free(resource);
}

bool tp_wire_resource_set(struct tp_wire_client *client, uint32_t id,
						  const struct tp_wire_handlers *handlers, void *data) {
	const struct tam_wire_object *object = tam_wire_object_get(client->wire, id);
	if (!object || object->data || !handlers)
		return false;
	struct tp_wire_resource *resource = malloc(sizeof(*resource));
	if (!resource)
		return false;
	*resource = (struct tp_wire_resource){
		.next = client->resources, .prev = &client->resources,
		.handlers = handlers, .data = data, .id = id,
	};
	tam_wire_object_set_data(client->wire, id, resource);
	if (resource->next)
		resource->next->prev = &resource->next;
	client->resources = resource;
	return true;
}

static void client_fail(struct tp_wire_client *client) {
	client->dead = true;
	if (!client->dispatching)
		shutdown(tam_wire_fd(client->wire), SHUT_RDWR);
}

void tp_wire_resource_destroy(struct tp_wire_client *client, uint32_t id) {
	const struct tam_wire_object *object = tam_wire_object_get(client->wire, id);
	if (!object || id == 1)
		return;
	struct tp_wire_resource *resource = object->data;
	tam_wire_object_remove(client->wire, id);
	if (tam_wire_last_error(client->wire)->code != TAM_WIRE_OK)
		client_fail(client);
	else
		watch_output(client);
	if (resource)
		resource_free(resource);
}

static void client_destroy(struct tp_wire_client *client) {
	client->dead = true;
	tp_wire_data_client_gone(client);
	tam_loop_unwatch(client->display->loop, tam_wire_fd(client->wire));
	*client->prev = client->next;
	if (client->next)
		client->next->prev = client->prev;
	while (client->resources) {
		struct tp_wire_resource *resource = client->resources;
		tam_wire_object_set_data(client->wire, resource->id, NULL);
		resource_free(resource);
	}
	tp_wire_registry_drop_client(client);
	tp_wire_context_unref(client->context);
	tam_wire_destroy(client->wire);
	free(client);
}

static bool client_watch(struct tp_wire_client *client, unsigned events) {
	if (client->events == events)
		return true;
	if (tam_loop_watch(client->display->loop, tam_wire_fd(client->wire),
					   events, client_ready, client) < 0)
		return false;
	client->events = events;
	return true;
}

static void watch_output(struct tp_wire_client *client) {
	if (!client->dead && !client->dispatching && tam_wire_wants_write(client->wire) &&
		!client_watch(client, TAM_FD_READ | TAM_FD_WRITE))
		client_fail(client);
}

bool tp_wire_event(struct tp_wire_client *client, uint32_t id, uint16_t opcode,
				   const union tam_wire_arg *args, size_t count) {
	if (client->fatal || client->dead)
		return false;
	if (tam_wire_send(client->wire, id, opcode, args, count, NULL) < 0) {
		client_fail(client);
		return false;
	}
	watch_output(client);
	return !client->dead;
}

void tp_wire_error(struct tp_wire_client *client, uint32_t id, uint32_t code,
				   const char *message) {
	if (client->dead || client->fatal)
		return;
	client->fatal = true;
	if (tam_wire_post_error(client->wire, id, code, message, NULL) < 0)
		client_fail(client);
	else
		watch_output(client);
}

void tp_wire_nomem(struct tp_wire_client *client) {
	tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_NO_MEMORY, "server ran out of memory");
}

static void dispatch_request(struct tp_wire_client *client,
							 struct tam_wire_closure *request) {
	if (request->object_id == 1) {
		uint32_t id = request->args[0].n;
		if (request->opcode == 0) { /* wl_display.sync */
			union tam_wire_arg serial = { .u = ++client->display->serial };
			if (tp_wire_event(client, id, 0, &serial, 1))
				tp_wire_resource_destroy(client, id);
		} else { /* wl_display.get_registry */
			tp_wire_registry_create(client, id);
		}
		return;
	}

	const struct tp_wire_resource *resource = request->object->data;
	if (resource && resource->handlers->request)
		resource->handlers->request(client, request, resource->data);
	else
		tp_wire_error(client, 1, TAM_WIRE_DISPLAY_ERR_INVALID_METHOD,
					  "object has no request handler");
}

static void client_ready(int fd, unsigned events, void *data) {
	struct tp_wire_client *client = data;
	client->dispatching = true;
	if (!client->dead && !client->fatal && (events & TAM_FD_READ)) {
		/* Drain a whole receive buffer before polling again. The socket
		 * stays readable if the peer has further data in the kernel. */
		long bytes = tam_wire_read(client->wire, NULL);
		if (bytes != -2 && bytes <= 0)
			client->dead = true;
		while (bytes > 0 && !client->dead && !client->fatal) {
			struct tam_wire_closure request;
			int result = tam_wire_next(client->wire, &request, NULL);
			if (result <= 0) {
				client->dead = result < 0;
				break;
			}
			dispatch_request(client, &request);
			tam_wire_closure_release(&request);
		}
	}

	if (events & TAM_FD_ERROR)
		client->dead = true;
	tp_wire_client_flush_batch(client);
}

void tp_wire_client_flush_batch(struct tp_wire_client *client) {
	int pending = client->dead ? -1 : tam_wire_flush(client->wire, NULL);
	client->dispatching = false;
	if (pending < 0 || (client->fatal && !pending) ||
		!client_watch(client, (client->fatal ? 0 : TAM_FD_READ) | (pending ? TAM_FD_WRITE : 0)))
		client_destroy(client);
}

static bool client_adopt(struct tp_wire_display *display, int fd,
						 unsigned roles, struct tp_wire_context *context) {
	struct tp_wire_client *client = calloc(1, sizeof(*client));
	if (!client) {
		close(fd);
		return false;
	}
	client->display = display;
	client->roles = roles;
	if (tam_wire_peer_cred(fd, NULL, &client->uid, NULL) < 0 ||
		!(client->wire = tam_wire_create(fd, TAM_WIRE_SERVER, NULL))) {
		close(fd);
		free(client);
		return false;
	}
	if (!client_watch(client, TAM_FD_READ)) {
		tam_wire_destroy(client->wire);
		free(client);
		return false;
	}
	client->context = context;
	tp_wire_context_ref(context);
	client->next = display->clients;
	client->prev = &display->clients;
	if (client->next)
		client->next->prev = &client->next;
	display->clients = client;
	return true;
}

bool tp_wire_display_adopt(struct tp_wire_display *display, int fd,
						  unsigned roles) {
	struct sockaddr_un peer;
	socklen_t len = sizeof(peer);
	int type;
	socklen_t type_len = sizeof(type);
	if (!display || (roles & ~(TP_WIRE_ROLE_LOCKER | TP_WIRE_ROLE_CAPTURE)) ||
		getpeername(fd, (struct sockaddr *)&peer, &len) < 0 ||
		peer.sun_family != AF_UNIX ||
		fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ||
		getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &type_len) < 0 ||
		type != SOCK_STREAM) {
		close(fd);
		return false;
	}
	return client_adopt(display, fd, roles, NULL);
}

bool tp_wire_display_has_locker(const struct tp_wire_display *display) {
	for (const struct tp_wire_client *peer = display->clients; peer; peer = peer->next)
		if (peer->roles & TP_WIRE_ROLE_LOCKER)
			return true;
	return false;
}

void tp_wire_display_drop_locker(struct tp_wire_display *display) {
	for (struct tp_wire_client *peer = display->clients; peer; peer = peer->next)
		if (peer->roles & TP_WIRE_ROLE_LOCKER) {
			client_destroy(peer);
			return;
		}
}

void tp_wire_accept(int fd, unsigned events, void *data) {
	struct tp_wire_listener *listener = data;
	if (events & TAM_FD_ERROR) {
		if (listener->context)
			tp_wire_listener_stop(listener->context);
		else
			tam_loop_unwatch(listener->display->loop, fd);
		return;
	}
	if (!(events & TAM_FD_READ))
		return;
	if (listener->context && !tp_wire_listener_alive(listener->context))
		return;
	/* A bounded batch amortizes readiness dispatch and leaves time for
	 * clients that already have requests waiting. */
	for (unsigned i = 0; i < 16; i++) {
		int peer = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (peer < 0) {
			if (errno == EINTR || errno == ECONNABORTED)
				continue;
			break;
		}
		pid_t pid = 0;
		if (listener->display->connected && !listener->context)
			(void)tam_wire_peer_cred(peer, &pid, NULL, NULL);
		if (!client_adopt(listener->display, peer, 0, listener->context))
			break;
		if (pid > 0)
			listener->display->connected((int)pid, listener->display->connected_data);
	}
}

struct tp_wire_display *tp_wire_display_create(tam_loop_t *loop) {
	if (!loop)
		return NULL;
	struct tp_wire_display *display = calloc(1, sizeof(*display));
	if (!display)
		return NULL;
	display->loop = loop;
	display->uid = getuid();
	display->socket = (struct tp_wire_listener){ .display = display, .fd = -1 };
	display->lock_fd = -1;
	if (!tp_wire_registry_init(display) || !tp_wire_security_init(display)) {
		tp_wire_display_destroy(display);
		return NULL;
	}
	return display;
}

void tp_wire_display_on_connect(struct tp_wire_display *display,
								void (*connected)(int pid, void *data), void *data) {
	display->connected = connected;
	display->connected_data = data;
}

const char *tp_wire_display_listen(struct tp_wire_display *display,
								  const char *name) {
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (!display || display->socket.fd >= 0 || !runtime ||
		runtime[0] != '/' ||
		(name && (!*name || strchr(name, '/') || !strcmp(name, ".") ||
				  !strcmp(name, ".."))) ||
		strlen(runtime) + 1 + (name ? strlen(name) : sizeof("wayland-32") - 1) >=
			sizeof(display->socket_path))
		return NULL;

	int fd = tam_wire_listen(name, display->socket_name,
							 sizeof(display->socket_name), &display->lock_fd, NULL);
	if (fd < 0)
		return NULL;
	size_t runtime_len = strlen(runtime);
	memcpy(display->socket_path, runtime, runtime_len);
	display->socket_path[runtime_len] = '/';
	strcpy(display->socket_path + runtime_len + 1, display->socket_name);
	if (tam_loop_watch(display->loop, fd, TAM_FD_READ, tp_wire_accept,
					   &display->socket) < 0) {
		close(fd);
		unlink(display->socket_path);
		close(display->lock_fd);
		display->lock_fd = -1;
		return NULL;
	}
	display->socket.fd = fd;
	return display->socket_name;
}

void tp_wire_display_destroy(struct tp_wire_display *display) {
	if (!display)
		return;
	if (display->socket.fd >= 0) {
		tam_loop_unwatch(display->loop, display->socket.fd);
		close(display->socket.fd);
		unlink(display->socket_path);
		close(display->lock_fd);
	}
	if (display->lock_idle)
		display->lock_idle->stopping = true;
	if (display->output_control)
		display->output_control->stopping = true;
	if (display->ime)
		display->ime->stopping = true;
	while (display->clients)
		client_destroy(display->clients);
	free(display->ime);
	display->ime = NULL;
	tp_wire_capture_finish(display);
	tp_wire_output_control_finish(display);
	tp_wire_lock_idle_finish(display);
	if (display->desktop) {
		tp_wire_workspace_finish(display);
		free(display->desktop);
		display->desktop = NULL;
	}
	tp_wire_security_finish(display);
	tp_wire_layer_finish(display);
	tp_wire_registry_finish(display);
	tp_wire_data_finish(display);
	tp_wire_surface_server_finish(display);
	tp_wire_shell_finish(display);
	tp_wire_seat_finish(display);
	free(display);
}

void *tp_wire_resource_data(struct tp_wire_client *client, uint32_t id,
						   const struct tp_wire_handlers *handlers) {
	const struct tam_wire_object *object = tam_wire_object_get(client->wire, id);
	const struct tp_wire_resource *resource = object ? object->data : NULL;
	return resource && resource->handlers == handlers ? resource->data : NULL;
}

uint32_t tp_wire_resource_new(struct tp_wire_client *client,
							 const struct tam_wire_interface *iface) {
	uint32_t id = tam_wire_object_new(client->wire, iface, iface->version,
									 NULL, NULL);
	if (!id)
		tp_wire_nomem(client);
	return id;
}

void tp_wire_destroy_request(struct tp_wire_client *client,
							 struct tam_wire_closure *request, void *data) {
	tp_wire_resource_destroy(client, request->object_id);
}
