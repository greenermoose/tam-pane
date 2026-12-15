/* SPDX-License-Identifier: GPL-3.0-or-later */
#define BENCH_DESKTOP
#include "test_wire_desktop.c"
#include <stdlib.h>
#include <time.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200, BARS = 32 };

static uint64_t nanos(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

struct sample { uint64_t cpu, elapsed; };

static void bench(unsigned count, struct sample *samples) {
	struct fixture f = {0};
	struct bar bars[BARS] = {0};
	setup(&f, NULL);
	for (unsigned i = 0; i < count; ++i) {
		struct bar *b = &bars[i];
		connect_bar(b, adopt(&f));
		pump_native(&f, b->display);
		bind_bar(b, 3);
		pump_native(&f, b->display);
		assert(b->windows_count == 1 && b->tag_count == 9 && b->list_count == 1);
	}
	for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
		bool first = i % 2;
		const char *title = first ? "one" : "two";
		uint64_t wall = nanos(CLOCK_MONOTONIC);
		struct wl_display *app = f.app.peer.display;
		xdg_toplevel_set_title(f.top.toplevel, title);
		assert(wl_display_flush(app) >= 0);
		uint64_t cpu = nanos(CLOCK_THREAD_CPUTIME_ID);
		assert(tp_wire_desktop_window_state(f.window, f.output, first, true));
		assert(tp_wire_desktop_tags(f.output, first ? 1 : 2));
		assert(tam_loop_iterate(f.loop, 0) == 0);
		assert(tam_loop_iterate(f.loop, 0) == 0);
		cpu = nanos(CLOCK_THREAD_CPUTIME_ID) - cpu;
		for (unsigned j = 0; j < count; ++j)
			assert(read_peer(bars[j].display) >= 0);
		wall = nanos(CLOCK_MONOTONIC) - wall;
		for (unsigned j = 0; j < count; ++j) {
			const struct bar *b = &bars[j];
			assert(!strcmp(b->windows[0].title, title) && !strcmp(b->list[0].title, title));
			assert(b->windows[0].state == (first ? 12u : 8u));
			for (unsigned k = 0; k < b->tag_count; ++k)
				assert(b->tags[k].state == (b->tags[k].tag == (first ? 1u : 2u)));
		}
		if (i >= WARMUP)
			samples[i - WARMUP] = (struct sample){cpu, wall};
	}
	for (unsigned i = 0; i < count; ++i)
		disconnect_bar(&bars[i]);
	finish(&f);
}

static int compare(const void *lhs, const void *rhs) {
	uint64_t a = *(const uint64_t *)lhs, b = *(const uint64_t *)rhs;
	return (a > b) - (a < b);
}

int main(void) {
	const unsigned counts[] = {1, BARS};
	for (unsigned k = 0; k < sizeof(counts) / sizeof(*counts); ++k) {
		struct sample results[ROUNDS * SAMPLES];
		for (unsigned round = 0; round < ROUNDS; ++round)
			bench(counts[k], &results[round * SAMPLES]);
		{
			uint64_t cpu[ROUNDS * SAMPLES], elapsed[ROUNDS * SAMPLES];
			for (unsigned i = 0; i < ROUNDS * SAMPLES; ++i) {
				cpu[i] = results[i].cpu;
				elapsed[i] = results[i].elapsed;
			}
			qsort(cpu, ROUNDS * SAMPLES, sizeof(*cpu), compare);
			qsort(elapsed, ROUNDS * SAMPLES, sizeof(*elapsed), compare);
			printf("%u bar(s), %s: median server CPU %.2f us, p95 client latency %.2f us\n",
				counts[k], "tam-pane",
				cpu[ROUNDS * SAMPLES / 2] / 1000.,
				elapsed[ROUNDS * SAMPLES * 95 / 100 - 1] / 1000.);
		}
	}
}
