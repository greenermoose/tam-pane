/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Minimal xdg-shell client for smoke-headless.sh "windows" check.
 * Maps one toplevel (app_id tam-pane-smoke), holds it for SECONDS (default 5),
 * then exits. No PTY — safe under agent sandboxes that lack /dev/ptmx.
 */
#define _POSIX_C_SOURCE 200809L
#include "xdg-shell-client-protocol.h"
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

struct client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffer;
	bool configured;
	bool running;
};

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	(void)data;
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_listener = {
	.ping = wm_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface,
	uint32_t serial) {
	struct client *c = data;
	xdg_surface_ack_configure(xdg_surface, serial);
	wl_surface_attach(c->surface, c->buffer, 0, 0);
	wl_surface_damage_buffer(c->surface, 0, 0, 64, 64);
	wl_surface_commit(c->surface);
	c->configured = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
	int32_t width, int32_t height, struct wl_array *states) {
	(void)data;
	(void)toplevel;
	(void)width;
	(void)height;
	(void)states;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {
	(void)toplevel;
	struct client *c = data;
	c->running = false;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *iface, uint32_t version) {
	struct client *c = data;
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		uint32_t ver = version < 4 ? version : 4;
		c->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, ver);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		c->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		uint32_t ver = version < 2 ? version : 2;
		c->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface,
			ver);
		xdg_wm_base_add_listener(c->wm_base, &wm_listener, c);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
	uint32_t name) {
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static struct wl_buffer *make_buffer(struct wl_shm *shm) {
	const int32_t width = 64, height = 64, stride = width * 4;
	const size_t size = (size_t)stride * (size_t)height;
	char path[] = "/tmp/tam-pane-smoke-xdg-XXXXXX";
	int fd = mkstemp(path);
	if (fd < 0)
		return NULL;
	unlink(path);
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	memset(data, 0x40, size);
	munmap(data, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		stride, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buffer;
}

int main(int argc, char **argv) {
	int hold_s = 5;
	if (argc >= 2) {
		hold_s = atoi(argv[1]);
		if (hold_s <= 0)
			hold_s = 5;
	}

	struct client c = { .running = true };
	c.display = wl_display_connect(NULL);
	if (!c.display) {
		fprintf(stderr, "smoke-xdg-client: cannot connect to Wayland\n");
		return 1;
	}
	c.registry = wl_display_get_registry(c.display);
	wl_registry_add_listener(c.registry, &registry_listener, &c);
	wl_display_roundtrip(c.display);
	if (!c.compositor || !c.shm || !c.wm_base) {
		fprintf(stderr, "smoke-xdg-client: missing compositor/shm/xdg_wm_base\n");
		return 1;
	}

	c.buffer = make_buffer(c.shm);
	if (!c.buffer) {
		fprintf(stderr, "smoke-xdg-client: cannot create SHM buffer\n");
		return 1;
	}

	c.surface = wl_compositor_create_surface(c.compositor);
	c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
	xdg_surface_add_listener(c.xdg_surface, &xdg_surface_listener, &c);
	c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
	xdg_toplevel_add_listener(c.toplevel, &toplevel_listener, &c);
	xdg_toplevel_set_app_id(c.toplevel, "tam-pane-smoke");
	xdg_toplevel_set_title(c.toplevel, "smoke-xdg-client");
	wl_surface_commit(c.surface);

	struct timespec deadline;
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	deadline.tv_sec += hold_s;

	while (c.running) {
		if (wl_display_dispatch(c.display) < 0)
			break;
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (now.tv_sec > deadline.tv_sec ||
			(now.tv_sec == deadline.tv_sec && now.tv_nsec >= deadline.tv_nsec))
			break;
	}

	if (c.toplevel)
		xdg_toplevel_destroy(c.toplevel);
	if (c.xdg_surface)
		xdg_surface_destroy(c.xdg_surface);
	if (c.surface)
		wl_surface_destroy(c.surface);
	if (c.buffer)
		wl_buffer_destroy(c.buffer);
	if (c.wm_base)
		xdg_wm_base_destroy(c.wm_base);
	if (c.shm)
		wl_shm_destroy(c.shm);
	if (c.compositor)
		wl_compositor_destroy(c.compositor);
	if (c.registry)
		wl_registry_destroy(c.registry);
	wl_display_flush(c.display);
	wl_display_disconnect(c.display);
	return c.configured ? 0 : 1;
}
