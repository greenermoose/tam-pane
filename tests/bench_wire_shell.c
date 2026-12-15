/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/surface.h"
#include "wire_shell_client.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>

enum { WINDOWS = 32, ROUNDS = 10, WARMUP = 32, SAMPLES = 200 };

struct benchmark;
struct window_pair {
	struct shell_window client;
	struct tp_wire_window *native;
};

struct benchmark {
	struct shell_client client;
	tam_loop_t *loop;
	struct tp_wire_display *native;
	struct window_pair windows[WINDOWS];
	unsigned created, count;
};

struct measurement {
	uint64_t cpu, elapsed;
};

static uint64_t nanos(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	shell_global(data, r, name, interface, version);
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void initial(struct tp_wire_window *w, void *data) {
	struct benchmark *b = data;
	assert(b->created < b->count);
	b->windows[b->created++].native = w;
	assert(tp_wire_window_configure(w, &(struct tp_wire_toplevel_configure){.width = 32, .height = 32}));
}

static void dispatch(struct benchmark *b) {
	assert(tam_loop_iterate(b->loop, 0) == 0);
}

static void cycle(struct benchmark *b) {
	assert(wl_display_flush(b->client.peer.display) >= 0);
	dispatch(b);
	assert(read_peer(b->client.peer.display) >= 0);
}

static void setup(struct benchmark *b) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	b->loop = tam_loop_new();
	b->native = tp_wire_display_create(b->loop);
	assert(b->native && tp_wire_surface_enable(b->native, NULL));
	assert(tp_wire_shell_enable(b->native, &(struct tp_wire_shell_options){
		.initial = initial, .data = b}));
	assert(tp_wire_display_adopt(b->native, fd[0], 0));
	b->client.version = 5;
	struct wl_display *client = wl_display_connect_to_fd(fd[1]);
	b->client.peer.display = client;
	assert(client);
	b->client.peer.registry = wl_display_get_registry(client);
	wl_registry_add_listener(b->client.peer.registry, &globals, &b->client);
	for (unsigned i = 0; i < 4; ++i)
		cycle(b);
	assert(b->client.wm && b->client.shm);
	for (unsigned i = 0; i < b->count; ++i) {
		struct shell_window *w = &b->windows[i].client;
		shell_toplevel_make(&b->client, w);
		wl_surface_commit(w->surface);
	}
	for (unsigned i = 0; i < 4; ++i)
		cycle(b);
	assert(b->created == b->count);
	struct wl_buffer *buffer = shell_buffer(&b->client);
	for (unsigned i = 0; i < b->count; ++i) {
		struct shell_window *w = &b->windows[i].client;
		assert(w->count == 1 && w->role_count == 1 && w->capabilities == 1);
		xdg_surface_ack_configure(w->xdg, w->serial);
		wl_surface_attach(w->surface, buffer, 0, 0);
		wl_surface_commit(w->surface);
		w->trace = w->events = 0;
	}
	wl_buffer_destroy(buffer);
	for (unsigned i = 0; i < 4; ++i)
		cycle(b);
	for (unsigned i = 0; i < b->count; ++i)
		assert(tp_wire_window_current(b->windows[i].native)->mapped);
}

static struct measurement sample(struct benchmark *b, unsigned n) {
	int width = 40 + n % 53, height = 60 + n % 37;
	uint32_t active = n % 2;
	uint64_t start = nanos(CLOCK_MONOTONIC);
	uint64_t cpu = nanos(CLOCK_THREAD_CPUTIME_ID);
	for (unsigned i = 0; i < b->count; ++i) {
		struct window_pair *p = &b->windows[i];
		assert(tp_wire_window_configure(p->native, &(struct tp_wire_toplevel_configure){
			.width = width, .height = height, .states = active << XDG_TOPLEVEL_STATE_ACTIVATED}));
	}
	dispatch(b);
	uint64_t server = nanos(CLOCK_THREAD_CPUTIME_ID) - cpu;
	assert(read_peer(b->client.peer.display) >= 0);
	for (unsigned i = 0; i < b->count; ++i) {
		struct shell_window *w = &b->windows[i].client;
		assert(w->count == n + 2 && w->role_count == w->count &&
			w->width == width && w->height == height &&
			w->states == (active << XDG_TOPLEVEL_STATE_ACTIVATED));
		xdg_surface_ack_configure(w->xdg, w->serial);
		wl_surface_commit(w->surface);
	}
	assert(wl_display_flush(b->client.peer.display) >= 0);
	cpu = nanos(CLOCK_THREAD_CPUTIME_ID);
	dispatch(b);
	server += nanos(CLOCK_THREAD_CPUTIME_ID) - cpu;
	uint64_t elapsed = nanos(CLOCK_MONOTONIC) - start;
	for (unsigned i = 0; i < b->count; ++i) {
		struct window_pair *p = &b->windows[i];
		assert(tp_wire_window_current(p->native)->serial == p->client.serial);
		assert(tp_wire_window_current(p->native)->states == p->client.states);
	}
	return (struct measurement){server, elapsed};
}

static void teardown(struct benchmark *b) {
	for (unsigned i = 0; i < b->count; ++i)
		shell_toplevel_destroy(&b->windows[i].client);
	xdg_wm_base_destroy(b->client.wm);
	wl_shm_destroy(b->client.shm);
	wl_compositor_destroy(b->client.peer.compositor);
	wl_registry_destroy(b->client.peer.registry);
	cycle(b);
	wl_display_disconnect(b->client.peer.display);
	tp_wire_display_destroy(b->native);
	tam_loop_free(b->loop);
}

static int compare(const void *lhs, const void *rhs) {
	uint64_t a = *(const uint64_t *)lhs, b = *(const uint64_t *)rhs;
	return (a > b) - (a < b);
}

static void run(unsigned count) {
	uint64_t cpu[ROUNDS * SAMPLES], elapsed[ROUNDS * SAMPLES];
	for (unsigned round = 0; round < ROUNDS; ++round) {
		struct benchmark b = {.count = count};
		setup(&b);
		for (unsigned n = 0; n < WARMUP + SAMPLES; ++n) {
			struct measurement m = sample(&b, n);
			if (n >= WARMUP) {
				unsigned i = round * SAMPLES + n - WARMUP;
				cpu[i] = m.cpu;
				elapsed[i] = m.elapsed;
			}
		}
		for (unsigned i = 0; i < count; ++i)
			assert(b.windows[i].client.events == 5 * (WARMUP + SAMPLES));
		teardown(&b);
	}
	qsort(cpu, ROUNDS * SAMPLES, sizeof(uint64_t), compare);
	qsort(elapsed, ROUNDS * SAMPLES, sizeof(uint64_t), compare);
	printf("%u windows, tam-pane: %.1f ns median server CPU/configure, %.2f us p95 batch latency\n",
		count,
		(double)cpu[ROUNDS * SAMPLES / 2] / count,
		elapsed[ROUNDS * SAMPLES * 95 / 100] / 1000.0);
}

int main(void) {
	run(1);
	run(WINDOWS);
}
