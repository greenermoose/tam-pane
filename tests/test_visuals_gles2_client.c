/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "test_visuals_gles2_client.h"
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

struct vg_client {
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surf;
	struct xdg_toplevel *toplevel;
	struct wl_surface *panel_surface;
	struct zwlr_layer_surface_v1 *panel_layer;
	struct wl_buffer *buffers[8];
	size_t buffer_count;
	struct vg_client_state st;
};

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls,
			    uint32_t serial, uint32_t w, uint32_t h) {
	struct vg_client *vc = data;
	(void)w;
	(void)h;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	vc->st.panel_configured = true;
}
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	(void)data;
	(void)ls;
}
static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = layer_closed,
};

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	(void)data;
	xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = {.ping = wm_ping};

static void xdg_surf_configure(void *data, struct xdg_surface *xs,
			       uint32_t serial) {
	struct vg_client *vc = data;
	xdg_surface_ack_configure(xs, serial);
	vc->st.configured = true;
	if (vc->surface)
		wl_surface_commit(vc->surface);
}
static const struct xdg_surface_listener xdg_surf_listener = {
	.configure = xdg_surf_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *tl, int32_t w,
			       int32_t h, struct wl_array *states) {
	(void)data;
	(void)tl;
	(void)w;
	(void)h;
	(void)states;
}
static void toplevel_close(void *data, struct xdg_toplevel *tl) {
	(void)data;
	(void)tl;
}
static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
};

static void reg_global(void *data, struct wl_registry *reg, uint32_t name,
		       const char *iface, uint32_t ver) {
	struct vg_client *vc = data;
	(void)ver;
	if (strcmp(iface, wl_compositor_interface.name) == 0)
		vc->comp = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
	else if (strcmp(iface, wl_shm_interface.name) == 0)
		vc->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
	else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		vc->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(vc->wm_base, &wm_listener, vc);
	} else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
		vc->layer_shell =
			wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, 1);
		vc->st.has_layer_shell = true;
	}
}
static void reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
	(void)data;
	(void)reg;
	(void)name;
}
static const struct wl_registry_listener reg_listener = {
	.global = reg_global,
	.global_remove = reg_remove,
};

struct vg_client *vg_client_connect(const char *socket) {
	struct vg_client *vc = calloc(1, sizeof(*vc));
	if (!vc)
		return NULL;
	vc->dpy = wl_display_connect(socket);
	if (!vc->dpy) {
		free(vc);
		return NULL;
	}
	vc->reg = wl_display_get_registry(vc->dpy);
	wl_registry_add_listener(vc->reg, &reg_listener, vc);
	return vc;
}

const struct vg_client_state *vg_client_state(const struct vg_client *vc) {
	return &vc->st;
}

void vg_client_pump(struct vg_client *vc) {
	if (!vc || !vc->dpy)
		return;
	wl_display_flush(vc->dpy);
	wl_display_dispatch_pending(vc->dpy);
	struct pollfd pfd = {
		.fd = wl_display_get_fd(vc->dpy),
		.events = POLLIN,
	};
	if (poll(&pfd, 1, 2) > 0)
		wl_display_dispatch(vc->dpy);
	vc->st.ready = vc->comp && vc->shm && vc->wm_base;
}

void *vg_client_window_surface(struct vg_client *vc) {
	return vc->surface;
}

void *vg_client_create_window(struct vg_client *vc) {
	vc->surface = wl_compositor_create_surface(vc->comp);
	vc->xdg_surf = xdg_wm_base_get_xdg_surface(vc->wm_base, vc->surface);
	xdg_surface_add_listener(vc->xdg_surf, &xdg_surf_listener, vc);
	vc->toplevel = xdg_surface_get_toplevel(vc->xdg_surf);
	xdg_toplevel_add_listener(vc->toplevel, &toplevel_listener, vc);
	wl_surface_commit(vc->surface);
	return vc->surface;
}

void vg_client_create_panel(struct vg_client *vc) {
	vc->panel_surface = wl_compositor_create_surface(vc->comp);
	vc->panel_layer = zwlr_layer_shell_v1_get_layer_surface(
		vc->layer_shell, vc->panel_surface, NULL,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP, "test-panel");
	zwlr_layer_surface_v1_set_size(vc->panel_layer, 640, 40);
	zwlr_layer_surface_v1_set_anchor(vc->panel_layer,
					 ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
						 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
						 ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_add_listener(vc->panel_layer, &layer_listener, vc);
	wl_surface_commit(vc->panel_surface);
}

void *vg_client_panel_surface(struct vg_client *vc) {
	return vc->panel_surface;
}

void *vg_client_make_buffer(struct vg_client *vc, int w, int h,
			    uint32_t pixel, enum vg_shm_format fmt) {
	int stride = w * 4;
	size_t size = (size_t)stride * (size_t)h;
	int fd = memfd_create("tp-vis-test", MFD_CLOEXEC);
	if (fd < 0)
		return NULL;
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return NULL;
	}
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
		px[i] = pixel;
	munmap(px, size);

	struct wl_shm_pool *pool = wl_shm_create_pool(vc->shm, fd, (int32_t)size);
	struct wl_buffer *buf =
		wl_shm_pool_create_buffer(pool, 0, w, h, stride, (uint32_t)fmt);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (buf && vc->buffer_count < 8)
		vc->buffers[vc->buffer_count++] = buf;
	return buf;
}

void vg_client_surface_attach(void *surface, void *buffer) {
	wl_surface_attach(surface, buffer, 0, 0);
}

void vg_client_surface_damage_buffer(void *surface, int x, int y, int w, int h) {
	wl_surface_damage_buffer(surface, x, y, w, h);
}

void vg_client_surface_commit(void *surface) {
	wl_surface_commit(surface);
}

void vg_client_destroy(struct vg_client *vc) {
	if (!vc)
		return;
	for (size_t i = 0; i < vc->buffer_count; i++)
		wl_buffer_destroy(vc->buffers[i]);
	if (vc->panel_layer)
		zwlr_layer_surface_v1_destroy(vc->panel_layer);
	if (vc->panel_surface)
		wl_surface_destroy(vc->panel_surface);
	if (vc->layer_shell)
		zwlr_layer_shell_v1_destroy(vc->layer_shell);
	if (vc->toplevel)
		xdg_toplevel_destroy(vc->toplevel);
	if (vc->xdg_surf)
		xdg_surface_destroy(vc->xdg_surf);
	if (vc->surface)
		wl_surface_destroy(vc->surface);
	if (vc->wm_base)
		xdg_wm_base_destroy(vc->wm_base);
	if (vc->shm)
		wl_shm_destroy(vc->shm);
	if (vc->comp)
		wl_compositor_destroy(vc->comp);
	if (vc->reg)
		wl_registry_destroy(vc->reg);
	if (vc->dpy)
		wl_display_disconnect(vc->dpy);
	free(vc);
}
