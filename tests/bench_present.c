/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Run on an isolated headless compositor, with an external timeout. */
#define _GNU_SOURCE
#include "wire_shell_client.h"
#include "presentation-time-client-protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { WARMUP = 30, FRAMES = 300 };

struct bench {
	struct shell_client client;
	struct wl_subcompositor *subcompositor;
	struct wp_presentation *presentation;
	uint32_t clock_id;
};

struct frame {
	uint64_t before, after;
	bool done, released;
};

static uint64_t now(void) {
	struct timespec ts;
	assert(clock_gettime(CLOCK_MONOTONIC, &ts) == 0);
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + ts.tv_nsec;
}

static void clock_id(void *data, struct wp_presentation *presentation, uint32_t id) {
	((struct bench *)data)->clock_id = id;
}

static const struct wp_presentation_listener clock_listener = {.clock_id = clock_id};

static void global(void *data, struct wl_registry *registry, uint32_t name,
	const char *iface, uint32_t version) {
	struct bench *bench = data;
	shell_global(&bench->client, registry, name, iface, version);
	if (!strcmp(iface, wl_subcompositor_interface.name))
		bench->subcompositor = wl_registry_bind(registry, name,
			&wl_subcompositor_interface, 1);
	else if (!strcmp(iface, wp_presentation_interface.name)) {
		bench->presentation = wl_registry_bind(registry, name,
			&wp_presentation_interface, 1);
		wp_presentation_add_listener(bench->presentation, &clock_listener, bench);
	}
}

static void removed(void *data, struct wl_registry *registry, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {global, removed};

static void sync_output(void *data, struct wp_presentation_feedback *sample,
	struct wl_output *output) {}

static void presented(void *data, struct wp_presentation_feedback *sample,
	uint32_t seconds_hi, uint32_t seconds_lo, uint32_t nanoseconds,
	uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	struct frame *frame = data;
	uint64_t seconds = (uint64_t)seconds_hi << 32 | seconds_lo;
	frame->after = seconds * UINT64_C(1000000000) + nanoseconds;
	frame->done = true;
	wp_presentation_feedback_destroy(sample);
}

static void discarded(void *data, struct wp_presentation_feedback *sample) {
	((struct frame *)data)->done = true;
	wp_presentation_feedback_destroy(sample);
}

static const struct wp_presentation_feedback_listener feedback = {
	.sync_output = sync_output, .presented = presented, .discarded = discarded,
};

static void released(void *data, struct wl_buffer *buffer) {
	((struct frame *)data)->released = true;
}

static const struct wl_buffer_listener buffer_listener = {.release = released};

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(int argc, char **argv) {
	if (argc != 2 || (strcmp(argv[1], "shm") && strcmp(argv[1], "subsurface"))) {
		fprintf(stderr, "usage: %s shm|subsurface\n", argv[0]);
		return 2;
	}
	bool patch = getenv("TP_BENCH_PATCH") != NULL;
	bool large = patch || getenv("TP_BENCH_LARGE") != NULL;
	const int width = large ? 1264 : 64, height = large ? 704 : 64;
	const int bytes = width * height * 4;
	struct bench bench = {.client.version = 1, .client.peer.version = 1, .clock_id = UINT32_MAX};
	struct wl_display *display = wl_display_connect(NULL);
	assert(display);
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, &bench);
	assert(wl_display_roundtrip(display) >= 0);
	assert(wl_display_roundtrip(display) >= 0);
	assert(bench.client.peer.compositor && bench.client.shm && bench.client.wm &&
		bench.subcompositor && bench.presentation && bench.clock_id == CLOCK_MONOTONIC);

	struct shell_window window = {0};
	shell_toplevel_make(&bench.client, &window);
	xdg_toplevel_set_app_id(window.toplevel, "tam-pane-bench-present");
	wl_surface_commit(window.surface);
	while (!window.serial)
		assert(wl_display_dispatch(display) >= 0);

	struct wl_surface *animated = window.surface;
	struct wl_subsurface *child = NULL;
	struct wl_buffer *background = NULL;
	/* Finish the initial map and size negotiation before timing frames. */
	struct wl_buffer *initial = shell_buffer(&bench.client);
	xdg_surface_ack_configure(window.xdg, window.serial);
	window.serial = 0;
	wl_surface_attach(window.surface, initial, 0, 0);
	wl_surface_damage(window.surface, 0, 0, 32, 32);
	wl_surface_commit(window.surface);
	assert(wl_display_roundtrip(display) >= 0);
	assert(wl_display_roundtrip(display) >= 0);

	if (!strcmp(argv[1], "subsurface")) {
		animated = wl_compositor_create_surface(bench.client.peer.compositor);
		child = wl_subcompositor_get_subsurface(bench.subcompositor,
			animated, window.surface);
		background = shell_buffer(&bench.client);
		wl_surface_attach(window.surface, background, 0, 0);
		wl_surface_damage(window.surface, 0, 0, 32, 32);
	}

	int fd = memfd_create("tam-pane-bench-present", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, bytes) == 0);
	uint32_t *pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	assert(pixels != MAP_FAILED);
	struct wl_shm_pool *pool = wl_shm_create_pool(bench.client.shm, fd, bytes);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		width * 4, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);

	struct frame frame;
	wl_buffer_add_listener(buffer, &buffer_listener, &frame);
	uint64_t samples[FRAMES];
	for (int i = 0; i < WARMUP + FRAMES; i++) {
		int w = patch && i ? 64 : width, h = patch && i ? 32 : height;
		int y = patch && i ? (17 * i) % (height - h) : 0;
		for (int row = y; row < y + h; row++)
			for (int x = 0; x < w; x++)
				pixels[row * width + x] = 0xff000000u | ((uint32_t)i * 8179u & 0xffffffu);
		if (window.serial)
			xdg_surface_ack_configure(window.xdg, window.serial);
		uint32_t serial = window.serial;
		frame = (struct frame){.before = now()};
		struct wp_presentation_feedback *sample =
			wp_presentation_feedback(bench.presentation, animated);
		wp_presentation_feedback_add_listener(sample, &feedback, &frame);
		wl_surface_attach(animated, buffer, 0, 0);
		wl_surface_damage(animated, 0, y, w, h);
		wl_surface_commit(animated);
		if (child)
			wl_surface_commit(window.surface);
		while (!frame.done || !frame.released)
			assert(wl_display_dispatch(display) >= 0);
		assert(frame.after >= frame.before);
		if (window.serial == serial)
			window.serial = 0;
		if (i >= WARMUP)
			samples[i - WARMUP] = frame.after - frame.before;
	}
	qsort(samples, FRAMES, sizeof(samples[0]), compare);
	printf("%s: frames=%d median=%.3f ms p95=%.3f ms\n", argv[1], FRAMES,
		(samples[FRAMES / 2 - 1] + samples[FRAMES / 2]) / 2000000.0,
		samples[FRAMES * 95 / 100 - 1] / 1000000.0);

	if (child) {
		wl_subsurface_destroy(child);
		wl_surface_destroy(animated);
		wl_buffer_destroy(background);
	}
	shell_toplevel_destroy(&window);
	wl_buffer_destroy(buffer);
	munmap(pixels, bytes);
	wp_presentation_destroy(bench.presentation);
	wl_subcompositor_destroy(bench.subcompositor);
	wl_shm_destroy(bench.client.shm);
	xdg_wm_base_destroy(bench.client.wm);
	wl_compositor_destroy(bench.client.peer.compositor);
	if (bench.client.peer.seat)
		wl_seat_destroy(bench.client.peer.seat);
	wl_registry_destroy(registry);
	wl_display_disconnect(display);
	return 0;
}
