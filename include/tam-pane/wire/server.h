/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SERVER_H
#define TP_WIRE_SERVER_H

#include <sys/types.h>
#include <tam_loop.h>
#include <tam_wire.h>

struct tp_wire_display;
struct tp_wire_client;

enum tp_wire_role {
	TP_WIRE_ROLE_LOCKER = 1u << 0,
	TP_WIRE_ROLE_CAPTURE = 1u << 1,
};

struct tp_wire_security_context {
	const char *sandbox_engine;
	const char *app_id;
	const char *instance_id;
};

/* Single-threaded. The caller drives the loop and keeps it alive through
 * display destruction. Callbacks may send events and destroy resources. */
struct tp_wire_display *tp_wire_display_create(tam_loop_t *loop);
void tp_wire_display_destroy(struct tp_wire_display *display);
/* Called with the process ID of each program that connects to the public
 * socket (not a sandbox's), before its first request is read. */
void tp_wire_display_on_connect(struct tp_wire_display *display,
								void (*connected)(int pid, void *data), void *data);

/* Listen in XDG_RUNTIME_DIR. A NULL name selects a free name. The returned
 * name belongs to the display. A display can listen on one public socket. */
const char *tp_wire_display_listen(struct tp_wire_display *display,
								  const char *name);

/* Adopt a private connected AF_UNIX stream, consuming fd even on failure.
 * The compositor grants roles on this connection before it can enumerate
 * globals. Public and security-context sockets grant no roles. */
bool tp_wire_display_adopt(struct tp_wire_display *display, int fd,
						  unsigned roles);

bool tp_wire_display_has_locker(const struct tp_wire_display *);
void tp_wire_display_drop_locker(struct tp_wire_display *);

const struct tp_wire_security_context *
tp_wire_client_security_context(const struct tp_wire_client *client);
uid_t tp_wire_client_uid(const struct tp_wire_client *client);

struct tp_wire_handlers {
	void (*request)(struct tp_wire_client *, struct tam_wire_closure *, void *);
	void (*destroy)(void *);
};

/* Install handlers on a new object already inserted by libtam-wire.
 * Ownership of data passes to the resource on success. A destroy callback
 * runs both on explicit resource destruction and on client disconnect. */
bool tp_wire_resource_set(struct tp_wire_client *client, uint32_t id,
						  const struct tp_wire_handlers *handlers, void *data);
void tp_wire_resource_destroy(struct tp_wire_client *client, uint32_t id);
bool tp_wire_event(struct tp_wire_client *client, uint32_t id, uint16_t opcode,
				   const union tam_wire_arg *args, size_t count);
void tp_wire_error(struct tp_wire_client *client, uint32_t id, uint32_t code,
				   const char *message);

/* The bind callback runs after the object has been installed at id. A NULL
 * callback leaves it inert. The interface and bind data must remain valid
 * through retirement, which calls release(data) once if supplied.
 * Removal sends global_remove and preserves racing binds until the client
 * acknowledges or disconnects. Names are never reused within a display. */
uint32_t tp_wire_global_add(struct tp_wire_display *display,
							const struct tam_wire_interface *iface,
							uint32_t version,
							void (*bind)(struct tp_wire_client *, uint32_t id,
										 uint32_t version, void *data),
							void *data, void (*release)(void *));
void tp_wire_global_remove(struct tp_wire_display *display, uint32_t name);

#endif
