/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main test_wire_lock_idle_main
#include "test_wire_lock_idle.c"
#undef main

#include <stdlib.h>
#include <time.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200, MAX_NOTICES = 32 };

struct benchmark {
	struct fixture native;
	struct client client;
	struct idle_trace traces[MAX_NOTICES];
	struct ext_idle_notification_v1 *notices[MAX_NOTICES];
};

static void dispatch(struct benchmark *b) {
	assert(tam_loop_iterate(b->native.loop, 0) == 0);
}

static void roundtrip(struct benchmark *b) {
	struct wl_display *d = b->client.peer.display;
	bool done = false;
	wl_callback_add_listener(wl_display_sync(d), &sync_listener, &done);
	for (unsigned i = 0; i < 64 && !done; ++i) {
		assert(wl_display_flush(d) >= 0);
		dispatch(b);
		assert(read_peer(d) >= 0);
	}
	assert(done);
}

static void setup(struct benchmark *b, unsigned count, bool ready) {
	struct client *c = &b->client;
	fixture_init(&b->native);
	connect_client(&b->native, c, 0);
	assert(c->peer.seat && c->idle);
	for (unsigned i = 0; i < count; ++i) {
		struct ext_idle_notification_v1 *n = ext_idle_notifier_v1_get_idle_notification(
			c->idle, ready ? 0 : 60000, c->peer.seat);
		b->notices[i] = n;
		ext_idle_notification_v1_add_listener(n, &idle_events, &b->traces[i]);
	}
	roundtrip(b);
}

static uint64_t ns(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int compare_times(const void *a, const void *b) {
	uint64_t left = *(const uint64_t *)a, right = *(const uint64_t *)b;
	return (left > right) - (left < right);
}

static void measure(unsigned count, bool ready, uint64_t *cpu, uint64_t *latency) {
	struct benchmark b = {0};
	setup(&b, count, ready);
	for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
		uint64_t start = ns(CLOCK_MONOTONIC), server_start = ns(CLOCK_THREAD_CPUTIME_ID);
		tp_wire_idle_activity(b.native.display);
		dispatch(&b);
		uint64_t server_cost = ns(CLOCK_THREAD_CPUTIME_ID) - server_start;
		assert(read_peer(b.client.peer.display) >= 0);
		uint64_t elapsed = ns(CLOCK_MONOTONIC) - start;
		for (unsigned n = 0; n < count; ++n) {
			assert(b.traces[n].resumed == (ready ? i + 1 : 0));
			assert(b.traces[n].idled == (ready ? i + 2 : 0));
		}
		if (i >= WARMUP) {
			cpu[i - WARMUP] = server_cost;
			latency[i - WARMUP] = elapsed;
		}
	}
	for (unsigned i = 0; i < count; ++i)
		wl_proxy_destroy((struct wl_proxy *)b.notices[i]);
	close_peer(&b.client);
	fixture_finish(&b.native);
}

int main(void) {
	for (unsigned ready = 0; ready <= 1; ++ready) {
		for (unsigned count = 1; count <= MAX_NOTICES; count *= MAX_NOTICES) {
			uint64_t cpu[ROUNDS * SAMPLES], latency[ROUNDS * SAMPLES];
			for (unsigned r = 0; r < ROUNDS; ++r)
				measure(count, ready, cpu + r * SAMPLES, latency + r * SAMPLES);
			{
				unsigned total = ROUNDS * SAMPLES;
				qsort(cpu, total, sizeof(uint64_t), compare_times);
				qsort(latency, total, sizeof(uint64_t), compare_times);
				printf("%s %2u %-8s median CPU %.2f us p95 client latency %.2f us\n",
					ready ? "events" : "pending", count, "tam-pane",
					cpu[total / 2] / 1000., latency[total * 95 / 100 - 1] / 1000.);
			}
		}
	}
}
