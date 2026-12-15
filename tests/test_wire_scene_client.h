/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libwayland-client driver for test_wire_scene, kept in its own TU:
 * wayland-client-protocol.h enumerators collide with the native
 * platform headers the server side of the test includes. */
#ifndef TP_TEST_WIRE_SCENE_CLIENT_H
#define TP_TEST_WIRE_SCENE_CLIENT_H

#include <stdbool.h>

struct ws_client;

struct ws_client_ops {
	void *data;
	/* Run one server loop pass; called by ws_client_sync. */
	void (*pump)(void *data);
	/* A client buffer was released by the server. */
	void (*on_release)(void *data);
};

struct ws_client *ws_client_connect(int fd, const struct ws_client_ops *ops);
bool ws_client_ready(struct ws_client *client);
void ws_client_sync(struct ws_client *client);
void ws_client_destroy(struct ws_client *client);

void *ws_client_create_surface(struct ws_client *client);
void ws_client_surface_destroy(void *surface);
void ws_client_surface_attach(void *surface, void *buffer);
void ws_client_surface_commit(void *surface);
void ws_client_surface_damage(void *surface, int x, int y, int w, int h);
void ws_client_surface_damage_buffer(void *surface, int x, int y, int w, int h);
void ws_client_surface_transform90(void *surface);
void ws_client_surface_transform_normal(void *surface);

void *ws_client_create_viewport(struct ws_client *client, void *surface);
void ws_client_viewport_destroy(void *viewport);
void ws_client_viewport_first(struct ws_client *client, void *surface, void *viewport);
void ws_client_viewport_set_destination(void *viewport, int w, int h);
void ws_client_viewport_unset_source(void *viewport);

struct ws_shm_buffers {
	void *shm;
	void *smaller;
	void *packed;
};

struct ws_shm_buffers ws_client_shm_buffers(struct ws_client *client, int fd);
void ws_client_buffer_destroy(void *buffer);

/* Create a DMA-BUF buffer from a 4x2 memfd and attach it to surface. */
void *ws_client_dmabuf_attach(struct ws_client *client, void *surface);

#endif
