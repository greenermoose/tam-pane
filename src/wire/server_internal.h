/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_SERVER_INTERNAL_H
#define TP_WIRE_SERVER_INTERNAL_H

#include "tam-pane/wire/server.h"
struct tp_wire_surface_server;
struct tp_wire_output;
struct tp_wire_seat;
struct tp_wire_shell;
struct tp_wire_seat_resource;

struct tp_wire_listener {
	struct tp_wire_display *display;
	struct tp_wire_context *context;
	int fd;
};

struct tp_wire_resource {
	struct tp_wire_resource *next, **prev;
	const struct tp_wire_handlers *handlers;
	void *data;
	uint32_t id;
};

struct tp_wire_global {
	struct tp_wire_global *next;
	const struct tam_wire_interface *iface;
	void (*bind)(struct tp_wire_client *, uint32_t, uint32_t, void *);
	void (*release)(void *);
	void *data;
	uint32_t name, version;
	size_t pending;
	unsigned role;
	bool public, removed;
};

struct tp_wire_removal {
	struct tp_wire_removal *next;
	struct tp_wire_global *global;
	uint32_t registry;
};

#define TP_SURFACE_LIMIT 1024u
struct tp_wire_client {
	struct tp_wire_text_input *text_inputs;
	struct tp_wire_client *next, **prev, *shell_flush_next;
	struct tp_wire_display *display;
	struct tam_wire *wire;
	struct tp_wire_context *context;
	struct tp_wire_resource *resources;
	struct tp_wire_removal *removals;
	struct tp_wire_seat_resource *seats, *pointers, *keyboards;
	struct tp_wire_data_device *data_devices;
	uid_t uid;
	unsigned roles;
	unsigned surface_count, surface_updates;
	unsigned events;
	bool fatal, dead, dispatching;
};

struct tp_wire_display {
	struct tp_wire_ime *ime;
	struct tp_wire_surface_server *surface_server;
	struct tp_wire_output *outputs;
	struct tp_wire_output_control *output_control;
	struct tp_wire_seat *seat;
	struct tp_wire_data *data_device;
	struct tp_wire_shell *shell;
	struct tp_wire_layers *layers;
	struct tp_wire_desktop *desktop;
	struct tp_wire_lock_idle *lock_idle;
	struct tp_wire_capture_server *capture;
	uint32_t xdg_output_global;
	tam_loop_t *loop;
	void (*connected)(int pid, void *data);
	void *connected_data;
	struct tp_wire_client *clients;
	struct tp_wire_global *globals;
	struct tp_wire_context *listeners;
	struct tp_wire_listener socket;
	int lock_fd;
	char socket_name[108], socket_path[108];
	uid_t uid;
	uint32_t serial, global_name;
	uint64_t surface_identity, lock_token;
};

void tp_wire_client_flush_batch(struct tp_wire_client *);
void tp_wire_accept(int fd, unsigned events, void *data);
void tp_wire_nomem(struct tp_wire_client *client);
void tp_wire_registry_create(struct tp_wire_client *client, uint32_t id);
bool tp_wire_registry_init(struct tp_wire_display *display);
void tp_wire_registry_drop_client(struct tp_wire_client *client);
void tp_wire_registry_finish(struct tp_wire_display *display);

void tp_wire_seat_finish(struct tp_wire_display *);
void tp_wire_surface_server_finish(struct tp_wire_display *display);
bool tp_wire_security_init(struct tp_wire_display *display);
void tp_wire_security_finish(struct tp_wire_display *display);
void tp_wire_listener_stop(struct tp_wire_context *context);
bool tp_wire_listener_alive(struct tp_wire_context *context);
void tp_wire_context_ref(struct tp_wire_context *context);
void tp_wire_context_unref(struct tp_wire_context *context);

#endif
