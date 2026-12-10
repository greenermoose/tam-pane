/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TEST_WIRE_SHELL_CLIENT_H
#define TEST_WIRE_SHELL_CLIENT_H

#include "wire_seat_client.h"
#include "xdg-shell-client-protocol.h"
#include <sys/mman.h>
#include <unistd.h>

struct shell_client {
	struct wire_peer peer;
	struct wl_shm *shm;
	struct xdg_wm_base *wm;
	uint32_t version;
};

struct shell_window {
	struct wl_surface *surface;
	struct xdg_surface *xdg;
	struct xdg_toplevel *toplevel;
	uint32_t serial, count, role_count, states;
	int32_t width, height;
	uint64_t trace;
	unsigned capabilities, bounds, closed, events;
};

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_listener = {.ping = wm_ping};

static inline void shell_global(struct shell_client *c, struct wl_registry *r,
	uint32_t name, const char *interface, uint32_t version) {
	seat_global(&c->peer, r, name, interface, version);
	if (!strcmp(interface, "xdg_wm_base")) {
		assert(version >= c->version);
		c->wm = wl_registry_bind(r, name, &xdg_wm_base_interface, c->version);
		xdg_wm_base_add_listener(c->wm, &wm_listener, c);
	} else if (!strcmp(interface, "wl_shm")) {
		c->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	}
}

static inline void shell_trace(struct shell_window *w, uint32_t value) {
	w->trace = (w->trace ^ value) * UINT64_C(1099511628211);
	w->events++;
}

static void shell_configure(void *data, struct xdg_surface *surface, uint32_t serial) {
	struct shell_window *w = data;
	assert(serial);
	w->serial = serial;
	++w->count;
	shell_trace(w, 1);
}

static void top_configure(void *data, struct xdg_toplevel *top, int32_t width, int32_t height,
	struct wl_array *states) {
	struct shell_window *w = data;
	++w->role_count;
	w->width = width;
	w->height = height;
	w->states = 0;
	uint32_t *state;
	wl_array_for_each(state, states) {
		assert(*state <= XDG_TOPLEVEL_STATE_CONSTRAINED_BOTTOM && *state > 0);
		w->states |= 1u << *state;
	}
	shell_trace(w, 2);
	shell_trace(w, width);
	shell_trace(w, height);
	shell_trace(w, w->states);
}

static void top_close(void *data, struct xdg_toplevel *top) {
	++((struct shell_window *)data)->closed;
}

static void top_bounds(void *data, struct xdg_toplevel *top, int32_t width, int32_t height) {
	++((struct shell_window *)data)->bounds;
}

static void top_caps(void *data, struct xdg_toplevel *top, struct wl_array *caps) {
	++((struct shell_window *)data)->capabilities;
}

static const struct xdg_surface_listener shell_listener = {.configure = shell_configure};
static const struct xdg_toplevel_listener top_listener = {
	.configure = top_configure, .close = top_close, .configure_bounds = top_bounds,
	.wm_capabilities = top_caps,
};

static inline void shell_window_make(struct shell_client *c, struct shell_window *w) {
	w->surface = wl_compositor_create_surface(c->peer.compositor);
	w->xdg = xdg_wm_base_get_xdg_surface(c->wm, w->surface);
	xdg_surface_add_listener(w->xdg, &shell_listener, w);
}

static inline void shell_toplevel_make(struct shell_client *c, struct shell_window *w) {
	shell_window_make(c, w);
	w->toplevel = xdg_surface_get_toplevel(w->xdg);
	xdg_toplevel_add_listener(w->toplevel, &top_listener, w);
}

static inline void shell_toplevel_destroy(struct shell_window *w) {
	xdg_toplevel_destroy(w->toplevel);
	xdg_surface_destroy(w->xdg);
	wl_surface_destroy(w->surface);
}

static inline struct wl_buffer *shell_buffer(struct shell_client *c) {
	int fd = memfd_create("shell-test", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 4096) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, 4096);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, 32, 32, 128, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

#endif
