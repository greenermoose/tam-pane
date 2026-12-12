/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Minimal xdg-shell client for smoke-headless.sh "windows" check.
 * Maps one toplevel (app_id tam-pane-smoke), holds it for SECONDS (default 5),
 * then exits. No PTY — safe under agent sandboxes that lack /dev/ptmx.
 *
 * With --paced it behaves like Chromium and Electron: it maps a buffer of
 * its own size (64x48), and from then on draws and acks a configure only
 * inside a wl_surface.frame callback. A compositor that withholds frame
 * callbacks from a window whose content it has not shown yet starves it,
 * and the window stays empty (tam-pane 0.8.29, B50). It prints
 * "smoke-xdg-client: paced ok WxH" and exits 0 once it has drawn the size
 * the compositor configured; otherwise it exits 2 at the deadline.
 */
#define _POSIX_C_SOURCE 200809L
#include "xdg-shell-client-protocol.h"
#include <fcntl.h>
#include <poll.h>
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
	/* --paced state */
	bool paced, mapped, frame_pending, done;
	uint32_t pending_serial;
	int32_t pending_w, pending_h;
	struct wl_buffer *sized;
};

static struct wl_buffer *make_buffer(struct wl_shm *shm, int32_t width,
	int32_t height);
static void paced_draw(struct client *c, int32_t w, int32_t h);
static const struct wl_callback_listener paced_frame_listener;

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
	if (c->paced) {
		/* After the first map, only a frame callback may ack and draw. */
		c->pending_serial = serial;
		if (c->mapped) {
			/* Idle: ask for the next frame without drawing yet. */
			if (!c->frame_pending) {
				struct wl_callback *cb = wl_surface_frame(c->surface);
				wl_callback_add_listener(cb, &paced_frame_listener, c);
				c->frame_pending = true;
				wl_surface_commit(c->surface);
			}
			return;
		}
		xdg_surface_ack_configure(xdg_surface, serial);
		c->pending_serial = 0;
		paced_draw(c, 64, 48);
		c->mapped = c->configured = true;
		return;
	}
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
	struct client *c = data;
	(void)toplevel;
	(void)states;
	c->pending_w = width;
	c->pending_h = height;
}

static void paced_frame_done(void *data, struct wl_callback *cb,
	uint32_t time) {
	(void)time;
	struct client *c = data;
	wl_callback_destroy(cb);
	c->frame_pending = false;
	if (!c->pending_serial)
		return;
	xdg_surface_ack_configure(c->xdg_surface, c->pending_serial);
	c->pending_serial = 0;
	int32_t w = c->pending_w > 0 ? c->pending_w : 64;
	int32_t h = c->pending_h > 0 ? c->pending_h : 48;
	paced_draw(c, w, h);
	if (c->pending_w > 0 && c->pending_h > 0 && !c->done) {
		c->done = true;
		fprintf(stderr, "smoke-xdg-client: paced ok %dx%d\n", w, h);
	}
}

static const struct wl_callback_listener paced_frame_listener = {
	.done = paced_frame_done,
};

/* Attach a fresh WxH buffer, ask for a frame callback and commit. */
static void paced_draw(struct client *c, int32_t w, int32_t h) {
	if (c->sized)
		wl_buffer_destroy(c->sized);
	c->sized = make_buffer(c->shm, w, h);
	if (!c->sized) {
		c->running = false;
		return;
	}
	wl_surface_attach(c->surface, c->sized, 0, 0);
	wl_surface_damage_buffer(c->surface, 0, 0, w, h);
	struct wl_callback *cb = wl_surface_frame(c->surface);
	wl_callback_add_listener(cb, &paced_frame_listener, c);
	c->frame_pending = true;
	wl_surface_commit(c->surface);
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

static struct wl_buffer *make_buffer(struct wl_shm *shm, int32_t width,
	int32_t height) {
	const int32_t stride = width * 4;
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
	bool paced = false;
	int arg = 1;
	if (arg < argc && strcmp(argv[arg], "--paced") == 0) {
		paced = true;
		arg++;
	}
	if (arg < argc) {
		hold_s = atoi(argv[arg]);
		if (hold_s <= 0)
			hold_s = 5;
	}

	struct client c = { .running = true, .paced = paced };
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

	c.buffer = make_buffer(c.shm, 64, 64);
	if (!c.buffer) {
		fprintf(stderr, "smoke-xdg-client: cannot create SHM buffer\n");
		return 1;
	}

	c.surface = wl_compositor_create_surface(c.compositor);
	c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
	xdg_surface_add_listener(c.xdg_surface, &xdg_surface_listener, &c);
	c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
	xdg_toplevel_add_listener(c.toplevel, &toplevel_listener, &c);
	xdg_toplevel_set_app_id(c.toplevel,
		paced ? "tam-pane-smoke-paced" : "tam-pane-smoke");
	xdg_toplevel_set_title(c.toplevel, "smoke-xdg-client");
	wl_surface_commit(c.surface);

	struct timespec deadline;
	clock_gettime(CLOCK_MONOTONIC, &deadline);
	deadline.tv_sec += hold_s;

	/* Poll with a timeout so the deadline holds even when the compositor
	 * sends nothing (a starved paced client gets no events at all). */
	struct pollfd pfd = {.fd = wl_display_get_fd(c.display), .events = POLLIN};
	while (c.running) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		long left_ms = (deadline.tv_sec - now.tv_sec) * 1000L +
			(deadline.tv_nsec - now.tv_nsec) / 1000000L;
		if (left_ms <= 0)
			break;
		while (wl_display_prepare_read(c.display) != 0)
			if (wl_display_dispatch_pending(c.display) < 0)
				goto out;
		if (wl_display_flush(c.display) < 0) {
			wl_display_cancel_read(c.display);
			break;
		}
		if (poll(&pfd, 1, (int)left_ms) > 0) {
			if (wl_display_read_events(c.display) < 0)
				break;
		} else {
			wl_display_cancel_read(c.display);
		}
		if (wl_display_dispatch_pending(c.display) < 0)
			break;
	}
out:
	if (paced && !c.done)
		fprintf(stderr, "smoke-xdg-client: paced starved: no frame callback "
			"after map, configure %dx%d never drawn\n", c.pending_w, c.pending_h);

	if (c.toplevel)
		xdg_toplevel_destroy(c.toplevel);
	if (c.xdg_surface)
		xdg_surface_destroy(c.xdg_surface);
	if (c.surface)
		wl_surface_destroy(c.surface);
	if (c.buffer)
		wl_buffer_destroy(c.buffer);
	if (c.sized)
		wl_buffer_destroy(c.sized);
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
	if (paced)
		return c.done ? 0 : 2;
	return c.configured ? 0 : 1;
}
