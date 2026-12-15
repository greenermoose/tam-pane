/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include "tam-pane/renderer.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/wire/surface.h"
#include "test_wire_scene_client.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct fixture {
	tam_loop_t *loop;
	struct ws_client *client;
	struct tp_scene_node *node;
	unsigned released;
};

static struct tp_region scene_damage;

static void on_damage(struct tp_server *server, int x, int y, int w, int h) {
	(void)server;
	assert(tp_region_union_rect(&scene_damage, &scene_damage, x, y, w, h));
}

static void commit(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	assert(tp_scene_buffer_apply_wire(f->node, surface));
}

static void destroy(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	(void)surface;
	assert(tp_scene_buffer_apply_wire(f->node, NULL));
}

static void pump(void *data) {
	struct fixture *f = data;
	assert(tam_loop_iterate(f->loop, 0) == 0);
}

static void on_release(void *data) {
	struct fixture *f = data;
	f->released++;
}

static void check_pixels(struct tp_hw_buffer *buffer, uint32_t expected) {
	void *data;
	uint32_t format;
	size_t stride;
	assert(buffer != NULL);
	assert(tp_hw_buffer_begin_data_ptr_access(buffer, TP_HW_BUFFER_DATA_PTR_ACCESS_READ,
		&data, &format, &stride));
	assert(format == DRM_FORMAT_XRGB8888 && stride == 16);
	assert(*(const uint32_t *)data == expected);
	assert(*(const uint32_t *)((const char *)data + stride) == 0xffabcdef);
	tp_hw_buffer_end_data_ptr_access(buffer);
}

static void check_texture(struct tp_scene_node *node, uint32_t expected) {
	struct tp_hw_renderer *renderer = tp_egl_renderer_create(-1);
	assert(renderer);
	struct tp_hw_texture *texture = tp_scene_node_cached_texture(node, renderer);
	uint32_t data[8] = {0};
	assert(texture && tp_hw_texture_read_pixels(texture, &(struct tp_hw_texture_read_pixels_options){
		.data = data, .format = DRM_FORMAT_XRGB8888, .stride = 16,
	}));
	assert((data[0] & 0xffffff) == (expected & 0xffffff));
	assert((data[4] & 0xffffff) == 0xabcdef);
	/* Drop the scene's cached texture while its renderer is still alive. */
	struct tp_hw_buffer *buffer = tp_hw_buffer_lock(tp_scene_node_buffer(node));
	tp_scene_buffer_set_buffer(node, buffer);
	tp_hw_buffer_unlock(buffer);
	tp_hw_renderer_destroy(renderer);
}

static bool can_import(const struct tp_wire_dmabuf *attrs, void *data) {
	(void)data;
	return attrs->format == DRM_FORMAT_XRGB8888 && attrs->planes == 1;
}

static void test_dmabuf(struct fixture *f, void *surface) {
	void *buf = ws_client_dmabuf_attach(f->client, surface);
	ws_client_sync(f->client);
	unsigned prior_release = f->released;
	struct tp_hw_buffer *held = tp_hw_buffer_lock(tp_scene_node_buffer(f->node));
	struct tp_hw_dmabuf_attributes attrs;
	assert(tp_hw_buffer_get_dmabuf(held, &attrs));
	assert(attrs.n_planes == 1 && attrs.stride[0] == 16 && attrs.width == 4);

	ws_client_surface_attach(surface, NULL);
	ws_client_surface_commit(surface);
	ws_client_sync(f->client);
	assert(tp_scene_node_buffer(f->node) == NULL && f->released == prior_release);
	assert(fcntl(attrs.fd[0], F_GETFD) >= 0);
	tp_hw_buffer_unlock(held);
	ws_client_sync(f->client);
	assert(f->released == prior_release + 1);
	ws_client_buffer_destroy(buf);
	ws_client_sync(f->client);
	assert(fcntl(attrs.fd[0], F_GETFD) == -1 && errno == EBADF);
}

int main(void) {
	struct fixture f = {0};
	struct tp_scene_node *root = tp_scene_tree_create(NULL);
	f.node = tp_scene_buffer_create(root, NULL);
	assert(root && f.node);

	f.loop = tam_loop_new();
	struct tp_wire_display *display = tp_wire_display_create(f.loop);
	const struct tp_wire_dmabuf_format format = {
		.format = DRM_FORMAT_XRGB8888, .modifier = DRM_FORMAT_MOD_LINEAR,
	};
	assert(display && tp_wire_surface_enable(display, &(struct tp_wire_surface_options){
		.committed = commit, .destroyed = destroy, .data = &f,
		.device = makedev(226, 128), .formats = &format, .format_count = 1,
		.importable = can_import,
	}));
	int sockets[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	assert(tp_wire_display_adopt(display, sockets[0], 0));
	f.client = ws_client_connect(sockets[1], &(struct ws_client_ops){
		.data = &f, .pump = pump, .on_release = on_release});
	assert(f.client != NULL);
	assert(ws_client_ready(f.client));

	int fd = memfd_create("scene-pixels", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 48) == 0);
	uint32_t *pixels = mmap(NULL, 48, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	assert(pixels != MAP_FAILED);
	pixels[0] = 0xff112233;
	pixels[6] = 0xffabcdef;
	struct ws_shm_buffers bufs = ws_client_shm_buffers(f.client, fd);
	void *shm = bufs.shm, *smaller = bufs.smaller, *packed = bufs.packed;

	void *surface = ws_client_create_surface(f.client);
	void *viewport = ws_client_create_viewport(f.client, surface);
	ws_client_surface_transform90(surface);
	ws_client_viewport_first(f.client, surface, viewport);
	ws_client_surface_attach(surface, shm);
	ws_client_surface_damage_buffer(surface, 0, 0, 4, 2);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	assert(f.released == 1);
	struct tp_hw_buffer *first = tp_hw_buffer_lock(tp_scene_node_buffer(f.node));
	check_pixels(first, 0xff112233);
	struct tp_frect crop;
	tp_scene_buffer_source_box(f.node, &crop);
	assert(crop.x == 1 && crop.y == 1 && crop.w == 2 && crop.h == 1);
	int width, height;
	tp_scene_node_wh(f.node, &width, &height);
	assert(width == 5 && height == 6);
	struct tp_scene_hit hit;
	assert(tp_scene_node_at(root, 1.5, 2.5, &hit) && hit.wire_surface);
	assert(!tp_scene_node_at(root, 0.5, 2.5, &hit));

	pixels[0] = 0xff445566;
	ws_client_viewport_set_destination(viewport, 7, 8);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	assert(f.released == 1 && tp_scene_node_buffer(f.node) == first);
	check_pixels(first, 0xff112233);

	ws_client_surface_attach(surface, shm);
	ws_client_surface_damage(surface, 0, 0, 7, 8);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	assert(f.released == 2 && tp_scene_node_buffer(f.node) != first);
	check_pixels(tp_scene_node_buffer(f.node), 0xff445566);
	check_texture(f.node, 0xff445566);
	tp_hw_buffer_unlock(first);

	/* No external lock remains. The new content replaces the owned
	 * snapshot in place, including when input rows contain padding. */
	struct tp_hw_buffer *previous = tp_scene_node_buffer(f.node);
	pixels[0] = 0xff778899;
	ws_client_surface_attach(surface, shm);
	ws_client_surface_damage(surface, 0, 0, 7, 8);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	assert(f.released == 3 && tp_scene_node_buffer(f.node) == previous);
	check_pixels(previous, 0xff778899);
	check_texture(f.node, 0xff778899);

	/* A fixed logical destination still needs repaint when the implicit
	 * source changes size. Isolate it from any client damage request. */
	ws_client_viewport_unset_source(viewport);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	tp_region_init(&scene_damage);
	tp_scene_node_set_damager(on_damage);
	ws_client_surface_attach(surface, smaller);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	const struct tp_box32 *damage = tp_region_extents(&scene_damage);
	assert(tp_region_n_rects(&scene_damage) == 1);
	assert(damage->x1 == 0 && damage->y1 == 0 && damage->x2 == 7 && damage->y2 == 8);
	tp_scene_node_set_damager(NULL);
	tp_region_fini(&scene_damage);
	ws_client_buffer_destroy(smaller);

	ws_client_surface_attach(surface, NULL);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	assert(tp_scene_node_buffer(f.node) == NULL);
	assert(!tp_scene_node_at(root, 1.5, 2.5, &hit));

	ws_client_viewport_destroy(viewport);
	test_dmabuf(&f, surface);

	/* Identity coordinates. Upload two changes before painting. */
	ws_client_surface_transform_normal(surface);
	ws_client_surface_attach(surface, packed);
	ws_client_surface_damage(surface, 0, 0, 4, 3);
	ws_client_surface_commit(surface);
	ws_client_sync(f.client);
	struct tp_hw_renderer *renderer = tp_egl_renderer_create(-1);
	assert(renderer && tp_scene_node_cached_texture(f.node, renderer));
	for (int i = 0; i < 3; i++) {
		pixels[i * 4 + 1] = 0xff123450u + i;
		ws_client_surface_attach(surface, packed);
		ws_client_surface_damage(surface, 1, i, 1, 1);
		ws_client_surface_commit(surface);
		ws_client_sync(f.client);
		if (i == 1)
			continue;
		uint32_t rows[12] = {0};
		struct tp_hw_texture *tex = tp_scene_node_cached_texture(f.node, renderer);
		assert(tex && tp_hw_texture_read_pixels(tex, &(struct tp_hw_texture_read_pixels_options){
			.data = rows, .format = DRM_FORMAT_XRGB8888, .stride = 16,
		}));
		for (int row = 0; row <= i; row++)
			assert((rows[row * 4 + 1] & 0xffffff) == 0x123450u + row);
	}
	tp_scene_buffer_set_buffer(f.node, NULL);
	tp_hw_renderer_destroy(renderer);
	ws_client_buffer_destroy(packed);
	ws_client_surface_destroy(surface);
	ws_client_buffer_destroy(shm);
	ws_client_sync(f.client);
	assert(tp_scene_node_wire_surface(f.node) == NULL);
	ws_client_destroy(f.client);
	tp_wire_display_destroy(display);
	tam_loop_free(f.loop);
	tp_scene_node_destroy(root);
	munmap(pixels, 48);
	puts("native scene: SHM reuse, EGL upload, crop, input, and DMA-BUF lifetime passed");
	return 0;
}
