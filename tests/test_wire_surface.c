/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/surface.h"
#include "tam-pane/wire/output.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "viewporter-client-protocol.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <wayland-client.h>

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *server;
	struct wl_display *client;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_subcompositor *subcompositor;
	struct wl_shm *shm;
	struct wp_viewporter *viewporter;
	struct wp_fractional_scale_manager_v1 *fractional;
	struct wp_presentation *presentation;
	struct zwp_linux_dmabuf_v1 *dmabuf;
	uint32_t output_name, output_manager_name, removed_output;
	struct tp_wire_surface *surfaces[4];
	unsigned created, committed, destroyed, clock_id, formats;
	bool reject_import;
};

static void shm_format(void *data, struct wl_shm *shm, uint32_t format) {
	struct fixture *f = data;
	assert(format < 2);
	f->formats |= 1u << format;
}
static const struct wl_shm_listener shm_listener = { .format = shm_format };

static void clock_id(void *data, struct wp_presentation *p, uint32_t id) {
	((struct fixture *)data)->clock_id = id;
}
static const struct wp_presentation_listener presentation_listener = { .clock_id = clock_id };

static void global(void *data, struct wl_registry *r, uint32_t name,
				   const char *interface, uint32_t version) {
	struct fixture *f = data;
	if (!strcmp(interface, "wl_compositor")) {
		assert(version == 6);
		f->compositor = wl_registry_bind(r, name, &wl_compositor_interface, version);
	} else if (!strcmp(interface, "wl_subcompositor"))
		f->subcompositor = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(interface, "wl_shm")) {
		assert(version == 2);
		f->shm = wl_registry_bind(r, name, &wl_shm_interface, version);
		wl_shm_add_listener(f->shm, &shm_listener, f);
	} else if (!strcmp(interface, "wp_viewporter"))
		f->viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	else if (!strcmp(interface, "wp_fractional_scale_manager_v1"))
		f->fractional = wl_registry_bind(r, name, &wp_fractional_scale_manager_v1_interface, 1);
	else if (!strcmp(interface, "wp_presentation")) {
		f->presentation = wl_registry_bind(r, name, &wp_presentation_interface, version);
		wp_presentation_add_listener(f->presentation, &presentation_listener, f);
	} else if (!strcmp(interface, "wl_output")) {
		assert(version == 4);
		f->output_name = name;
	} else if (!strcmp(interface, "zxdg_output_manager_v1")) {
		assert(version == 3);
		f->output_manager_name = name;
	} else if (!strcmp(interface, "zwp_linux_dmabuf_v1")) {
		assert(version == 5);
		f->dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, version);
	} else
		assert(strcmp(interface, "wl_drm") && strcmp(interface, "wp_linux_drm_syncobj_manager_v1"));
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name) {
	struct fixture *f = data;
	if (name == f->output_name)
		f->removed_output = name;
}
static const struct wl_registry_listener registry_listener = { global, global_remove };

static int pump(struct fixture *f) {
	assert(wl_display_flush(f->client) >= 0);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	struct pollfd pfd = { wl_display_get_fd(f->client), POLLIN, 0 };
	assert(poll(&pfd, 1, 0) >= 0);
	return pfd.revents ? wl_display_dispatch(f->client) : 0;
}

static void callback(void *data, struct wl_callback *cb, uint32_t n) {
	*(uint32_t *)data = n ? n : 1;
	wl_callback_destroy(cb);
}
static const struct wl_callback_listener callback_listener = { callback };

static void sync_client(struct fixture *f) {
	uint32_t done = 0;
	wl_callback_add_listener(wl_display_sync(f->client), &callback_listener, &done);
	for (unsigned i = 0; i < 100 && !done; i++)
		assert(pump(f) >= 0);
	assert(done);
}

static void created(struct tp_wire_surface *s, void *data) {
	struct fixture *f = data;
	assert(f->created < 4);
	f->surfaces[f->created++] = s;
}
static void committed(struct tp_wire_surface *s, void *data) {
	((struct fixture *)data)->committed++;
}
static void destroyed(struct tp_wire_surface *s, void *data) {
	((struct fixture *)data)->destroyed++;
}
static bool importable(const struct tp_wire_dmabuf *attrs, void *data) {
	assert(attrs->planes == 1 && attrs->fd[0] >= 0);
	return !((struct fixture *)data)->reject_import;
}

static void setup(struct fixture *f, bool dmabuf) {
	memset(f, 0, sizeof(*f));
	f->loop = tam_loop_new();
	f->server = tp_wire_display_create(f->loop);
	const struct tp_wire_dmabuf_format format = { .format = 0x34325258 };
	struct tp_wire_surface_options opts = {
		.created = created, .committed = committed, .destroyed = destroyed, .data = f,
		.device = dmabuf ? makedev(226, 128) : 0, .formats = &format,
		.format_count = dmabuf ? 1 : 0, .importable = importable,
	};
	assert(f->server && tp_wire_surface_enable(f->server, &opts));
	int sockets[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	assert(tp_wire_display_adopt(f->server, sockets[0], 0));
	f->client = wl_display_connect_to_fd(sockets[1]);
	assert(f->client);
	f->registry = wl_display_get_registry(f->client);
	wl_registry_add_listener(f->registry, &registry_listener, f);
	sync_client(f);
	sync_client(f);
	assert(f->formats == 3 && f->clock_id == CLOCK_MONOTONIC);
	assert(f->compositor && f->subcompositor && f->shm && f->viewporter &&
		   f->fractional && f->presentation && !!f->dmabuf == dmabuf);
}

static void disconnect_fixture(struct fixture *f) {
	wl_proxy_destroy((struct wl_proxy *)f->compositor);
	wl_proxy_destroy((struct wl_proxy *)f->subcompositor);
	wl_proxy_destroy((struct wl_proxy *)f->shm);
	wl_proxy_destroy((struct wl_proxy *)f->viewporter);
	wl_proxy_destroy((struct wl_proxy *)f->fractional);
	wl_proxy_destroy((struct wl_proxy *)f->presentation);
	if (f->dmabuf)
		wl_proxy_destroy((struct wl_proxy *)f->dmabuf);
	wl_registry_destroy(f->registry);
	wl_display_disconnect(f->client);
}

static void finish(struct fixture *f) {
	tp_wire_display_destroy(f->server);
	disconnect_fixture(f);
	tam_loop_free(f->loop);
	assert(f->created == f->destroyed);
}

static void release(void *data, struct wl_buffer *buffer) {
	(*(unsigned *)data)++;
}
static const struct wl_buffer_listener buffer_listener = { release };

static int make_pixels(bool sealed) {
	int fd = memfd_create("test-pixels", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	assert(fd >= 0 && ftruncate(fd, 4096) == 0);
	assert(pwrite(fd, "test", 4, 0) == 4);
	if (sealed)
		assert(fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) == 0);
	return fd;
}

static bool inspect_pixels(const void *pixels, uint32_t format, size_t stride, void *data) {
	assert(format == WL_SHM_FORMAT_XRGB8888 && stride == 16);
	return !memcmp(pixels, "test", 4);
}

static bool reject_pixels(const void *pixels, uint32_t format, size_t stride, void *data) {
	assert(inspect_pixels(pixels, format, stride, data));
	return false;
}

static void test_shm_consumed_on_upload(void) {
	struct fixture f;
	setup(&f, false);
	int fd = make_pixels(true);
	struct wl_shm_pool *pool = wl_shm_create_pool(f.shm, fd, 4096);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, 4, 4, 16,
		WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	unsigned released = 0;
	wl_buffer_add_listener(buffer, &buffer_listener, &released);
	struct wl_surface *surface = wl_compositor_create_surface(f.compositor);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_commit(surface);
	sync_client(&f);
	struct tp_wire_surface *native = f.surfaces[0];
	assert(!tp_wire_surface_consume_shm(native, reject_pixels, NULL));
	sync_client(&f);
	assert(released == 0);
	for (unsigned use = 1; use <= 2; use++) {
		assert(tp_wire_surface_consume_shm(native, inspect_pixels, NULL));
		assert(!tp_wire_surface_consume_shm(native, inspect_pixels, NULL));
		sync_client(&f);
		assert(released == use);
		wl_surface_commit(surface);
		sync_client(&f);
		assert(tp_wire_surface_current(native)->width == 4 && released == use);
		if (use == 1) {
			wl_surface_attach(surface, buffer, 0, 0);
			wl_surface_commit(surface);
			sync_client(&f);
		}
	}
	wl_buffer_destroy(buffer);
	wl_surface_destroy(surface);
	sync_client(&f);
	assert(released == 2);
	finish(&f);
}

static void preferred(void *data, struct wp_fractional_scale_v1 *scale, uint32_t value) {
	*(uint32_t *)data = value;
}
static const struct wp_fractional_scale_v1_listener scale_listener = { preferred };

static void presented(void *data, struct wp_presentation_feedback *feedback,
					  uint32_t hi, uint32_t lo, uint32_t nsec, uint32_t refresh,
					  uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	assert(!hi && lo == 42 && nsec == 123 && refresh == 16666667 && !seq_hi && seq_lo == 5);
	*(int *)data = 1;
	wp_presentation_feedback_destroy(feedback);
}

static void discarded(void *data, struct wp_presentation_feedback *feedback) {
	*(int *)data = -1;
	wp_presentation_feedback_destroy(feedback);
}
static const struct wp_presentation_feedback_listener feedback_listener = {
	.presented = presented, .discarded = discarded,
};

static void test_shm_and_extensions(void) {
	struct fixture f;
	setup(&f, false);
	int fd = make_pixels(true);
	struct wl_shm_pool *pool = wl_shm_create_pool(f.shm, fd, 4096);
	assert(ftruncate(fd, 8192) == 0);
	wl_shm_pool_resize(pool, 8192);
	struct wl_buffer *unused = wl_shm_pool_create_buffer(pool, 4096, 4, 4, 16, WL_SHM_FORMAT_XRGB8888);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, 4, 4, 16, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	unsigned released = 0;
	wl_buffer_add_listener(unused, &buffer_listener, &released);
	wl_buffer_add_listener(b, &buffer_listener, &released);
	struct wl_surface *surface = wl_compositor_create_surface(f.compositor);
	struct wp_viewport *viewport = wp_viewporter_get_viewport(f.viewporter, surface);
	wp_viewport_set_source(viewport, wl_fixed_from_int(1), 0, wl_fixed_from_int(2), wl_fixed_from_int(3));
	wp_viewport_set_destination(viewport, 10, 12);
	uint32_t fraction = 0, frame = 0;
	struct wp_fractional_scale_v1 *scale = wp_fractional_scale_manager_v1_get_fractional_scale(f.fractional, surface);
	wp_fractional_scale_v1_add_listener(scale, &scale_listener, &fraction);
	wl_surface_attach(surface, unused, 0, 0);
	wl_surface_attach(surface, b, 0, 0);
	wl_surface_damage_buffer(surface, 1, 0, 2, 3);
	struct wl_region *region = wl_compositor_create_region(f.compositor);
	wl_region_add(region, 0, 0, 4, 4);
	wl_region_subtract(region, 1, 1, 1, 1);
	wl_surface_set_input_region(surface, region);
	wl_region_subtract(region, 0, 0, 4, 4);
	wl_region_destroy(region);
	wl_callback_add_listener(wl_surface_frame(surface), &callback_listener, &frame);
	int shown = 0, dropped = 0;
	wp_presentation_feedback_add_listener(wp_presentation_feedback(f.presentation, surface), &feedback_listener, &shown);
	sync_client(&f);
	assert(!f.committed && !released && !frame);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(f.committed == 1 && !released && !frame);
	const struct tp_wire_surface_state *state = tp_wire_surface_current(f.surfaces[0]);
	assert(state->width == 10 && state->height == 12 && state->has_source);
	assert(tp_region_contains_point(state->input, 2, 2));
	assert(!tp_region_contains_point(state->input, 1, 1));
	assert(tp_region_contains_point(state->buffer_damage, 2, 1));
	struct tp_wire_buffer *retained = tp_wire_buffer_lock(state->buffer);
	assert(tp_wire_buffer_read_shm(retained, inspect_pixels, NULL));
	tp_wire_surface_preferred(f.surfaces[0], 1, 0, 150);
	tp_wire_surface_frame_done(f.surfaces[0], 77);
	struct tp_wire_presentation *sample = tp_wire_surface_sample(f.surfaces[0]);
	struct tp_wire_presented present = {
		.timestamp = {42, 123}, .refresh_ns = 16666667, .sequence = 5,
	};
	wp_presentation_feedback_add_listener(wp_presentation_feedback(f.presentation, surface), &feedback_listener, &dropped);
	wl_surface_commit(surface);
	wl_surface_attach(surface, NULL, 0, 0);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(fraction == 150 && frame == 77 && !released && !shown && dropped == -1);
	tp_wire_presentation_finish(sample, &present, NULL);
	tp_wire_buffer_unlock(retained);
	sync_client(&f);
	assert(released == 1 && shown == 1);
	wp_viewport_destroy(viewport);
	wp_fractional_scale_v1_destroy(scale);
	wl_surface_destroy(surface);
	wl_buffer_destroy(b);
	wl_buffer_destroy(unused);
	sync_client(&f);
	finish(&f);
}

static void test_subsurfaces(void) {
	struct fixture f;
	setup(&f, false);
	int fd = make_pixels(false);
	struct wl_shm_pool *pool = wl_shm_create_pool(f.shm, fd, 4096);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, 4, 4, 16, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	struct wl_surface *root = wl_compositor_create_surface(f.compositor);
	struct wl_surface *child = wl_compositor_create_surface(f.compositor);
	struct wl_surface *leaf = wl_compositor_create_surface(f.compositor);
	struct wl_subsurface *a = wl_subcompositor_get_subsurface(f.subcompositor, child, root);
	struct wl_subsurface *z = wl_subcompositor_get_subsurface(f.subcompositor, leaf, child);
	wl_subsurface_set_desync(z);
	wl_subsurface_set_position(a, -3, 7);
	wl_subsurface_place_below(a, root);
	wl_surface_attach(leaf, b, 0, 0);
	wl_surface_commit(leaf);
	wl_surface_commit(child);
	wl_surface_attach(leaf, NULL, 0, 0);
	wl_surface_commit(leaf);
	sync_client(&f);
	assert(!f.committed);
	wl_surface_commit(root);
	sync_client(&f);
	assert(f.committed == 3 && tp_wire_surface_parent(f.surfaces[2]) == f.surfaces[1]);
	const struct tp_wire_surface_state *state = tp_wire_surface_current(f.surfaces[2]);
	assert(state->buffer && tp_wire_buffer_read_shm(state->buffer, inspect_pixels, NULL));
	assert(ftruncate(fd, 0) == 0);
	assert(!tp_wire_buffer_read_shm(state->buffer, inspect_pixels, NULL));
	wl_subsurface_set_desync(a);
	sync_client(&f);
	assert(!tp_wire_surface_current(f.surfaces[2])->buffer);
	close(fd);
	wl_subsurface_destroy(z);
	wl_surface_destroy(leaf);
	wl_subsurface_destroy(a);
	wl_surface_destroy(child);
	wl_surface_destroy(root);
	wl_buffer_destroy(b);
	sync_client(&f);
	finish(&f);
}

struct import_result { struct wl_buffer *buffer; bool failed; };
static void imported(void *data, struct zwp_linux_buffer_params_v1 *params, struct wl_buffer *b) {
	((struct import_result *)data)->buffer = b;
}
static void rejected(void *data, struct zwp_linux_buffer_params_v1 *params) {
	((struct import_result *)data)->failed = true;
}
static const struct zwp_linux_buffer_params_v1_listener import_listener = { imported, rejected };

struct feedback_result {
	unsigned events;
};

static void dmabuf_done(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback) {
	struct feedback_result *result = data;
	assert(result->events == 6);
	result->events++;
}

static void dmabuf_table(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
						 int32_t fd, uint32_t size) {
	struct feedback_result *result = data;
	assert(result->events++ == 0 && size == 16);
	uint32_t words[4];
	assert(pread(fd, words, size, 0) == (ssize_t)size);
	assert(words[0] == 0x34325258 && !words[1] && !words[2] && !words[3]);
	assert(fcntl(fd, F_GET_SEALS) & F_SEAL_WRITE);
	close(fd);
}

static void dmabuf_main_device(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
							   struct wl_array *array) {
	struct feedback_result *result = data;
	assert(result->events++ == 1 && array->size == sizeof(dev_t));
}

static void dmabuf_target(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
						  struct wl_array *array) {
	struct feedback_result *result = data;
	assert(result->events++ == 2 && array->size == sizeof(dev_t));
}

static void dmabuf_flags(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
						 uint32_t flags) {
	struct feedback_result *result = data;
	assert(result->events++ == 3 && !flags);
}

static void dmabuf_formats(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback,
						   struct wl_array *array) {
	struct feedback_result *result = data;
	assert(result->events++ == 4 && array->size == sizeof(uint16_t));
	uint16_t index;
	memcpy(&index, array->data, sizeof(index));
	assert(index == 0);
}

static void dmabuf_tranche_done(void *data, struct zwp_linux_dmabuf_feedback_v1 *feedback) {
	assert(((struct feedback_result *)data)->events++ == 5);
}

static const struct zwp_linux_dmabuf_feedback_v1_listener dmabuf_feedback_listener = {
	.done = dmabuf_done, .format_table = dmabuf_table, .main_device = dmabuf_main_device,
	.tranche_done = dmabuf_tranche_done, .tranche_target_device = dmabuf_target,
	.tranche_formats = dmabuf_formats, .tranche_flags = dmabuf_flags,
};

static void test_dmabuf(void) {
	struct fixture f;
	setup(&f, true);
	struct feedback_result default_result = {0}, surface_result = {0};
	struct wl_surface *s = wl_compositor_create_surface(f.compositor);
	struct zwp_linux_dmabuf_feedback_v1 *default_feedback =
		zwp_linux_dmabuf_v1_get_default_feedback(f.dmabuf);
	struct zwp_linux_dmabuf_feedback_v1 *surface_feedback =
		zwp_linux_dmabuf_v1_get_surface_feedback(f.dmabuf, s);
	zwp_linux_dmabuf_feedback_v1_add_listener(default_feedback, &dmabuf_feedback_listener,
											 &default_result);
	zwp_linux_dmabuf_feedback_v1_add_listener(surface_feedback, &dmabuf_feedback_listener,
											 &surface_result);
	sync_client(&f);
	assert(default_result.events == 7 && surface_result.events == 7);
	zwp_linux_dmabuf_feedback_v1_destroy(default_feedback);
	zwp_linux_dmabuf_feedback_v1_destroy(surface_feedback);
	int fd = make_pixels(true);
	struct zwp_linux_buffer_params_v1 *p = zwp_linux_dmabuf_v1_create_params(f.dmabuf);
	struct import_result result = {0};
	zwp_linux_buffer_params_v1_add_listener(p, &import_listener, &result);
	zwp_linux_buffer_params_v1_add(p, fd, 0, 0, 16, 0, 0);
	zwp_linux_buffer_params_v1_create(p, 4, 4, 0x34325258, 0);
	sync_client(&f);
	assert(result.buffer && !result.failed);
	wl_surface_attach(s, result.buffer, 0, 0);
	wl_surface_commit(s);
	wl_buffer_destroy(result.buffer);
	zwp_linux_buffer_params_v1_destroy(p);
	sync_client(&f);
	assert(tp_wire_buffer_dmabuf(tp_wire_surface_current(f.surfaces[0])->buffer));
	p = zwp_linux_dmabuf_v1_create_params(f.dmabuf);
	result = (struct import_result){0};
	f.reject_import = true;
	zwp_linux_buffer_params_v1_add_listener(p, &import_listener, &result);
	zwp_linux_buffer_params_v1_add(p, fd, 0, 0, 16, 0, 0);
	zwp_linux_buffer_params_v1_create(p, 4, 4, 0x34325258, 0);
	sync_client(&f);
	assert(result.failed && !result.buffer);
	zwp_linux_buffer_params_v1_destroy(p);
	f.reject_import = false;
	p = zwp_linux_dmabuf_v1_create_params(f.dmabuf);
	zwp_linux_buffer_params_v1_add(p, fd, 0, 0, 16, 0, 0);
	struct wl_buffer *buffer = zwp_linux_buffer_params_v1_create_immed(p, 4, 4, 0x34325258, 0);
	wl_surface_attach(s, buffer, 0, 0);
	wl_surface_commit(s);
	close(fd);
	sync_client(&f);
	assert(f.committed == 2);
	wl_buffer_destroy(buffer);
	zwp_linux_buffer_params_v1_destroy(p);
	wl_surface_destroy(s);
	sync_client(&f);
	finish(&f);
}

static void test_protocol_error(void) {
	struct fixture f;
	setup(&f, false);
	struct wl_surface *s = wl_compositor_create_surface(f.compositor);
	wl_surface_set_buffer_scale(s, 0);
	int rc = 0;
	for (unsigned i = 0; i < 100 && rc >= 0; i++)
		rc = pump(&f);
	assert(rc < 0 && wl_display_get_error(f.client) == EPROTO);
	assert(wl_display_get_protocol_error(f.client, NULL, NULL) == WL_SURFACE_ERROR_INVALID_SCALE);
	wl_proxy_destroy((struct wl_proxy *)s);
	finish(&f);
}

static unsigned open_fd_count(void) {
	DIR *dir = opendir("/proc/self/fd");
	assert(dir);
	unsigned count = 0;
	while (readdir(dir))
		count++;
	closedir(dir);
	return count;
}

struct output_trace {
	unsigned geometry, mode, scale, name, description, done, logical, xdg_done;
	unsigned own_order, *order;
};

static void output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
	int32_t w, int32_t h, int32_t subpixel, const char *make, const char *model,
	int32_t transform) {
	struct output_trace *t = data;
	assert(!x && !y && w == 300 && h == 200 && transform == 1);
	t->geometry++;
}

static void output_mode(void *data, struct wl_output *o, uint32_t flags,
	int32_t w, int32_t h, int32_t refresh) {
	struct output_trace *t = data;
	assert(flags == WL_OUTPUT_MODE_CURRENT && w == 1920 && h == 1080 && refresh == 60000);
	t->mode++;
}

static void output_done(void *data, struct wl_output *o) {
	struct output_trace *t = data;
	t->done++;
	t->own_order = ++*t->order;
}

static void output_scale(void *data, struct wl_output *o, int32_t scale) {
	struct output_trace *t = data;
	assert(scale == 2);
	t->scale++;
}

static void output_name(void *data, struct wl_output *o, const char *name) {
	assert(!strcmp(name, "DP-1"));
	((struct output_trace *)data)->name++;
}

static void output_description(void *data, struct wl_output *o, const char *description) {
	assert(!strcmp(description, "Display") || !strcmp(description, "Updated"));
	((struct output_trace *)data)->description++;
}

static const struct wl_output_listener output_listener = {
	output_geometry, output_mode, output_done, output_scale, output_name, output_description,
};

static void logical_position(void *data, struct zxdg_output_v1 *o, int32_t x, int32_t y) {
	struct output_trace *t = data;
	assert((x == -640 || x == -700) && y == 12);
	t->logical++;
	t->own_order = ++*t->order;
}

static void logical_size(void *data, struct zxdg_output_v1 *o, int32_t w, int32_t h) {
	assert(w == 720 && h == 1280);
}

static void xdg_done(void *data, struct zxdg_output_v1 *o) {
	((struct output_trace *)data)->xdg_done++;
}

static void xdg_name(void *data, struct zxdg_output_v1 *o, const char *name) {
	output_name(data, NULL, name);
}

static void xdg_description(void *data, struct zxdg_output_v1 *o, const char *description) {
	output_description(data, NULL, description);
}

static const struct zxdg_output_v1_listener xdg_listener = {
	logical_position, logical_size, xdg_done, xdg_name, xdg_description,
};

struct surface_outputs {
	struct wl_output *instance[3];
	unsigned entered, left, synced, presented;
};

static unsigned instance_bit(const struct surface_outputs *s, struct wl_output *o) {
	for (unsigned i = 0; i < 3; i++)
		if (s->instance[i] == o)
			return 1u << i;
	assert(!"unexpected wl_output instance");
	return 0;
}

static void entered(void *data, struct wl_surface *surface, struct wl_output *o) {
	struct surface_outputs *s = data;
	unsigned bit = instance_bit(s, o);
	assert(!(s->entered & bit));
	s->entered |= bit;
}

static void left(void *data, struct wl_surface *surface, struct wl_output *o) {
	struct surface_outputs *s = data;
	unsigned bit = instance_bit(s, o);
	assert((s->entered & bit) && !(s->left & bit));
	s->left |= bit;
}

static const struct wl_surface_listener surface_output_listener = {
	.enter = entered, .leave = left,
};

static void sync_output(void *data, struct wp_presentation_feedback *feedback,
	struct wl_output *output) {
	struct surface_outputs *s = data;
	unsigned bit = instance_bit(s, output);
	assert(!(s->synced & bit));
	s->synced |= bit;
}

static void output_presented(void *data, struct wp_presentation_feedback *feedback,
	uint32_t hi, uint32_t lo, uint32_t nsec, uint32_t refresh,
	uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	struct surface_outputs *s = data;
	assert(s->synced == 7 && lo == 12);
	s->presented++;
	wp_presentation_feedback_destroy(feedback);
}

static const struct wp_presentation_feedback_listener output_feedback_listener = {
	.sync_output = sync_output, .presented = output_presented,
};

static void test_outputs(void) {
	struct fixture f;
	setup(&f, false);
	struct tp_wire_output_state state = {
		.name = "DP-1", .description = "Display", .make = "Example", .model = "Panel",
		.width = 1920, .height = 1080, .refresh_mhz = 60000,
		.mm_width = 300, .mm_height = 200, .scale = 2, .transform = 1,
		.x = -640, .y = 12, .logical_width = 720, .logical_height = 1280,
	};
	struct tp_wire_output *output = tp_wire_output_create(f.server, &state);
	assert(output && !tp_wire_output_create(f.server, &state));
	struct wl_surface *surface = wl_compositor_create_surface(f.compositor);
	struct surface_outputs events = {0};
	wl_surface_add_listener(surface, &surface_output_listener, &events);
	sync_client(&f);
	assert(f.output_name && f.output_manager_name);
	assert(tp_wire_surface_output(f.surfaces[0], output, true));

	unsigned order = 0;
	struct output_trace core[3] = {{.order = &order}, {.order = &order}, {.order = &order}};
	struct output_trace xdg[3] = {{.order = &order}, {.order = &order}, {.order = &order}};
	struct zxdg_output_manager_v1 *manager3 = wl_registry_bind(f.registry,
		f.output_manager_name, &zxdg_output_manager_v1_interface, 3);
	struct zxdg_output_manager_v1 *manager2 = wl_registry_bind(f.registry,
		f.output_manager_name, &zxdg_output_manager_v1_interface, 2);
	struct zxdg_output_v1 *logical[3];
	for (unsigned i = 0; i < 3; i++) {
		events.instance[i] = wl_registry_bind(f.registry, f.output_name,
			&wl_output_interface, i == 2 ? 1 : 4);
		wl_output_add_listener(events.instance[i], &output_listener, &core[i]);
		logical[i] = zxdg_output_manager_v1_get_xdg_output(i == 1 ? manager2 : manager3,
			events.instance[i]);
		zxdg_output_v1_add_listener(logical[i], &xdg_listener, &xdg[i]);
	}
	sync_client(&f);
	assert(events.entered == 7 && core[0].done == 2 && core[1].done == 1 && !core[2].done);
	assert(core[0].geometry == 1 && core[0].mode == 1 && core[0].scale == 1 &&
		core[0].name == 1 && core[0].description == 1 && !core[2].scale);
	assert(!xdg[0].xdg_done && xdg[0].own_order < core[0].own_order &&
		xdg[1].xdg_done == 1 && xdg[2].xdg_done == 1);

	int sockets[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) == 0);
	assert(tp_wire_display_adopt(f.server, sockets[0], 0));
	struct fixture other = {.loop = f.loop, .client = wl_display_connect_to_fd(sockets[1])};
	assert(other.client);
	other.registry = wl_display_get_registry(other.client);
	wl_registry_add_listener(other.registry, &registry_listener, &other);
	sync_client(&other);
	assert(other.output_name == f.output_name);
	struct output_trace other_trace = {.order = &order};
	struct wl_output *other_output = wl_registry_bind(other.registry,
		other.output_name, &wl_output_interface, 4);
	wl_output_add_listener(other_output, &output_listener, &other_trace);
	sync_client(&other);
	assert(other_trace.done == 1);

	assert(tp_wire_output_update(output, &state));
	state.x = -700;
	state.description = "Updated";
	assert(tp_wire_output_update(output, &state));
	assert(tp_wire_surface_output(f.surfaces[0], output, true));
	wp_presentation_feedback_add_listener(wp_presentation_feedback(f.presentation, surface),
		&output_feedback_listener, &events);
	wl_surface_commit(surface);
	sync_client(&f);
	assert(core[0].done == 3 && core[1].done == 2 && xdg[0].logical == 2 &&
		xdg[0].own_order < core[0].own_order && xdg[0].description == 2 &&
		xdg[1].description == 1 && xdg[1].xdg_done == 2 && xdg[2].xdg_done == 2);
	struct tp_wire_presentation *sample = tp_wire_surface_sample(f.surfaces[0]);
	tp_wire_presentation_finish(sample, &(struct tp_wire_presented){.timestamp.tv_sec = 12},
		output);
	sync_client(&f);
	assert(events.presented == 1);

	/* A queued bind can race global_remove. Its ID stays a valid release target. */
	struct output_trace raced = {.order = &order};
	struct wl_output *late = wl_registry_bind(f.registry, f.output_name, &wl_output_interface, 4);
	wl_output_add_listener(late, &output_listener, &raced);
	tp_wire_output_remove(output);
	sync_client(&f);
	assert(events.left == 7 && f.removed_output == f.output_name);
	assert(!raced.geometry && !raced.done);
	for (unsigned i = 0; i < 3; i++) {
		zxdg_output_v1_destroy(logical[i]);
		if (i == 2)
			wl_output_destroy(events.instance[i]);
		else
			wl_output_release(events.instance[i]);
	}
	wl_output_release(late);
	zxdg_output_manager_v1_destroy(manager3);
	zxdg_output_manager_v1_destroy(manager2);
	wl_surface_destroy(surface);
	sync_client(&f);
	sync_client(&other);
	assert(other_trace.done == 2 && other.removed_output == other.output_name);
	wl_output_release(other_output);
	sync_client(&other);
	disconnect_fixture(&other);
	finish(&f);
}

int main(void) {
	unsigned initial_fds = open_fd_count();
	test_shm_and_extensions();
	test_shm_consumed_on_upload();
	test_subsurfaces();
	test_outputs();
	test_dmabuf();
	test_protocol_error();
	assert(open_fd_count() == initial_fds);
	puts("native surface interop passed");
	return 0;
}
