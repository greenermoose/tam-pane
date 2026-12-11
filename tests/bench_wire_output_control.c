/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main test_wire_output_control_main
#include "test_wire_output_control.c"
#undef main

#include <time.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/types/wlr_output_management_v1.h>

enum { ROUNDS = 6, WARMUP = 32, SAMPLES = 200, MAX_CLIENTS = 8 };

struct bench {
	struct fixture native;
	struct wl_display *reference;
	struct wlr_backend *backend;
	struct wlr_output_manager_v1 *manager;
	struct wlr_output *outputs[3];
	struct client clients[MAX_CLIENTS];
	size_t heads, listeners;
};

struct results {
	uint64_t publish[ROUNDS * SAMPLES], cpu[ROUNDS * SAMPLES], latency[ROUNDS * SAMPLES];
};

static void publish(struct bench *b, int32_t x) {
	if (b->reference) {
		struct wlr_output_configuration_v1 *cfg = wlr_output_configuration_v1_create();
		assert(cfg);
		for (size_t i = 0; i < b->heads; ++i) {
			struct wlr_output_configuration_head_v1 *h =
				wlr_output_configuration_head_v1_create(cfg, b->outputs[i]);
			assert(h);
			h->state.enabled = true;
			h->state.x = i ? 0 : x;
		}
		wlr_output_manager_v1_set_configuration(b->manager, cfg);
	} else {
		b->native.specs[0].config.x = x;
		assert(tp_wire_output_control_publish(b->native.display, b->native.specs, b->heads));
	}
}

static void dispatch(struct bench *b) {
	if (b->reference) {
		assert(wl_event_loop_dispatch(wl_display_get_event_loop(b->reference), 0) == 0);
		wl_display_flush_clients(b->reference);
	} else {
		assert(tam_loop_iterate(b->native.loop, 0) == 0);
	}
}

static void setup(struct bench *b, bool reference) {
	if (reference) {
		b->reference = wl_display_create();
		assert(b->reference);
		b->backend = wlr_headless_backend_create(wl_display_get_event_loop(b->reference));
		b->manager = wlr_output_manager_v1_create(b->reference);
		assert(b->backend && b->manager);
		for (size_t i = 0; i < b->heads; ++i) {
			b->outputs[i] = wlr_headless_add_output(b->backend, 1920, 1080);
			assert(b->outputs[i]);
		}
	} else {
		fixture_init(&b->native, b->heads);
		for (size_t i = 0; i < b->heads; ++i) {
			b->native.specs[i].config.mode.key = 0;
			b->native.specs[i].mode_count = 0;
		}
	}
	publish(b, 0);
	for (size_t i = 0; i < b->listeners; ++i) {
		struct client *c = &b->clients[i];
		if (!reference) {
			connect_client(&b->native, c, 4);
			continue;
		}
		int fd[2];
		assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
		assert(wl_client_create(b->reference, fd[0]));
		client_init(c, fd[1], 4);
		for (int pass = 0; pass < 32 && !c->dones; ++pass) {
			assert(wl_display_flush(c->display) >= 0);
			dispatch(b);
			assert(read_peer(c->display) >= 0);
		}
		assert(c->count == b->heads && c->dones == 1);
	}
}

static void teardown(struct bench *b) {
	for (size_t i = 0; i < b->listeners; ++i)
		client_close(&b->clients[i]);
	if (b->reference) {
		wl_display_destroy_clients(b->reference);
		wlr_backend_destroy(b->backend);
		wl_display_destroy(b->reference);
	} else
		fixture_close(&b->native);
}

static uint64_t ns(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + (uint64_t)ts.tv_nsec;
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

static void sample(struct bench *b, bool changed, struct results *r, size_t round) {
	for (size_t i = 0; i < WARMUP + SAMPLES; ++i) {
		int32_t x = changed ? 1 + (int32_t)(i % 2) : 0;
		uint64_t start = ns(CLOCK_MONOTONIC);
		uint64_t cpu = ns(CLOCK_THREAD_CPUTIME_ID);
		publish(b, x);
		uint64_t publication = ns(CLOCK_THREAD_CPUTIME_ID) - cpu;
		dispatch(b);
		cpu = ns(CLOCK_THREAD_CPUTIME_ID) - cpu;
		for (size_t j = 0; j < b->listeners; ++j)
			assert(read_peer(b->clients[j].display) >= 0);
		uint64_t latency = ns(CLOCK_MONOTONIC) - start;
		for (size_t j = 0; j < b->listeners; ++j) {
			const struct client *c = &b->clients[j];
			assert(c->dones == 1 + (changed ? i + 1 : 0));
			unsigned moved = 0;
			for (size_t k = 0; k < c->count; ++k) {
				const struct head *h = &c->heads[k];
				assert(h->count == 1 && h->current == h->modes[0].proxy);
				if (h->x == x && h->positions == c->dones)
					++moved;
				else
					assert(h->x == 0 && h->positions == 1);
			}
			assert(moved == (changed ? 1 : b->heads));
		}
		if (i >= WARMUP) {
			size_t k = round * SAMPLES + i - WARMUP;
			r->publish[k] = publication;
			r->cpu[k] = cpu;
			r->latency[k] = latency;
		}
	}
}

int main(void) {
	for (size_t heads = 1; heads <= 3; heads += 2)
		for (size_t listeners = 1; listeners <= MAX_CLIENTS; listeners += MAX_CLIENTS - 1)
			for (int changed = 0; changed < 2; ++changed) {
				struct results stats[2] = {0};
				for (size_t round = 0; round < ROUNDS; ++round)
					for (size_t pass = 0; pass < 2; ++pass) {
						bool reference = (round + pass) % 2;
						struct bench b = {.heads = heads, .listeners = listeners};
						setup(&b, reference);
						sample(&b, changed, &stats[reference], round);
						teardown(&b);
					}
				for (size_t ref = 0; ref < 2; ++ref) {
					size_t n = ROUNDS * SAMPLES;
					qsort(stats[ref].publish, n, sizeof(uint64_t), compare);
					qsort(stats[ref].cpu, n, sizeof(uint64_t), compare);
					qsort(stats[ref].latency, n, sizeof(uint64_t), compare);
					printf("%s %zu heads %zu clients %s  publish median %.2f us  CPU median %.2f us  latency p95 %.2f us\n",
						changed ? "changed" : "no change", heads, listeners,
						ref ? "wlroots" : "tam-pane", stats[ref].publish[n / 2] / 1000.0,
						stats[ref].cpu[n / 2] / 1000.0,
						stats[ref].latency[n * 95 / 100] / 1000.0);
				}
			}
}
