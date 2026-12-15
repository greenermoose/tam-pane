/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "wire_seat_client.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200, BATCH = 32 };

struct bench {
	struct wire_peer peer;
	struct pointer_trace trace;
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *surface;
};

struct result {
	uint64_t cpu, latency, hash;
};

static uint64_t clock_ns(clockid_t clock) {
	struct timespec t;
	assert(clock_gettime(clock, &t) == 0);
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	seat_global(data, r, name, interface, version);
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void native_created(struct tp_wire_surface *surface, void *data) {
	((struct bench *)data)->surface = surface;
}

static void dispatch_server(struct bench *b) {
	assert(tam_loop_iterate(b->loop, 0) == 0);
}

static void roundtrip(struct bench *b) {
	bool seen = false;
	wl_callback_add_listener(wl_display_sync(b->peer.display), &sync_listener, &seen);
	for (unsigned i = 0; i < 100 && !seen; i++) {
		assert(wl_display_flush(b->peer.display) >= 0);
		dispatch_server(b);
		assert(read_peer(b->peer.display) >= 0);
	}
	assert(seen);
}

static void setup(struct bench *b) {
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	b->loop = tam_loop_new();
	b->display = tp_wire_display_create(b->loop);
	assert(b->display && tp_wire_surface_enable(b->display,
		&(struct tp_wire_surface_options){.created = native_created, .data = b}));
	b->seat = tp_wire_seat_enable(b->display, &(struct tp_wire_seat_options){.name = "seat0"});
	assert(b->seat && tp_wire_seat_capabilities(b->seat, TP_WIRE_POINTER));
	assert(tp_wire_display_adopt(b->display, pair[0], 0));
	b->peer.version = 9;
	b->peer.display = wl_display_connect_to_fd(pair[1]);
	assert(b->peer.display);
	b->peer.registry = wl_display_get_registry(b->peer.display);
	wl_registry_add_listener(b->peer.registry, &globals, &b->peer);
	roundtrip(b);
	assert(b->peer.compositor && b->peer.seat);
}

static void emit_batch(struct bench *b, bool wheel, uint32_t start) {
	for (unsigned i = 0; i < BATCH; i++) {
		uint32_t time = start + i;
		tp_wire_seat_motion(b->seat, time, 256 * (int32_t)time, -128);
		if (wheel) {
			tp_wire_seat_button(b->seat, time, BTN_LEFT, !(time % 2));
			tp_wire_seat_scroll(b->seat, &(struct tp_wire_scroll){
				.time = time, .distance = 256, .value120 = 30,
			});
		}
		tp_wire_seat_pointer_frame(b->seat);
	}
}

static void run(bool wheel, struct result *results) {
	struct bench b = {0};
	setup(&b);
	struct wl_pointer *pointer = wl_seat_get_pointer(b.peer.seat);
	wl_pointer_add_listener(pointer, &pointer_listener, &b.trace);
	struct wl_surface *surface = wl_compositor_create_surface(b.peer.compositor);
	roundtrip(&b);
	assert(b.peer.capabilities == WL_SEAT_CAPABILITY_POINTER);
	assert(b.surface);
	tp_wire_seat_pointer_focus(b.seat, b.surface, 0, 0);
	roundtrip(&b);
	assert(b.trace.focus == surface && b.trace.enters == 1);
	for (unsigned n = 0; n < WARMUP + SAMPLES; n++) {
		b.trace = (struct pointer_trace){.focus = surface};
		uint64_t wall = clock_ns(CLOCK_MONOTONIC);
		uint64_t cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID);
		emit_batch(&b, wheel, n * BATCH + 2);
		dispatch_server(&b);
		cpu = clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu;
		for (unsigned i = 0; b.trace.frames < BATCH && i < 100; i++)
			assert(read_peer(b.peer.display) >= 0);
		uint64_t latency = clock_ns(CLOCK_MONOTONIC) - wall;
		assert(b.trace.frames == BATCH && b.trace.motions == BATCH);
		assert(b.trace.buttons == (wheel ? BATCH : 0));
		assert(b.trace.axes == b.trace.buttons && b.trace.value120 == b.trace.buttons &&
			b.trace.sources == b.trace.buttons && b.trace.directions == b.trace.buttons);
		if (n >= WARMUP)
			results[n - WARMUP] = (struct result){cpu, latency, b.trace.hash};
	}
	wl_pointer_release(pointer);
	wl_surface_destroy(surface);
	wl_seat_release(b.peer.seat);
	wl_compositor_destroy(b.peer.compositor);
	wl_registry_destroy(b.peer.registry);
	wl_display_disconnect(b.peer.display);
	tp_wire_display_destroy(b.display);
	tam_loop_free(b.loop);
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(void) {
	enum { COUNT = ROUNDS * SAMPLES };
	for (unsigned wheel = 0; wheel < 2; wheel++) {
		struct result results[COUNT];
		for (unsigned round = 0; round < ROUNDS; round++)
			run(wheel, &results[round * SAMPLES]);
		uint64_t cpu[COUNT], latency[COUNT];
		for (unsigned i = 0; i < COUNT; i++) {
			cpu[i] = results[i].cpu;
			latency[i] = results[i].latency;
		}
		qsort(cpu, COUNT, sizeof(cpu[0]), compare);
		qsort(latency, COUNT, sizeof(latency[0]), compare);
		printf("native %s: n=%u median server ns/sample=%.1f p95 batch us=%.2f\n",
			wheel ? "motion/buttons/wheel" : "motion",
			COUNT, (double)cpu[COUNT / 2] / BATCH, latency[COUNT * 95 / 100 - 1] / 1000.0);
	}
}
