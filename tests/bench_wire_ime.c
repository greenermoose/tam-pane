/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main test_wire_ime_main
#include "test_wire_ime.c"
#undef main

#include <time.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200 };
static void dispatch(struct fixture *f, bool cross_client) {
	assert(tam_loop_iterate(f->loop, 0) == 0);
	if (cross_client)
		assert(tam_loop_iterate(f->loop, 0) == 0);
}

static void exchange(struct fixture *f, struct peer *p) {
	assert(wl_display_flush(p->wire.display) >= 0);
	dispatch(f, true);
	assert(read_peer(p->wire.display) >= 0);
}

static void bench_connect(struct fixture *f, struct peer *p) {
	connect_peer(f, p, 0);
}

static uint64_t now(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + ts.tv_nsec;
}

struct timing { uint64_t cpu, latency; };

static void run(struct timing compose[SAMPLES], struct timing grabs[SAMPLES]) {
	struct fixture f = {0};
	struct peer app = {0}, ime = {0};
	setup(&f);
	bench_connect(&f, &app);
	bench_connect(&f, &ime);
	app.surface = wl_compositor_create_surface(app.wire.compositor);
	struct zwp_text_input_v3 *t = zwp_text_input_manager_v3_get_text_input(app.text_manager, app.wire.seat);
	zwp_text_input_v3_add_listener(t, &text_events, &app);
	struct zwp_input_method_v2 *im = method(&ime);
	struct zwp_input_method_keyboard_grab_v2 *g = zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(g, &grab_events, &ime);
	exchange(&f, &app);
	exchange(&f, &ime);
	tp_wire_seat_keyboard_focus(f.seat, f.last);
	exchange(&f, &app);
	enable_text(t);
	exchange(&f, &app);
	exchange(&f, &ime);
	assert(ime.methods_done == 1 && ime.keymaps && ime.repeats);

	for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
		zwp_text_input_v3_set_surrounding_text(t, "é漢", 2, 5);
		zwp_text_input_v3_commit(t);
		uint64_t start = now(CLOCK_MONOTONIC);
		assert(wl_display_flush(app.wire.display) >= 0);
		uint64_t cpu = now(CLOCK_THREAD_CPUTIME_ID);
		dispatch(&f, true);
		cpu = now(CLOCK_THREAD_CPUTIME_ID) - cpu;
		assert(read_peer(ime.wire.display) >= 0 && ime.methods_done == i + 2);
		edit_text(im, ime.methods_done);
		assert(wl_display_flush(ime.wire.display) >= 0);
		uint64_t stage = now(CLOCK_THREAD_CPUTIME_ID);
		dispatch(&f, true);
		cpu += now(CLOCK_THREAD_CPUTIME_ID) - stage;
		assert(read_peer(app.wire.display) >= 0 && app.edits == i + 1);
		assert(app.serial == i + 2 && !strcmp(app.text, "漢字"));
		if (i >= WARMUP)
			compose[i - WARMUP] = (struct timing){cpu, now(CLOCK_MONOTONIC) - start};

		start = now(CLOCK_MONOTONIC);
		cpu = now(CLOCK_THREAD_CPUTIME_ID);
		for (unsigned state = 1; state <= 2; ++state)
			tp_wire_seat_key(f.seat, i, KEY_A, state == 1);
		dispatch(&f, false);
		cpu = now(CLOCK_THREAD_CPUTIME_ID) - cpu;
		assert(read_peer(ime.wire.display) >= 0 && ime.keys == 2 * (i + 1));
		if (i >= WARMUP)
			grabs[i - WARMUP] = (struct timing){cpu, now(CLOCK_MONOTONIC) - start};
	}
	zwp_input_method_keyboard_grab_v2_release(g);
	zwp_input_method_v2_destroy(im);
	zwp_text_input_v3_destroy(t);
	exchange(&f, &ime);
	exchange(&f, &app);
	disconnect_peer(&ime);
	disconnect_peer(&app);
	tp_wire_display_destroy(f.display);
	tam_loop_free(f.loop);
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(void) {
	struct timing results[2][ROUNDS * SAMPLES];
	for (unsigned round = 0; round < ROUNDS; ++round)
		run(results[0] + round * SAMPLES, results[1] + round * SAMPLES);
	for (unsigned work = 0; work < 2; ++work) {
		uint64_t cpu[ROUNDS * SAMPLES], latency[ROUNDS * SAMPLES];
		size_t n = ROUNDS * SAMPLES;
		for (size_t i = 0; i < n; ++i) {
			cpu[i] = results[work][i].cpu;
			latency[i] = results[work][i].latency;
		}
		qsort(cpu, n, sizeof(*cpu), compare);
		qsort(latency, n, sizeof(*latency), compare);
		printf("%s %-11s n=%zu CPU median %.2f us, latency p95 %.2f us\n",
			"native ", work ? "key pair" : "composition",
			n, cpu[n / 2] / 1000.0, latency[n * 95 / 100 - 1] / 1000.0);
	}
}
