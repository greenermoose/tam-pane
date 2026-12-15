/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "server_internal.h"
#include "tam-pane/wire/security-context-v1.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

enum {
	MANAGER_INVALID_LISTEN_FD = 1,
	MANAGER_NESTED = 2,
	CONTEXT_ALREADY_USED = 1,
	CONTEXT_ALREADY_SET = 2,
};

struct tp_wire_context {
	struct tp_wire_listener listener;
	struct tp_wire_context *next, **prev;
	struct tp_wire_security_context metadata;
	int close_fd;
	size_t refs;
	bool committed;
};

static void context_close(struct tp_wire_context *context) {
	if (context->listener.fd >= 0) {
		close(context->listener.fd);
		context->listener.fd = -1;
	}
	if (context->close_fd >= 0) {
		close(context->close_fd);
		context->close_fd = -1;
	}
}

void tp_wire_context_ref(struct tp_wire_context *context) {
	if (context)
		context->refs++;
}

void tp_wire_context_unref(struct tp_wire_context *context) {
	if (!context || --context->refs)
		return;
	context_close(context);
	free((void *)context->metadata.sandbox_engine);
	free((void *)context->metadata.app_id);
	free((void *)context->metadata.instance_id);
	free(context);
}

const struct tp_wire_security_context *
tp_wire_client_security_context(const struct tp_wire_client *client) {
	return client->context ? &client->context->metadata : NULL;
}

uid_t tp_wire_client_uid(const struct tp_wire_client *client) {
	return client ? client->uid : (uid_t)-1;
}

void tp_wire_listener_stop(struct tp_wire_context *context) {
	tam_loop_t *loop = context->listener.display->loop;
	tam_loop_unwatch(loop, context->close_fd);
	tam_loop_unwatch(loop, context->listener.fd);
	*context->prev = context->next;
	if (context->next)
		context->next->prev = context->prev;
	context_close(context);
	tp_wire_context_unref(context);
}

bool tp_wire_listener_alive(struct tp_wire_context *context) {
	/* A listen fd can be dispatched before the close fd in the same turn.
	 * Check lifetime before accepting, independent of poll slot order. */
	struct pollfd close_fd = { .fd = context->close_fd };
	int result = poll(&close_fd, 1, 0);
	if (result == 0)
		return true;
	if (result < 0 && errno == EINTR)
		return false;
	tp_wire_listener_stop(context);
	return false;
}

static void on_close(int fd, unsigned events, void *data) {
	tp_wire_listener_stop(data);
}

static void commit_context(struct tp_wire_client *client,
						   struct tp_wire_context *context) {
	tam_loop_t *loop = client->display->loop;
	/* Zero interest observes hangup and error without waking for reads. */
	if (tam_loop_watch(loop, context->close_fd, 0, on_close, context) < 0) {
		tp_wire_nomem(client);
		return;
	}
	if (tam_loop_watch(loop, context->listener.fd, TAM_FD_READ, tp_wire_accept,
					   &context->listener) < 0) {
		tam_loop_unwatch(loop, context->close_fd);
		tp_wire_nomem(client);
		return;
	}
	context->committed = true;
	context->next = client->display->listeners;
	context->prev = &client->display->listeners;
	if (context->next)
		context->next->prev = &context->next;
	client->display->listeners = context;
	tp_wire_context_ref(context);
}

static void context_request(struct tp_wire_client *client,
							struct tam_wire_closure *request, void *data) {
	struct tp_wire_context *context = data;
	uint32_t id = request->object_id;
	if (request->opcode == 0) { /* destroy */
		tp_wire_resource_destroy(client, id);
		return;
	}
	if (context->committed) {
		tp_wire_error(client, id, CONTEXT_ALREADY_USED,
					  "security context is already committed");
		return;
	}
	if (request->opcode == 4) { /* commit */
		commit_context(client, context);
		return;
	}

	const char **field;
	switch (request->opcode) {
	case 1: field = &context->metadata.sandbox_engine; break;
	case 2: field = &context->metadata.app_id; break;
	default: field = &context->metadata.instance_id; break;
	}
	if (*field) {
		tp_wire_error(client, id, CONTEXT_ALREADY_SET, "metadata is already set");
		return;
	}
	*field = strdup(request->args[0].s);
	if (!*field)
		tp_wire_nomem(client);
}

static void context_destroy(void *data) {
	tp_wire_context_unref(data);
}

static const struct tp_wire_handlers context_handlers = {
	.request = context_request,
	.destroy = context_destroy,
};

static bool valid_listener(int fd) {
	struct sockaddr_un addr;
	socklen_t len = sizeof(addr);
	if (getsockname(fd, (struct sockaddr *)&addr, &len) < 0 ||
		addr.sun_family != AF_UNIX)
		return false;
	int type, listening;
	socklen_t optlen = sizeof(int);
	if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &optlen) < 0 ||
		type != SOCK_STREAM)
		return false;
	optlen = sizeof(int);
	if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &optlen) < 0 ||
		!listening)
		return false;

	/* The protocol hands over use of the descriptor. Nonblocking accept
	 * stays safe if a queued peer disconnects before the accept call. */
	int flags = fcntl(fd, F_GETFL);
	return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void manager_request(struct tp_wire_client *client,
							struct tam_wire_closure *request, void *data) {
	if (request->opcode == 0) { /* destroy */
		tp_wire_resource_destroy(client, request->object_id);
		return;
	}
	if (client->context) {
		tp_wire_error(client, request->object_id, MANAGER_NESTED,
					  "nested security contexts are forbidden");
		return;
	}
	if (!valid_listener(request->args[1].h)) {
		tp_wire_error(client, request->object_id, MANAGER_INVALID_LISTEN_FD,
					  "listen fd must be a listening Unix stream socket");
		return;
	}
	struct tp_wire_context *context = calloc(1, sizeof(*context));
	if (!context) {
		tp_wire_nomem(client);
		return;
	}
	context->listener = (struct tp_wire_listener){
		.display = client->display, .context = context,
		.fd = tam_wire_closure_take_fd(request, 1),
	};
	context->close_fd = tam_wire_closure_take_fd(request, 2);
	context->refs = 1;
	if (!tp_wire_resource_set(client, request->args[0].n, &context_handlers, context)) {
		tp_wire_context_unref(context);
		tp_wire_nomem(client);
	}
}

static const struct tp_wire_handlers manager_handlers = {
	.request = manager_request,
};

static void manager_bind(struct tp_wire_client *client, uint32_t id,
						 uint32_t version, void *data) {
	if (!tp_wire_resource_set(client, id, &manager_handlers, NULL))
		tp_wire_nomem(client);
}

bool tp_wire_security_init(struct tp_wire_display *display) {
	return tp_wire_global_add(display,
							  &tam_wire_wp_security_context_manager_v1_interface,
							  1, manager_bind, NULL, NULL) != 0;
}

void tp_wire_security_finish(struct tp_wire_display *display) {
	while (display->listeners)
		tp_wire_listener_stop(display->listeners);
}
