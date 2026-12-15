/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libwayland-client driver for test_scene_surface, kept in its own TU:
 * wayland-client headers collide with the native platform headers the
 * server side of the test includes. */
#ifndef TP_TEST_SCENE_SURFACE_CLIENT_H
#define TP_TEST_SCENE_SURFACE_CLIENT_H

#include <stdbool.h>

struct ss_client;

struct ss_client_ops {
	void *data;
	/* Run one server loop pass; called by ss_client_pump. */
	void (*pump)(void *data);
};

struct ss_client *ss_client_connect(int fd, const struct ss_client_ops *ops);
bool ss_client_ready(struct ss_client *client);
void ss_client_pump(struct ss_client *client);
void ss_client_destroy(struct ss_client *client);

void *ss_client_create_surface(struct ss_client *client);
void *ss_client_create_subsurface(struct ss_client *client, void *child,
	void *parent);
void ss_client_subsurface_set_position(void *subsurface, int x, int y);
void ss_client_subsurface_desync(void *subsurface);
void ss_client_subsurface_destroy(void *subsurface);
void *ss_client_make_buffer(struct ss_client *client, int w, int h);
void ss_client_surface_attach(void *surface, void *buffer);
void ss_client_surface_damage_buffer(void *surface, int x, int y, int w, int h);
void ss_client_surface_commit(void *surface);
void ss_client_surface_destroy(void *surface);
void ss_client_buffer_destroy(void *buffer);

#endif
