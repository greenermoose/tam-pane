/* SPDX-License-Identifier: GPL-3.0-or-later */
/* E1: a commit that keeps the subsurface tree damages only the client's
 * damage; a tree change rebuilds. Real client over a socketpair. */
#define _GNU_SOURCE /* memfd_create */
#include "check.h"
#include "tam-pane/scene_node.h"
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-server-core.h>
#include <drm/drm_fourcc.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_shm.h>
#include <wlr/types/wlr_subcompositor.h>

static struct wl_display *sdpy;
static struct wl_event_loop *loop;
static struct wl_display *cdpy;
static struct wl_compositor *ccomp;
static struct wl_subcompositor *csub;
static struct wl_shm *cshm;
static struct wlr_surface *last_surface;

static int damage_count;
static int dmg_x, dmg_y, dmg_w, dmg_h;

static void on_damage(struct tp_server *server, int x, int y, int w, int h) {
	(void)server;
	damage_count++;
	dmg_x = x;
	dmg_y = y;
	dmg_w = w;
	dmg_h = h;
}

static void pump(void) {
	for (int i = 0; i < 6; i++) {
		wl_display_flush(cdpy);
		wl_event_loop_dispatch(loop, 0);
		wl_display_flush_clients(sdpy);
		struct pollfd pfd = {.fd = wl_display_get_fd(cdpy), .events = POLLIN};
		while (wl_display_prepare_read(cdpy) != 0)
			wl_display_dispatch_pending(cdpy);
		if (poll(&pfd, 1, 0) > 0)
			wl_display_read_events(cdpy);
		else
			wl_display_cancel_read(cdpy);
		wl_display_dispatch_pending(cdpy);
	}
}

static void reg_global(void *data, struct wl_registry *reg, uint32_t name,
	const char *iface, uint32_t version) {
	(void)data;
	(void)version;
	if (strcmp(iface, "wl_compositor") == 0)
		ccomp = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
	else if (strcmp(iface, "wl_subcompositor") == 0)
		csub = wl_registry_bind(reg, name, &wl_subcompositor_interface, 1);
	else if (strcmp(iface, "wl_shm") == 0)
		cshm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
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

static void on_new_surface(struct wl_listener *l, void *data) {
	(void)l;
	last_surface = data;
}

static struct wl_buffer *make_buffer(int w, int h) {
	int fd = memfd_create("tp-test", MFD_CLOEXEC);
	size_t size = (size_t)w * (size_t)h * 4;
	CHECK(fd >= 0 && ftruncate(fd, (off_t)size) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(cshm, fd, (int32_t)size);
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buf;
}

int main(void) {
	sdpy = wl_display_create();
	loop = wl_display_get_event_loop(sdpy);
	static const uint32_t formats[] = {DRM_FORMAT_ARGB8888,
		DRM_FORMAT_XRGB8888};
	CHECK(wlr_shm_create(sdpy, 1, formats, 2) != NULL);
	struct wlr_compositor *comp = wlr_compositor_create(sdpy, 6, NULL);
	CHECK(comp && wlr_subcompositor_create(sdpy));
	struct wl_listener new_surface = {.notify = on_new_surface};
	wl_signal_add(&comp->events.new_surface, &new_surface);

	int fds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0);
	CHECK(wl_client_create(sdpy, fds[0]) != NULL);
	cdpy = wl_display_connect_to_fd(fds[1]);
	CHECK(cdpy != NULL);
	struct wl_registry *reg = wl_display_get_registry(cdpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	pump();
	CHECK(ccomp && csub && cshm);

	tp_scene_node_set_damager(on_damage);
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	struct tp_scene_node *leaf = tp_scene_surface_create(root);
	tp_scene_node_set_position(root, 100, 200, NULL, NULL);

	struct wl_surface *cs = wl_compositor_create_surface(ccomp);
	pump();
	struct wlr_surface *surface = last_surface;
	CHECK(surface != NULL);
	CHECK(tp_scene_surface_bind(leaf, surface));

	struct wl_buffer *b1 = make_buffer(64, 48);
	wl_surface_attach(cs, b1, 0, 0);
	wl_surface_damage_buffer(cs, 0, 0, 64, 48);
	wl_surface_commit(cs);
	pump();
	wlr_surface_map(surface);
	CHECK(tp_scene_surface_interior_count(leaf) == 1);

	/* Same tree, small client damage: one box, at the client's rect. */
	struct tp_scene_node *main_node = tp_scene_surface_interior_at(leaf, 0);
	damage_count = 0;
	wl_surface_attach(cs, b1, 0, 0);
	wl_surface_damage_buffer(cs, 10, 12, 5, 3);
	wl_surface_commit(cs);
	pump();
	CHECK(damage_count == 1);
	CHECK(dmg_x == 110 && dmg_y == 212 && dmg_w == 5 && dmg_h == 3);
	CHECK(tp_scene_surface_interior_at(leaf, 0) == main_node);

	/* A frame-only commit (no damage) damages nothing. */
	damage_count = 0;
	wl_surface_commit(cs);
	pump();
	CHECK(damage_count == 0);

	/* Adding a subsurface changes the tree: rebuild with two nodes. */
	struct wl_surface *child = wl_compositor_create_surface(ccomp);
	struct wl_subsurface *sub =
		wl_subcompositor_get_subsurface(csub, child, cs);
	wl_subsurface_set_position(sub, 20, 30);
	wl_subsurface_set_desync(sub);
	struct wl_buffer *b2 = make_buffer(8, 8);
	wl_surface_attach(child, b2, 0, 0);
	wl_surface_damage_buffer(child, 0, 0, 8, 8);
	wl_surface_commit(child);
	wl_surface_commit(cs);
	pump();
	CHECK(tp_scene_surface_interior_count(leaf) == 2);

	/* Desynced child commit with small damage: only its rect, offset. */
	damage_count = 0;
	wl_surface_attach(child, b2, 0, 0);
	wl_surface_damage_buffer(child, 1, 2, 3, 4);
	wl_surface_commit(child);
	pump();
	CHECK(damage_count == 1);
	CHECK(dmg_x == 121 && dmg_y == 232 && dmg_w == 3 && dmg_h == 4);

	/* Moving the child changes offsets: rebuild damages whole bounds. */
	damage_count = 0;
	wl_subsurface_set_position(sub, 40, 30);
	wl_surface_commit(cs);
	pump();
	CHECK(damage_count > 1);

	wl_subsurface_destroy(sub);
	wl_surface_destroy(child);
	wl_surface_destroy(cs);
	wl_buffer_destroy(b1);
	wl_buffer_destroy(b2);
	wl_subcompositor_destroy(csub);
	wl_compositor_destroy(ccomp);
	wl_shm_destroy(cshm);
	wl_registry_destroy(reg);
	pump();
	tp_scene_node_destroy(root);
	wl_display_disconnect(cdpy);
	wl_list_remove(&new_surface.link);
	wl_display_destroy_clients(sdpy);
	wl_display_destroy(sdpy);
	CHECK_DONE("test_scene_surface");
}
