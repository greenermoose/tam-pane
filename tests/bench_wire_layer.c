/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/surface.h"
#include "wire_layer_client.h"
#include <drm/drm_fourcc.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_shm.h>
#include <wlr/types/wlr_xdg_shell.h>

enum { PANELS = 32, ROUNDS = 10, WARMUP = 32, SAMPLES = 200 };

struct sample { uint64_t cpu, elapsed; };

struct entry {
	struct panel panel;
	struct tp_wire_layer *native;
	struct wlr_layer_surface_v1 *ref;
	struct wl_listener commit;
	uint32_t width, height;
};

struct bench {
	struct layer_client client;
	tam_loop_t *loop;
	struct tp_wire_display *native;
	struct wl_display *ref;
	struct wl_listener new_layer;
	struct entry entries[PANELS];
	unsigned count, created;
};

static uint64_t nanos(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + ts.tv_nsec;
}

static void changed(struct tp_wire_layer *l, void *data) {
	struct bench *b = data;
	if (b->created < b->count)
		b->entries[b->created++].native = l;
}

/* The fixture uses fixed-size, top-left anchored panels with zero zone and
 * margins. Their arrangement is the requested size at the output origin. */
static void ref_commit(struct wl_listener *listener, void *data) {
	struct entry *e = wl_container_of(listener, e, commit);
	struct wlr_layer_surface_v1 *l = e->ref;
	uint32_t width = l->current.desired_width, height = l->current.desired_height;
	if (l->initial_commit || e->width != width || e->height != height) {
		e->width = width;
		e->height = height;
		wlr_layer_surface_v1_configure(l, width, height);
	}
}

static void ref_new_layer(struct wl_listener *listener, void *data) {
	struct bench *b = wl_container_of(listener, b, new_layer);
	assert(b->created < b->count);
	struct entry *e = &b->entries[b->created++];
	e->ref = data;
	e->commit.notify = ref_commit;
	wl_signal_add(&e->ref->surface->events.commit, &e->commit);
}

static void dispatch(struct bench *b) {
	if (b->native)
		assert(tam_loop_iterate(b->loop, 0) == 0);
	else {
		assert(wl_event_loop_dispatch(wl_display_get_event_loop(b->ref), 0) == 0);
		wl_display_flush_clients(b->ref);
	}
}

static void cycle(struct bench *b) {
	assert(wl_display_flush(b->client.shell.peer.display) >= 0);
	dispatch(b);
	assert(read_peer(b->client.shell.peer.display) >= 0);
}

static void setup(struct bench *b, bool native) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	if (native) {
		b->loop = tam_loop_new();
		b->native = tp_wire_display_create(b->loop);
		assert(b->native && tp_wire_surface_enable(b->native, NULL));
		assert(tp_wire_shell_enable(b->native, NULL));
		assert(tp_wire_layer_enable(b->native, &(struct tp_wire_layer_options){
			.changed = changed, .data = b}));
		const struct tp_wire_output_state mode = {
			.name = "headless", .description = "Headless", .make = "test", .model = "test",
			.width = 256, .height = 256, .logical_width = 256, .logical_height = 256,
			.scale = 1,
		};
		struct tp_wire_output *output = tp_wire_output_create(b->native, &mode);
		assert(output);
		tp_wire_layer_selected_output(b->native, output);
		assert(tp_wire_display_adopt(b->native, fd[0], 0));
	} else {
		b->ref = wl_display_create();
		assert(b->ref && wlr_compositor_create(b->ref, 6, NULL));
		const uint32_t formats[] = {DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888};
		assert(wlr_shm_create(b->ref, 1, formats, 2));
		assert(wlr_xdg_shell_create(b->ref, 6));
		struct wlr_layer_shell_v1 *shell = wlr_layer_shell_v1_create(b->ref, 4);
		assert(shell);
		b->new_layer.notify = ref_new_layer;
		wl_signal_add(&shell->events.new_surface, &b->new_layer);
		assert(wl_client_create(b->ref, fd[0]));
	}
	layer_client_connect(&b->client, fd[1], 4);
	for (unsigned i = 0; i < 24 && !b->client.manager; ++i)
		cycle(b);
	assert(b->client.manager && b->client.shell.shm);
	struct wl_buffer *buffer = shell_buffer(&b->client.shell);
	for (unsigned i = 0; i < b->count; ++i) {
		char name[16];
		snprintf(name, sizeof(name), "%u", i);
		struct panel *p = &b->entries[i].panel;
		panel_make(&b->client, p, NULL, 2, name);
		zwlr_layer_surface_v1_set_anchor(p->role, 5);
		zwlr_layer_surface_v1_set_size(p->role, 32, 32);
		wl_surface_commit(p->surface);
	}
	cycle(b);
	for (unsigned i = 0; i < b->count; ++i)
		panel_attach(&b->entries[i].panel, buffer);
	cycle(b);
	wl_proxy_destroy((struct wl_proxy *)buffer);
}

static struct sample run(struct bench *b, unsigned index) {
	uint64_t start = nanos(CLOCK_MONOTONIC_RAW);
	unsigned width = index % 2 ? 32 : 40;
	for (unsigned i = 0; i < b->count; ++i) {
		struct panel *p = &b->entries[i].panel;
		zwlr_layer_surface_v1_set_size(p->role, width, 32);
		wl_surface_commit(p->surface);
	}
	struct wl_display *d = b->client.shell.peer.display;
	assert(wl_display_flush(d) >= 0);
	uint64_t cpu_start = nanos(CLOCK_THREAD_CPUTIME_ID);
	dispatch(b);
	uint64_t cpu = nanos(CLOCK_THREAD_CPUTIME_ID) - cpu_start;
	assert(read_peer(d) >= 0);
	for (unsigned i = 0; i < b->count; ++i) {
		struct panel *p = &b->entries[i].panel;
		assert(p->count == index + 2 && p->width == width && p->height == 32);
		zwlr_layer_surface_v1_ack_configure(p->role, p->serial);
		wl_surface_commit(p->surface);
	}
	assert(wl_display_flush(d) >= 0);
	cpu_start = nanos(CLOCK_THREAD_CPUTIME_ID);
	dispatch(b);
	cpu += nanos(CLOCK_THREAD_CPUTIME_ID) - cpu_start;
	uint64_t elapsed = nanos(CLOCK_MONOTONIC_RAW) - start;
	for (unsigned i = 0; i < b->count; ++i) {
		const struct entry *e = &b->entries[i];
		if (b->native) {
			const struct tp_wire_layer_state *s = tp_wire_layer_current(e->native);
			assert(s->mapped && s->serial == e->panel.serial && s->width == width &&
				s->box.x == 0 && s->box.y == 0 && s->box.width == 32 && s->box.height == 32);
		} else {
			assert(e->ref->surface->mapped && e->ref->current.configure_serial == e->panel.serial &&
				e->ref->current.actual_width == width && e->ref->current.actual_height == 32);
		}
	}
	return (struct sample){cpu, elapsed};
}

static void finish(struct bench *b) {
	for (unsigned i = 0; i < b->count; ++i) {
		struct entry *e = &b->entries[i];
		if (e->ref)
			wl_list_remove(&e->commit.link);
		panel_destroy_local(&e->panel);
	}
	layer_client_disconnect(&b->client);
	if (b->native) {
		tp_wire_display_destroy(b->native);
		tam_loop_free(b->loop);
	} else {
		wl_list_remove(&b->new_layer.link);
		wl_display_destroy_clients(b->ref);
		wl_display_destroy(b->ref);
	}
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

static void measure(unsigned panels) {
	enum { TOTAL = ROUNDS * SAMPLES };
	uint64_t cpu[2][TOTAL], elapsed[2][TOTAL];
	for (unsigned round = 0; round < ROUNDS; ++round) {
		for (unsigned i = 0; i < 2; ++i) {
			unsigned native = (round + i) % 2;
			struct bench b = {.count = panels};
			setup(&b, native);
			for (unsigned n = 0; n < WARMUP + SAMPLES; ++n) {
				struct sample s = run(&b, n);
				if (n >= WARMUP) {
					unsigned at = round * SAMPLES + n - WARMUP;
					cpu[native][at] = s.cpu;
					elapsed[native][at] = s.elapsed;
				}
			}
			finish(&b);
		}
	}
	for (unsigned native = 0; native < 2; ++native) {
		qsort(cpu[native], TOTAL, sizeof(uint64_t), compare);
		qsort(elapsed[native], TOTAL, sizeof(uint64_t), compare);
		printf("%2u %-7s %8.1f ns CPU/configure %6.2f us p95 batch\n", panels,
			native ? "native" : "wlroots", (double)cpu[native][TOTAL / 2] / panels,
			elapsed[native][TOTAL * 95 / 100 - 1] / 1000.0);
	}
}

int main(void) {
	measure(1);
	measure(32);
}
