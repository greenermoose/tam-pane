/* SPDX-License-Identifier: GPL-3.0-or-later */
/* E1 on the native path: a commit that keeps the subsurface tree damages
 * only the client's damage; a tree change rebuilds. Real client over a
 * socketpair; surfaces bind to scene buffer nodes through
 * tp_scene_buffer_apply_wire, as src/native_scene.c does. */
#define _GNU_SOURCE /* memfd_create */
#include "check.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/wire/surface.h"
#include "test_scene_surface_client.h"
#include <assert.h>
#include <sys/socket.h>
#include <unistd.h>

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_surface *main_surface;
	struct tp_wire_surface *child_surface;
	struct tp_scene_node *main_node;
	struct tp_scene_node *child_node;
};

static struct fixture fx;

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

static void pump(void *data) {
	struct fixture *f = data;
	assert(tam_loop_iterate(f->loop, 0) == 0);
}

static void pump_client(struct ss_client *client) {
	for (int i = 0; i < 6; i++)
		ss_client_pump(client);
}

static void on_created(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	if (!f->main_surface)
		f->main_surface = surface;
	else if (!f->child_surface)
		f->child_surface = surface;
}

struct child_pos {
	struct tp_wire_surface *child;
	int x, y;
	bool found;
};

static void find_child_pos(struct tp_wire_surface *child, int32_t x, int32_t y,
		bool above, void *data) {
	struct child_pos *pos = data;
	(void)above;
	if (child == pos->child) {
		pos->x = x;
		pos->y = y;
		pos->found = true;
	}
}

/* Subsurface offsets live on the parent's child links. */
static void sync_child_position(struct fixture *f) {
	if (!f->main_surface || !f->child_surface || !f->child_node)
		return;
	struct child_pos pos = {.child = f->child_surface};
	tp_wire_surface_for_each_child(f->main_surface, find_child_pos, &pos);
	if (!pos.found)
		return;
	int x = 0, y = 0;
	tp_scene_node_position(f->child_node, &x, &y);
	if (x != pos.x || y != pos.y)
		tp_scene_node_set_position(f->child_node, pos.x, pos.y, NULL, NULL);
}

static void on_committed(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	if (surface == f->main_surface) {
		assert(tp_scene_buffer_apply_wire(f->main_node, surface));
		sync_child_position(f);
	} else if (surface == f->child_surface) {
		if (tp_wire_surface_current(surface)->buffer)
			tp_scene_node_set_enabled(f->child_node, true);
		assert(tp_scene_buffer_apply_wire(f->child_node, surface));
		sync_child_position(f);
	}
}

static void on_destroyed(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	if (surface == f->main_surface)
		assert(tp_scene_buffer_apply_wire(f->main_node, NULL));
	else if (surface == f->child_surface)
		assert(tp_scene_buffer_apply_wire(f->child_node, NULL));
}

int main(void) {
	fx.loop = tam_loop_new();
	CHECK(fx.loop != NULL);
	struct tp_wire_display *display = tp_wire_display_create(fx.loop);
	CHECK(display != NULL);
	CHECK(tp_wire_surface_enable(display, &(struct tp_wire_surface_options){
		.created = on_created, .committed = on_committed,
		.destroyed = on_destroyed, .data = &fx,
	}));

	int fds[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) == 0);
	CHECK(tp_wire_display_adopt(display, fds[0], 0));
	struct ss_client *client = ss_client_connect(fds[1], &(struct ss_client_ops){
		.data = &fx, .pump = pump});
	CHECK(client != NULL && ss_client_ready(client));

	tp_scene_node_set_damager(on_damage);
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	fx.main_node = tp_scene_buffer_create(root, NULL);
	fx.child_node = tp_scene_buffer_create(root, NULL);
	CHECK(root && fx.main_node && fx.child_node);
	tp_scene_node_set_position(root, 100, 200, NULL, NULL);
	tp_scene_node_set_enabled(fx.child_node, false);

	void *cs = ss_client_create_surface(client);
	pump_client(client);
	CHECK(fx.main_surface != NULL);
	CHECK(tp_scene_node_buffer(fx.main_node) == NULL);

	void *b1 = ss_client_make_buffer(client, 64, 48);
	ss_client_surface_attach(cs, b1);
	ss_client_surface_damage_buffer(cs, 0, 0, 64, 48);
	ss_client_surface_commit(cs);
	pump_client(client);
	CHECK(tp_scene_node_buffer(fx.main_node) != NULL);

	/* Same buffer, small client damage: one box, at the client's rect. */
	damage_count = 0;
	ss_client_surface_attach(cs, b1);
	ss_client_surface_damage_buffer(cs, 10, 12, 5, 3);
	ss_client_surface_commit(cs);
	pump_client(client);
	CHECK(damage_count == 1);
	CHECK(dmg_x == 110 && dmg_y == 212 && dmg_w == 5 && dmg_h == 3);

	/* A frame-only commit (no damage) damages nothing. */
	damage_count = 0;
	ss_client_surface_commit(cs);
	pump_client(client);
	CHECK(damage_count == 0);

	/* Adding a subsurface changes the tree: the child buffer node
	 * appears at its subsurface offset. */
	void *child = ss_client_create_surface(client);
	void *sub = ss_client_create_subsurface(client, child, cs);
	ss_client_subsurface_set_position(sub, 20, 30);
	ss_client_subsurface_desync(sub);
	void *b2 = ss_client_make_buffer(client, 8, 8);
	ss_client_surface_attach(child, b2);
	ss_client_surface_damage_buffer(child, 0, 0, 8, 8);
	ss_client_surface_commit(child);
	ss_client_surface_commit(cs);
	pump_client(client);
	CHECK(fx.child_surface != NULL);
	CHECK(tp_scene_node_buffer(fx.child_node) != NULL);
	int cwx = 0, cwy = 0;
	tp_scene_node_position(fx.child_node, &cwx, &cwy);
	CHECK(cwx == 20 && cwy == 30);

	/* Desynced child commit with small damage: only its rect, offset. */
	damage_count = 0;
	ss_client_surface_attach(child, b2);
	ss_client_surface_damage_buffer(child, 1, 2, 3, 4);
	ss_client_surface_commit(child);
	pump_client(client);
	CHECK(damage_count == 1);
	CHECK(dmg_x == 121 && dmg_y == 232 && dmg_w == 3 && dmg_h == 4);

	/* Moving the child changes offsets: rebuild damages whole bounds. */
	damage_count = 0;
	ss_client_subsurface_set_position(sub, 40, 30);
	ss_client_surface_commit(cs);
	pump_client(client);
	CHECK(damage_count > 1);
	tp_scene_node_position(fx.child_node, &cwx, &cwy);
	CHECK(cwx == 40 && cwy == 30);

	ss_client_subsurface_destroy(sub);
	ss_client_surface_destroy(child);
	ss_client_surface_destroy(cs);
	ss_client_buffer_destroy(b1);
	ss_client_buffer_destroy(b2);
	pump_client(client);
	tp_scene_node_set_damager(NULL);
	tp_scene_node_destroy(root);
	ss_client_destroy(client);
	tp_wire_display_destroy(display);
	tam_loop_free(fx.loop);
	CHECK_DONE("test_scene_surface");
}
