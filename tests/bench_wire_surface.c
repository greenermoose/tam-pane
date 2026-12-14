/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/surface.h"

#include <assert.h>
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-client-core.h>
#include <wayland-client-protocol.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_shm.h>
#include <wlr/types/wlr_subcompositor.h>

enum { BATCH = 32, CHILDREN_PER_PARENT = 4, BUFFERS = BATCH + 1,
	   WARMUP = 32, SAMPLES = 200, ROUNDS = 10 };

struct reference_surface {
	struct wl_listener commit, destroy;
	struct wlr_surface *surface;
	struct wlr_buffer *buffer;
};
struct bench {
	struct wl_display *client, *reference;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_subcompositor *subcompositor;
	struct wl_shm *shm;
	tam_loop_t *loop;
	struct tp_wire_display *native;
	struct wl_buffer *buffers[BUFFERS];
	bool busy[BUFFERS];
	unsigned next;
	struct wl_listener new_surface;
	struct reference_surface surfaces[2];
	unsigned surface_count;
};
struct result { uint64_t cpu, latency; };

static uint64_t now(clockid_t clock) {
	struct timespec t;
	assert(clock_gettime(clock, &t) == 0);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
				   const char *iface, uint32_t version) {
	struct bench *b = data;
	if (!strcmp(iface, "wl_compositor"))
		b->compositor = wl_registry_bind(r, name, &wl_compositor_interface, 6);
	else if (!strcmp(iface, "wl_subcompositor"))
		b->subcompositor = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(iface, "wl_shm"))
		b->shm = wl_registry_bind(r, name, &wl_shm_interface, 2);
}
static void global_remove(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry = { global, global_remove };

static void done(void *data, struct wl_callback *cb, uint32_t serial) {
	*(bool *)data = true;
	wl_callback_destroy(cb);
}
static const struct wl_callback_listener callback = { done };

static void released(void *data, struct wl_buffer *buffer) {
	bool *busy = data;
	assert(*busy);
	*busy = false;
}
static const struct wl_buffer_listener release_listener = { released };

static uint64_t roundtrip(struct bench *b) {
	bool seen = false;
	wl_callback_add_listener(wl_display_sync(b->client), &callback, &seen);
	uint64_t cpu = 0;
	for (unsigned attempt = 0; attempt < 100 && !seen; attempt++) {
		assert(wl_display_flush(b->client) >= 0);
		uint64_t start = now(CLOCK_THREAD_CPUTIME_ID);
		if (b->native)
			assert(tam_loop_iterate(b->loop, 0) == 0);
		else {
			assert(wl_event_loop_dispatch(wl_display_get_event_loop(b->reference), 0) == 0);
			wl_display_flush_clients(b->reference);
		}
		cpu += now(CLOCK_THREAD_CPUTIME_ID) - start;
		struct pollfd pfd = { wl_display_get_fd(b->client), POLLIN, 0 };
		assert(poll(&pfd, 1, 0) >= 0);
		if (pfd.revents)
			assert(wl_display_dispatch(b->client) >= 0);
	}
	assert(seen);
	return cpu;
}

static void reference_commit(struct wl_listener *listener, void *data) {
	struct reference_surface *surface = wl_container_of(listener, surface, commit);
	if (!(surface->surface->current.committed & WLR_SURFACE_STATE_BUFFER))
		return;
	struct wlr_buffer *next = surface->surface->current.buffer;
	if (next)
		wlr_buffer_lock(next);
	wlr_buffer_unlock(surface->buffer);
	surface->buffer = next;
}

static void reference_destroy(struct wl_listener *listener, void *data) {
	struct reference_surface *surface = wl_container_of(listener, surface, destroy);
	wlr_buffer_unlock(surface->buffer);
	wl_list_remove(&surface->commit.link);
	wl_list_remove(&surface->destroy.link);
}

static void reference_created(struct wl_listener *listener, void *data) {
	struct bench *b = wl_container_of(listener, b, new_surface);
	assert(b->surface_count < 2);
	struct reference_surface *surface = &b->surfaces[b->surface_count++];
	surface->surface = data;
	surface->commit.notify = reference_commit;
	surface->destroy.notify = reference_destroy;
	wl_signal_add(&surface->surface->events.commit, &surface->commit);
	wl_signal_add(&surface->surface->events.destroy, &surface->destroy);
}

static void setup(struct bench *b, bool native) {
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	if (native) {
		b->loop = tam_loop_new();
		b->native = tp_wire_display_create(b->loop);
		assert(b->native && tp_wire_surface_enable(b->native, NULL));
		assert(tp_wire_display_adopt(b->native, pair[0], 0));
	} else {
		b->reference = wl_display_create();
		const uint32_t formats[] = { DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888 };
		assert(b->reference);
		struct wlr_compositor *compositor = wlr_compositor_create(b->reference, 6, NULL);
		assert(compositor);
		b->new_surface.notify = reference_created;
		wl_signal_add(&compositor->events.new_surface, &b->new_surface);
		assert(wlr_subcompositor_create(b->reference));
		assert(wlr_shm_create(b->reference, 2, formats, 2));
		assert(wl_client_create(b->reference, pair[0]));
	}
	b->client = wl_display_connect_to_fd(pair[1]);
	assert(b->client);
	b->registry = wl_display_get_registry(b->client);
	wl_registry_add_listener(b->registry, &registry, b);
	roundtrip(b);
	assert(b->compositor && b->subcompositor && b->shm);
	int fd = memfd_create("surface-benchmark", MFD_ALLOW_SEALING | MFD_CLOEXEC);
	const int area = 64 * 64 * 4;
	assert(fd >= 0 && ftruncate(fd, area * BUFFERS) == 0);
	assert(fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(b->shm, fd, area * BUFFERS);
	close(fd);
	for (unsigned i = 0; i < BUFFERS; i++) {
		b->buffers[i] = wl_shm_pool_create_buffer(pool, area * i, 64, 64, 64 * 4, WL_SHM_FORMAT_ARGB8888);
		wl_buffer_add_listener(b->buffers[i], &release_listener, &b->busy[i]);
	}
	wl_shm_pool_destroy(pool);
}

static void run(bool native, bool synchronized, struct result *result) {
	struct bench b = {0};
	setup(&b, native);
	struct wl_surface *root = wl_compositor_create_surface(b.compositor);
	struct wl_surface *surface = root;
	struct wl_subsurface *role = NULL;
	if (synchronized) {
		surface = wl_compositor_create_surface(b.compositor);
		role = wl_subcompositor_get_subsurface(b.subcompositor, surface, root);
	}
	roundtrip(&b);
	for (unsigned sample = 0; sample < WARMUP + SAMPLES; sample++) {
		uint64_t start = now(CLOCK_MONOTONIC);
		for (unsigned i = 0; i < BATCH; i++) {
			unsigned n = b.next++ % BUFFERS;
			assert(!b.busy[n]);
			b.busy[n] = true;
			wl_surface_attach(surface, b.buffers[n], 0, 0);
			wl_surface_damage_buffer(surface, 0, 0, 32, 32);
			wl_surface_commit(surface);
			if (synchronized && (i + 1) % CHILDREN_PER_PARENT == 0)
				wl_surface_commit(root);
		}
		uint64_t cpu = roundtrip(&b);
		uint64_t latency = now(CLOCK_MONOTONIC) - start;
		for (unsigned i = 0; i < BUFFERS; i++)
			assert(b.busy[i] == (i == (b.next - 1) % BUFFERS));
		if (sample >= WARMUP)
			result[sample - WARMUP] = (struct result){ cpu, latency };
	}
	wl_surface_attach(surface, NULL, 0, 0);
	wl_surface_commit(surface);
	if (synchronized)
		wl_surface_commit(root);
	roundtrip(&b);
	for (unsigned i = 0; i < BUFFERS; i++) {
		assert(!b.busy[i]);
		wl_buffer_destroy(b.buffers[i]);
	}
	if (role) {
		wl_subsurface_destroy(role);
		wl_surface_destroy(surface);
	}
	wl_surface_destroy(root);
	wl_shm_release(b.shm);
	wl_subcompositor_destroy(b.subcompositor);
	wl_compositor_destroy(b.compositor);
	wl_registry_destroy(b.registry);
	roundtrip(&b);
	wl_display_disconnect(b.client);
	if (native) {
		tp_wire_display_destroy(b.native);
		tam_loop_free(b.loop);
	} else {
		wl_display_destroy_clients(b.reference);
		wl_list_remove(&b.new_surface.link);
		wl_display_destroy(b.reference);
	}
}

static int compare(const void *a, const void *b) {
	uint64_t lhs = *(const uint64_t *)a, rhs = *(const uint64_t *)b;
	return (lhs > rhs) - (lhs < rhs);
}

int main(void) {
	enum { COUNT = ROUNDS * SAMPLES };
	for (unsigned mode = 0; mode < 2; mode++) {
		struct result results[2][COUNT];
		for (unsigned round = 0; round < ROUNDS; round++) {
			unsigned first = round % 2;
			run(first, mode, results[first] + round * SAMPLES);
			run(!first, mode, results[!first] + round * SAMPLES);
		}
		for (unsigned native = 0; native < 2; native++) {
			uint64_t cpu[COUNT], latency[COUNT];
			for (unsigned i = 0; i < COUNT; i++) {
				cpu[i] = results[native][i].cpu;
				latency[i] = results[native][i].latency;
			}
			qsort(cpu, COUNT, sizeof(cpu[0]), compare);
			qsort(latency, COUNT, sizeof(latency[0]), compare);
			unsigned commits = BATCH + (mode ? BATCH / CHILDREN_PER_PARENT : 0);
			printf("%s %s: n=%u median server ns/commit=%.1f p95 batch us=%.2f\n",
				   native ? "native" : "wlroots", mode ? "sync child" : "steady SHM",
				   COUNT, (double)cpu[COUNT / 2] / commits, latency[COUNT * 95 / 100 - 1] / 1000.0);
		}
	}
	return 0;
}
