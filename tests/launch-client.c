/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * A program for tests/launch.lua to launch. It waits, then opens one window
 * that draws the size it is told.
 *
 *   --fork            run on in a child, as some launchers do
 *   --start MS        wait before connecting, as a slow program loads
 *   --draw MS         wait between asking for a window and drawing it
 *   --hold MS         how long the window stays (default: until closed)
 *   --app-id ID       default launch-client
 *   --fixed W H       a window that cannot be resized
 *   --lose            first open a window that goes away without drawing
 *   --no-window       only connect
 *   --serve new|old   when a launch ID arrives on stdin, open another window
 *                     or use this one, and activate it with the ID
 *   --spawn-stdin     read shell command lines from stdin and run as children
 */
#define _GNU_SOURCE
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

struct window {
	struct wl_surface *surface;
	struct xdg_surface *xdg;
	struct xdg_toplevel *top;
	int w, h;
	bool ready;
};

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *base;
static struct xdg_activation_v1 *activation;
static bool running = true;
static int fixed_w, fixed_h;
static const char *app_id = "launch-client";

static void nap(int ms) {
	struct timespec t = {ms / 1000, (ms % 1000) * 1000000L};
	nanosleep(&t, NULL);
}

static void draw(struct window *win) {
	int w = win->w > 0 ? win->w : 300, h = win->h > 0 ? win->h : 200;
	if (fixed_w)
		w = fixed_w, h = fixed_h;
	size_t size = (size_t)w * (size_t)h * 4;
	int fd = memfd_create("launch-client", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)size) < 0)
		exit(1);
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	for (size_t i = 0; px != MAP_FAILED && i < size / 4; i++)
		px[i] = 0xFF2040C0u;
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
		WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_surface_attach(win->surface, buffer, 0, 0);
	wl_surface_damage_buffer(win->surface, 0, 0, w, h);
	wl_surface_commit(win->surface);
	printf("drew %dx%d\n", w, h);
	fflush(stdout);
}

static bool drawing;
static void configure(void *data, struct xdg_surface *xdg, uint32_t serial) {
	struct window *win = data;
	xdg_surface_ack_configure(xdg, serial);
	win->ready = true;
	if (drawing)
		draw(win);
}
static const struct xdg_surface_listener surface_listener = {configure};

static void top_configure(void *data, struct xdg_toplevel *top, int32_t w,
						  int32_t h, struct wl_array *states) {
	(void)top, (void)states;
	struct window *win = data;
	win->w = w;
	win->h = h;
}
static void top_close(void *data, struct xdg_toplevel *top) {
	(void)data, (void)top;
	running = false;
}
static const struct xdg_toplevel_listener top_listener = {
	.configure = top_configure, .close = top_close};

static void ping(void *data, struct xdg_wm_base *b, uint32_t serial) {
	(void)data;
	xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener base_listener = {ping};

static void global(void *data, struct wl_registry *r, uint32_t name,
				   const char *iface, uint32_t version) {
	(void)data, (void)version;
	if (!strcmp(iface, wl_compositor_interface.name))
		compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_activation_v1_interface.name))
		activation = wl_registry_bind(r, name, &xdg_activation_v1_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) {
		base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(base, &base_listener, NULL);
	}
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name) {
	(void)data, (void)r, (void)name;
}
static const struct wl_registry_listener registry_listener = {global, global_remove};

static void open_window(struct window *win, const char *title) {
	win->surface = wl_compositor_create_surface(compositor);
	win->xdg = xdg_wm_base_get_xdg_surface(base, win->surface);
	xdg_surface_add_listener(win->xdg, &surface_listener, win);
	win->top = xdg_surface_get_toplevel(win->xdg);
	xdg_toplevel_add_listener(win->top, &top_listener, win);
	xdg_toplevel_set_app_id(win->top, app_id);
	xdg_toplevel_set_title(win->top, title);
	if (fixed_w) {
		xdg_toplevel_set_min_size(win->top, fixed_w, fixed_h);
		xdg_toplevel_set_max_size(win->top, fixed_w, fixed_h);
	}
	wl_surface_commit(win->surface);
}

static void close_window(struct window *win) {
	xdg_toplevel_destroy(win->top);
	xdg_surface_destroy(win->xdg);
	wl_surface_destroy(win->surface);
	*win = (struct window){0};
}

int main(int argc, char **argv) {
	int start = 0, draw_after = 0, hold = -1;
	bool forks = false, no_window = false, lose = false, spawn_stdin = false;
	const char *serve = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--fork"))
			forks = true;
		else if (!strcmp(argv[i], "--no-window"))
			no_window = true;
		else if (!strcmp(argv[i], "--lose"))
			lose = true;
		else if (!strcmp(argv[i], "--spawn-stdin"))
			spawn_stdin = true;
		else if (i + 1 >= argc)
			return 2;
		else if (!strcmp(argv[i], "--start"))
			start = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--draw"))
			draw_after = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hold"))
			hold = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--app-id"))
			app_id = argv[++i];
		else if (!strcmp(argv[i], "--serve"))
			serve = argv[++i];
		else if (!strcmp(argv[i], "--fixed") && i + 2 < argc) {
			fixed_w = atoi(argv[++i]);
			fixed_h = atoi(argv[++i]);
		} else
			return 2;
	}
	if (forks && fork() != 0)
		return 0;
	nap(start);
	struct wl_display *display = wl_display_connect(NULL);
	if (!display)
		return 1;
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !base || !activation)
		return 1;
	struct window win = {0}, other = {0};
	if (lose) {
		open_window(&win, "lost");
		wl_display_roundtrip(display);
		nap(100);
		close_window(&win);
		wl_display_roundtrip(display);
		nap(100);
	}
	if (!no_window) {
		open_window(&win, "launch-client");
		while (!win.ready && wl_display_dispatch(display) >= 0)
			;
		nap(draw_after);
		drawing = true;
		draw(&win);
	}
	if (spawn_stdin)
		signal(SIGCHLD, SIG_IGN);
	struct pollfd fds[2] = {{wl_display_get_fd(display), POLLIN, 0},
		{(serve || spawn_stdin) ? STDIN_FILENO : -1, POLLIN, 0}};
	while (running) {
		wl_display_dispatch_pending(display);
		wl_display_flush(display);
		int n = poll(fds, 2, hold);
		if (n <= 0)
			break;
		if (fds[0].revents && wl_display_dispatch(display) < 0)
			return 1;
		char line[1024];
		if (fds[1].revents && fgets(line, sizeof(line), stdin)) {
			line[strcspn(line, "\n")] = '\0';
			if (spawn_stdin) {
				if (line[0] && fork() == 0) {
					execl("/bin/sh", "sh", "-c", line, (char *)NULL);
					_exit(127);
				}
			} else {
				struct window *use = &win;
				if (!strcmp(serve, "new"))
					open_window(use = &other, "another");
				xdg_activation_v1_activate(activation, line, use->surface);
			}
		} else if (fds[1].revents) {
			fds[1].fd = -1;
		}
	}
	return 0;
}
