/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "test_scene_surface_client.h"

#include <assert.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

struct ss_client {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_subcompositor *subcompositor;
	struct wl_shm *shm;
	struct ss_client_ops ops;
};

static void on_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct ss_client *c = data;
	(void)version;
	if (strcmp(interface, "wl_compositor") == 0)
		c->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
	else if (strcmp(interface, "wl_subcompositor") == 0)
		c->subcompositor = wl_registry_bind(registry, name, &wl_subcompositor_interface, 1);
	else if (strcmp(interface, "wl_shm") == 0)
		c->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
}

static void on_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = on_global,
	.global_remove = on_global_remove,
};

struct ss_client *ss_client_connect(int fd, const struct ss_client_ops *ops) {
	struct ss_client *c = calloc(1, sizeof(*c));
	assert(c);
	c->ops = *ops;
	c->display = wl_display_connect_to_fd(fd);
	assert(c->display != NULL);
	struct wl_registry *registry = wl_display_get_registry(c->display);
	wl_registry_add_listener(registry, &registry_listener, c);
	for (int i = 0; i < 6; i++)
		ss_client_pump(c);
	wl_registry_destroy(registry);
	return c;
}

bool ss_client_ready(struct ss_client *c) {
	return c->compositor && c->subcompositor && c->shm;
}

void ss_client_pump(struct ss_client *c) {
	assert(wl_display_flush(c->display) >= 0);
	c->ops.pump(c->ops.data);
	struct pollfd pfd = {wl_display_get_fd(c->display), POLLIN, 0};
	while (wl_display_prepare_read(c->display) != 0)
		wl_display_dispatch_pending(c->display);
	if (poll(&pfd, 1, 0) > 0)
		assert(wl_display_read_events(c->display) >= 0);
	else
		wl_display_cancel_read(c->display);
	wl_display_dispatch_pending(c->display);
}

void ss_client_destroy(struct ss_client *c) {
	wl_subcompositor_destroy(c->subcompositor);
	wl_compositor_destroy(c->compositor);
	wl_shm_destroy(c->shm);
	wl_display_disconnect(c->display);
	free(c);
}

void *ss_client_create_surface(struct ss_client *c) {
	return wl_compositor_create_surface(c->compositor);
}

void *ss_client_create_subsurface(struct ss_client *c, void *child, void *parent) {
	(void)c;
	return wl_subcompositor_get_subsurface(c->subcompositor, child, parent);
}

void ss_client_subsurface_set_position(void *subsurface, int x, int y) {
	wl_subsurface_set_position(subsurface, x, y);
}

void ss_client_subsurface_desync(void *subsurface) {
	wl_subsurface_set_desync(subsurface);
}

void ss_client_subsurface_destroy(void *subsurface) {
	wl_subsurface_destroy(subsurface);
}

void *ss_client_make_buffer(struct ss_client *c, int w, int h) {
	int fd = memfd_create("tp-test", MFD_CLOEXEC);
	assert(fd >= 0);
	size_t size = (size_t)w * (size_t)h * 4;
	assert(ftruncate(fd, (off_t)size) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, (int32_t)size);
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buf;
}

void ss_client_surface_attach(void *surface, void *buffer) {
	wl_surface_attach(surface, buffer, 0, 0);
}

void ss_client_surface_damage_buffer(void *surface, int x, int y, int w, int h) {
	wl_surface_damage_buffer(surface, x, y, w, h);
}

void ss_client_surface_commit(void *surface) {
	wl_surface_commit(surface);
}

void ss_client_surface_destroy(void *surface) {
	wl_surface_destroy(surface);
}

void ss_client_buffer_destroy(void *buffer) {
	wl_buffer_destroy(buffer);
}
