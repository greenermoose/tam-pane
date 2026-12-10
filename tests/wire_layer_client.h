/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TEST_WIRE_LAYER_CLIENT_H
#define TEST_WIRE_LAYER_CLIENT_H

#include "wire_shell_client.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

struct layer_client {
	struct shell_client shell;
	struct zwlr_layer_shell_v1 *manager;
	struct wl_output *outputs[2];
	unsigned output_count;
	uint32_t version;
};

struct panel {
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *role;
	uint32_t serial, width, height;
	unsigned count, closed;
};

static void layer_global(void *data, struct wl_registry *r, uint32_t name,
	const char *iface, uint32_t version) {
	struct layer_client *c = data;
	shell_global(&c->shell, r, name, iface, version);
	if (!strcmp(iface, "zwlr_layer_shell_v1")) {
		assert(version == 4);
		c->manager = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, c->version);
	} else if (!strcmp(iface, "wl_output") && c->output_count < 2) {
		c->outputs[c->output_count++] = wl_registry_bind(r, name, &wl_output_interface, 1);
	}
}
static void layer_global_removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener layer_globals = {layer_global, layer_global_removed};

static void panel_configure(void *data, struct zwlr_layer_surface_v1 *role,
	uint32_t serial, uint32_t width, uint32_t height) {
	struct panel *p = data;
	assert(serial);
	p->serial = serial;
	p->width = width;
	p->height = height;
	p->count++;
}

static void panel_closed(void *data, struct zwlr_layer_surface_v1 *role) {
	++((struct panel *)data)->closed;
}

static const struct zwlr_layer_surface_v1_listener panel_listener = {panel_configure, panel_closed};

static inline void panel_make(struct layer_client *c, struct panel *p,
	struct wl_output *output, uint32_t layer, const char *name) {
	p->surface = wl_compositor_create_surface(c->shell.peer.compositor);
	p->role = zwlr_layer_shell_v1_get_layer_surface(c->manager, p->surface, output, layer, name);
	zwlr_layer_surface_v1_add_listener(p->role, &panel_listener, p);
}

static inline void panel_attach(struct panel *p, struct wl_buffer *buffer) {
	zwlr_layer_surface_v1_ack_configure(p->role, p->serial);
	wl_surface_attach(p->surface, buffer, 0, 0);
	wl_surface_commit(p->surface);
}

static inline void panel_destroy_local(struct panel *p) {
	wl_proxy_destroy((struct wl_proxy *)p->role);
	wl_proxy_destroy((struct wl_proxy *)p->surface);
}

static inline void layer_client_connect(struct layer_client *c, int fd, uint32_t version) {
	c->version = version;
	c->shell.version = 5;
	c->shell.peer.version = 8;
	c->shell.peer.display = wl_display_connect_to_fd(fd);
	assert(c->shell.peer.display);
	c->shell.peer.registry = wl_display_get_registry(c->shell.peer.display);
	wl_registry_add_listener(c->shell.peer.registry, &layer_globals, c);
}

static inline void layer_client_disconnect(struct layer_client *c) {
	for (unsigned i = 0; i < c->output_count; ++i)
		wl_proxy_destroy((struct wl_proxy *)c->outputs[i]);
	if (c->manager)
		wl_proxy_destroy((struct wl_proxy *)c->manager);
	if (c->shell.wm)
		wl_proxy_destroy((struct wl_proxy *)c->shell.wm);
	if (c->shell.peer.seat)
		wl_proxy_destroy((struct wl_proxy *)c->shell.peer.seat);
	wl_proxy_destroy((struct wl_proxy *)c->shell.shm);
	wl_proxy_destroy((struct wl_proxy *)c->shell.peer.compositor);
	wl_registry_destroy(c->shell.peer.registry);
	wl_display_disconnect(c->shell.peer.display);
}

#endif
