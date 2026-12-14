/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include "tam-pane/renderer.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/wire/surface.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>

struct fixture {
	tam_loop_t *loop;
	struct wl_display *client;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wp_viewporter *viewporter;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	struct tp_scene_node *node;
	unsigned released;
};

static struct tp_region scene_damage;

static void on_damage(struct tp_server *server, int x, int y, int w, int h) {
	assert(tp_region_union_rect(&scene_damage, &scene_damage, x, y, w, h));
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
	const char *interface, uint32_t version) {
	struct fixture *f = data;
	if (strcmp(interface, "wl_compositor") == 0)
		f->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version);
	else if (strcmp(interface, "wl_shm") == 0)
		f->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (strcmp(interface, "wp_viewporter") == 0)
		f->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
	else if (strcmp(interface, "zwp_linux_dmabuf_v1") == 0)
		f->dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, version);
}

static const struct wl_registry_listener registry_listener = {.global = global};

static void synced(void *data, struct wl_callback *callback, uint32_t serial) {
	*(bool *)data = true;
	wl_callback_destroy(callback);
}

static const struct wl_callback_listener sync_listener = {.done = synced};

static void sync_client(struct fixture *f) {
	bool done = false;
	wl_callback_add_listener(wl_display_sync(f->client), &sync_listener, &done);
	for (unsigned i = 0; i < 100 && !done; i++) {
		assert(wl_display_flush(f->client) >= 0);
		assert(tam_loop_iterate(f->loop, 0) == 0);
		struct pollfd pfd = {wl_display_get_fd(f->client), POLLIN, 0};
		if (poll(&pfd, 1, 0) > 0)
			assert(wl_display_dispatch(f->client) >= 0);
	}
	assert(done);
}

static void commit(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	assert(tp_scene_buffer_apply_wire(f->node, surface));
}

static void destroy(struct tp_wire_surface *surface, void *data) {
	struct fixture *f = data;
	assert(tp_scene_buffer_apply_wire(f->node, NULL));
}

static void released(void *data, struct wl_buffer *buffer) {
	struct fixture *f = data;
	f->released++;
}

static const struct wl_buffer_listener buffer_listener = {.release = released};

static void check_pixels(struct wlr_buffer *buffer, uint32_t expected) {
	void *data;
	uint32_t format;
	size_t stride;
	assert(buffer != NULL);
	assert(wlr_buffer_begin_data_ptr_access(buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
		&data, &format, &stride));
	assert(format == DRM_FORMAT_XRGB8888 && stride == 16);
	assert(*(const uint32_t *)data == expected);
	assert(*(const uint32_t *)((const char *)data + stride) == 0xffabcdef);
	wlr_buffer_end_data_ptr_access(buffer);
}

static void check_texture(struct tp_scene_node *node, uint32_t expected) {
	struct wlr_renderer *renderer = tp_egl_renderer_create(-1);
	assert(renderer);
	struct wlr_texture *texture = tp_scene_node_cached_texture(node, renderer);
	uint32_t data[8] = {0};
	assert(texture && wlr_texture_read_pixels(texture, &(struct wlr_texture_read_pixels_options){
		.data = data, .format = DRM_FORMAT_XRGB8888, .stride = 16,
	}));
	assert((data[0] & 0xffffff) == (expected & 0xffffff));
	assert((data[4] & 0xffffff) == 0xabcdef);
	/* Drop the scene's cached texture while its renderer is still alive. */
	struct wlr_buffer *buffer = wlr_buffer_lock(tp_scene_node_buffer(node));
	tp_scene_buffer_set_buffer(node, buffer);
	wlr_buffer_unlock(buffer);
	wlr_renderer_destroy(renderer);
}

static bool can_import(const struct tp_wire_dmabuf *attrs, void *data) {
	return attrs->format == DRM_FORMAT_XRGB8888 && attrs->planes == 1;
}

static void test_dmabuf(struct fixture *f, struct wl_surface *surface) {
	int fd = memfd_create("scene-import", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 32) == 0);
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(f->dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0, 0, 16, 0, 0);
	struct wl_buffer *buf = zwp_linux_buffer_params_v1_create_immed(
		params, 4, 2, DRM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(fd);
	wl_buffer_add_listener(buf, &buffer_listener, f);
	wl_surface_attach(surface, buf, 0, 0);
	wl_surface_commit(surface);
	sync_client(f);
	unsigned prior_release = f->released;
	struct wlr_buffer *held = wlr_buffer_lock(tp_scene_node_buffer(f->node));
	struct wlr_dmabuf_attributes attrs;
	assert(wlr_buffer_get_dmabuf(held, &attrs));
	assert(attrs.n_planes == 1 && attrs.stride[0] == 16 && attrs.width == 4);

	wl_surface_attach(surface, NULL, 0, 0);
	wl_surface_commit(surface);
	sync_client(f);
	assert(tp_scene_node_buffer(f->node) == NULL && f->released == prior_release);
	assert(fcntl(attrs.fd[0], F_GETFD) >= 0);
	wlr_buffer_unlock(held);
	sync_client(f);
	assert(f->released == prior_release + 1);
	wl_buffer_destroy(buf);
	sync_client(f);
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
	f.client = wl_display_connect_to_fd(sockets[1]);
	assert(f.client != NULL);
	struct wl_registry *registry = wl_display_get_registry(f.client);
	wl_registry_add_listener(registry, &registry_listener, &f);
	sync_client(&f);
	assert(f.compositor && f.shm && f.viewporter && f.dmabuf);

	int fd = memfd_create("scene-pixels", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 48) == 0);
	uint32_t *pixels = mmap(NULL, 48, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	assert(pixels != MAP_FAILED);
	pixels[0] = 0xff112233;
	pixels[6] = 0xffabcdef;
	struct wl_shm_pool *pool = wl_shm_create_pool(f.shm, fd, 48);
	struct wl_buffer *shm = wl_shm_pool_create_buffer(pool, 0, 4, 2, 24,
		WL_SHM_FORMAT_XRGB8888);
	wl_buffer_add_listener(shm, &buffer_listener, &f);
	struct wl_buffer *smaller = wl_shm_pool_create_buffer(pool, 0, 2, 2, 24,
		WL_SHM_FORMAT_XRGB8888);
	struct wl_buffer *packed = wl_shm_pool_create_buffer(pool, 0, 4, 3, 16,
		WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);

	struct wl_surface *surface = wl_compositor_create_surface(f.compositor);
	struct wp_viewport *viewport = wp_viewporter_get_viewport(f.viewporter, surface);
	wl_surface_set_buffer_transform(surface, WL_OUTPUT_TRANSFORM_90);
	wp_viewport_set_source(viewport, 0, wl_fixed_from_int(1),
		wl_fixed_from_int(1), wl_fixed_from_int(2));
	wp_viewport_set_destination(viewport, 5, 6);
	struct wl_region *input = wl_compositor_create_region(f.compositor);
	wl_region_add(input, 1, 1, 2, 3);
	wl_surface_set_input_region(surface, input);
	wl_region_destroy(input);
	wl_surface_attach(surface, shm, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, 4, 2);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(f.released == 1);
	struct wlr_buffer *first = wlr_buffer_lock(tp_scene_node_buffer(f.node));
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
	wp_viewport_set_destination(viewport, 7, 8);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(f.released == 1 && tp_scene_node_buffer(f.node) == first);
	check_pixels(first, 0xff112233);

	wl_surface_attach(surface, shm, 0, 0);
	wl_surface_damage(surface, 0, 0, 7, 8);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(f.released == 2 && tp_scene_node_buffer(f.node) != first);
	check_pixels(tp_scene_node_buffer(f.node), 0xff445566);
	check_texture(f.node, 0xff445566);
	wlr_buffer_unlock(first);

	/* No external lock remains. The new content replaces the owned
	 * snapshot in place, including when input rows contain padding. */
	struct wlr_buffer *previous = tp_scene_node_buffer(f.node);
	pixels[0] = 0xff778899;
	wl_surface_attach(surface, shm, 0, 0);
	wl_surface_damage(surface, 0, 0, 7, 8);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(f.released == 3 && tp_scene_node_buffer(f.node) == previous);
	check_pixels(previous, 0xff778899);
	check_texture(f.node, 0xff778899);

	/* A fixed logical destination still needs repaint when the implicit
	 * source changes size. Isolate it from any client damage request. */
	wl_fixed_t unset = wl_fixed_from_int(-1);
	wp_viewport_set_source(viewport, unset, unset, unset, unset);
	wl_surface_commit(surface);
	sync_client(&f);
	tp_region_init(&scene_damage);
	tp_scene_node_set_damager(on_damage);
	wl_surface_attach(surface, smaller, 0, 0);
	wl_surface_commit(surface);
	sync_client(&f);
	const struct tp_box32 *damage = tp_region_extents(&scene_damage);
	assert(tp_region_n_rects(&scene_damage) == 1);
	assert(damage->x1 == 0 && damage->y1 == 0 && damage->x2 == 7 && damage->y2 == 8);
	tp_scene_node_set_damager(NULL);
	tp_region_fini(&scene_damage);
	wl_buffer_destroy(smaller);

	wl_surface_attach(surface, NULL, 0, 0);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(tp_scene_node_buffer(f.node) == NULL);
	assert(!tp_scene_node_at(root, 1.5, 2.5, &hit));

	wp_viewport_destroy(viewport);
	test_dmabuf(&f, surface);

	/* Identity coordinates. Upload two changes before painting. */
	wl_surface_set_buffer_transform(surface, WL_OUTPUT_TRANSFORM_NORMAL);
	wl_surface_attach(surface, packed, 0, 0);
	wl_surface_damage(surface, 0, 0, 4, 3);
	wl_surface_commit(surface);
	sync_client(&f);
	struct wlr_renderer *renderer = tp_egl_renderer_create(-1);
	assert(renderer && tp_scene_node_cached_texture(f.node, renderer));
	for (int i = 0; i < 3; i++) {
		pixels[i * 4 + 1] = 0xff123450u + i;
		wl_surface_attach(surface, packed, 0, 0);
		wl_surface_damage(surface, 1, i, 1, 1);
		wl_surface_commit(surface);
		sync_client(&f);
		if (i == 1)
			continue;
		uint32_t rows[12] = {0};
		struct wlr_texture *tex = tp_scene_node_cached_texture(f.node, renderer);
		assert(tex && wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = rows, .format = DRM_FORMAT_XRGB8888, .stride = 16,
		}));
		for (int row = 0; row <= i; row++)
			assert((rows[row * 4 + 1] & 0xffffff) == 0x123450u + row);
	}
	tp_scene_buffer_set_buffer(f.node, NULL);
	wlr_renderer_destroy(renderer);
	wl_buffer_destroy(packed);
	wl_surface_destroy(surface);
	wl_buffer_destroy(shm);
	sync_client(&f);
	assert(tp_scene_node_wire_surface(f.node) == NULL);
	wp_viewporter_destroy(f.viewporter);
	zwp_linux_dmabuf_v1_destroy(f.dmabuf);
	wl_shm_destroy(f.shm);
	wl_compositor_destroy(f.compositor);
	wl_registry_destroy(registry);
	wl_display_disconnect(f.client);
	tp_wire_display_destroy(display);
	tam_loop_free(f.loop);
	tp_scene_node_destroy(root);
	munmap(pixels, 48);
	puts("native scene: SHM reuse, EGL upload, crop, input, and DMA-BUF lifetime passed");
	return 0;
}
