/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "test_wire_scene_client.h"

#include <assert.h>
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "linux-dmabuf-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

struct ws_client {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wp_viewporter *viewporter;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	struct wl_registry *registry;
	struct ws_client_ops ops;
};

static void on_release(void *data, struct wl_buffer *buffer) {
	struct ws_client *c = data;
	(void)buffer;
	c->ops.on_release(c->ops.data);
}

static const struct wl_buffer_listener buffer_listener = {.release = on_release};

static void on_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct ws_client *c = data;
	if (strcmp(interface, "wl_compositor") == 0)
		c->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version);
	else if (strcmp(interface, "wl_shm") == 0)
		c->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (strcmp(interface, "wp_viewporter") == 0)
		c->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
	else if (strcmp(interface, "zwp_linux_dmabuf_v1") == 0)
		c->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, version);
}

static const struct wl_registry_listener registry_listener = {.global = on_global};

static void on_done(void *data, struct wl_callback *callback, uint32_t serial) {
	(void)serial;
	*(bool *)data = true;
	wl_callback_destroy(callback);
}

static const struct wl_callback_listener sync_listener = {.done = on_done};

struct ws_client *ws_client_connect(int fd, const struct ws_client_ops *ops) {
	struct ws_client *c = calloc(1, sizeof(*c));
	assert(c);
	c->ops = *ops;
	c->display = wl_display_connect_to_fd(fd);
	assert(c->display != NULL);
	c->registry = wl_display_get_registry(c->display);
	wl_registry_add_listener(c->registry, &registry_listener, c);
	ws_client_sync(c);
	return c;
}

bool ws_client_ready(struct ws_client *c) {
	return c->compositor && c->shm && c->viewporter && c->dmabuf;
}

void ws_client_sync(struct ws_client *c) {
	bool done = false;
	wl_callback_add_listener(wl_display_sync(c->display), &sync_listener, &done);
	for (unsigned i = 0; i < 100 && !done; i++) {
		assert(wl_display_flush(c->display) >= 0);
		c->ops.pump(c->ops.data);
		struct pollfd pfd = {wl_display_get_fd(c->display), POLLIN, 0};
		if (poll(&pfd, 1, 0) > 0)
			assert(wl_display_dispatch(c->display) >= 0);
	}
	assert(done);
}

void ws_client_destroy(struct ws_client *c) {
	wp_viewporter_destroy(c->viewporter);
	zwp_linux_dmabuf_v1_destroy(c->dmabuf);
	wl_shm_destroy(c->shm);
	wl_compositor_destroy(c->compositor);
	wl_registry_destroy(c->registry);
	wl_display_disconnect(c->display);
	free(c);
}

void *ws_client_create_surface(struct ws_client *c) {
	return wl_compositor_create_surface(c->compositor);
}

void ws_client_surface_destroy(void *surface) {
	wl_surface_destroy(surface);
}

void ws_client_surface_attach(void *surface, void *buffer) {
	wl_surface_attach(surface, buffer, 0, 0);
}

void ws_client_surface_commit(void *surface) {
	wl_surface_commit(surface);
}

void ws_client_surface_damage(void *surface, int x, int y, int w, int h) {
	wl_surface_damage(surface, x, y, w, h);
}

void ws_client_surface_damage_buffer(void *surface, int x, int y, int w, int h) {
	wl_surface_damage_buffer(surface, x, y, w, h);
}

void ws_client_surface_transform90(void *surface) {
	wl_surface_set_buffer_transform(surface, WL_OUTPUT_TRANSFORM_90);
}

void ws_client_surface_transform_normal(void *surface) {
	wl_surface_set_buffer_transform(surface, WL_OUTPUT_TRANSFORM_NORMAL);
}

void *ws_client_create_viewport(struct ws_client *c, void *surface) {
	return wp_viewporter_get_viewport(c->viewporter, surface);
}

void ws_client_viewport_destroy(void *viewport) {
	wp_viewport_destroy(viewport);
}

void ws_client_viewport_first(struct ws_client *c, void *surface, void *viewport) {
	wp_viewport_set_source(viewport, 0, wl_fixed_from_int(1),
		wl_fixed_from_int(1), wl_fixed_from_int(2));
	wp_viewport_set_destination(viewport, 5, 6);
	struct wl_region *input = wl_compositor_create_region(c->compositor);
	wl_region_add(input, 1, 1, 2, 3);
	wl_surface_set_input_region(surface, input);
	wl_region_destroy(input);
}

void ws_client_viewport_set_destination(void *viewport, int w, int h) {
	wp_viewport_set_destination(viewport, w, h);
}

void ws_client_viewport_unset_source(void *viewport) {
	wl_fixed_t unset = wl_fixed_from_int(-1);
	wp_viewport_set_source(viewport, unset, unset, unset, unset);
}

struct ws_shm_buffers ws_client_shm_buffers(struct ws_client *c, int fd) {
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, 48);
	struct ws_shm_buffers bufs = {
		.shm = wl_shm_pool_create_buffer(pool, 0, 4, 2, 24,
			WL_SHM_FORMAT_XRGB8888),
		.smaller = wl_shm_pool_create_buffer(pool, 0, 2, 2, 24,
			WL_SHM_FORMAT_XRGB8888),
		.packed = wl_shm_pool_create_buffer(pool, 0, 4, 3, 16,
			WL_SHM_FORMAT_XRGB8888),
	};
	wl_buffer_add_listener(bufs.shm, &buffer_listener, c);
	wl_shm_pool_destroy(pool);
	close(fd);
	return bufs;
}

void ws_client_buffer_destroy(void *buffer) {
	wl_buffer_destroy(buffer);
}

void *ws_client_dmabuf_attach(struct ws_client *c, void *surface) {
	int fd = memfd_create("scene-import", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 32) == 0);
	struct zwp_linux_buffer_params_v1 *params =
		zwp_linux_dmabuf_v1_create_params(c->dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0, 0, 16, 0, 0);
	struct wl_buffer *buf = zwp_linux_buffer_params_v1_create_immed(
		params, 4, 2, DRM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(fd);
	wl_buffer_add_listener(buf, &buffer_listener, c);
	wl_surface_attach(surface, buf, 0, 0);
	wl_surface_commit(surface);
	return buf;
}
