/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "wire_seat_client.h"
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_seat.h>

enum { DEVICES = 32, ROUNDS = 10, WARMUP = 32, SAMPLES = 200 };
static const char mime[] = "text/plain";

struct device {
	struct wl_data_device *proxy;
	struct wl_data_offer *offer;
};
struct bench {
	struct wire_peer peer;
	struct wl_data_device_manager *manager;
	struct wl_surface *surface;
	struct wl_pointer *pointer;
	struct device devices[DEVICES];
	struct tp_wire_display *native;
	struct tp_wire_surface *native_surface;
	tam_loop_t *loop;
	struct wl_display *reference;
	struct wl_client *reference_client;
	struct wlr_seat *reference_seat;
	struct wl_listener select;
	uint64_t cpu;
	uint32_t serial;
};
struct sample {uint64_t cpu, offer, transfer;};

static uint64_t ns(clockid_t clock) {
	struct timespec t;
	assert(clock_gettime(clock, &t) == 0);
	return (uint64_t)t.tv_sec * UINT64_C(1000000000) + t.tv_nsec;
}

static void select_request(struct wl_listener *listener, void *data) {
	struct bench *b = wl_container_of(listener, b, select);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(b->reference_seat, event->source, event->serial);
}

static void surface_created(struct tp_wire_surface *s, void *data) {
	((struct bench *)data)->native_surface = s;
}

static void global(void *data, struct wl_registry *reg, uint32_t name,
	const char *interface, uint32_t version) {
	struct bench *b = data;
	seat_global(&b->peer, reg, name, interface, version);
	if (!strcmp(interface, "wl_data_device_manager")) {
		assert(version >= 3);
		b->manager = wl_registry_bind(reg, name, &wl_data_device_manager_interface, 3);
	}
}
static void removed(void *data, struct wl_registry *reg, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void offered(void *data, struct wl_data_offer *o, const char *type) {
	assert(!strcmp(type, mime));
}
static const struct wl_data_offer_listener offer_events = {.offer = offered};
static void offer(void *data, struct wl_data_device *device, struct wl_data_offer *o) {
	wl_data_offer_add_listener(o, &offer_events, NULL);
}
static void selection(void *data, struct wl_data_device *device, struct wl_data_offer *o) {
	struct device *dev = data;
	if (dev->offer)
		wl_data_offer_destroy(dev->offer);
	dev->offer = o;
}
static const struct wl_data_device_listener device_events = {.data_offer = offer, .selection = selection};

static void source_send(void *data, struct wl_data_source *s, const char *type, int32_t fd) {
	assert(!strcmp(type, mime) && write(fd, "x", 1) == 1);
	close(fd);
}
static void cancelled(void *data, struct wl_data_source *s) { wl_data_source_destroy(s); }
static const struct wl_data_source_listener source_events = {.send = source_send, .cancelled = cancelled};

static void cycle(struct bench *b) {
	assert(wl_display_flush(b->peer.display) >= 0);
	uint64_t start = ns(CLOCK_THREAD_CPUTIME_ID);
	if (b->native) {
		assert(tam_loop_iterate(b->loop, 0) == 0);
	} else {
		assert(wl_event_loop_dispatch(wl_display_get_event_loop(b->reference), 0) == 0);
		wl_display_flush_clients(b->reference);
	}
	b->cpu += ns(CLOCK_THREAD_CPUTIME_ID) - start;
	assert(read_peer(b->peer.display) >= 0);
}

static void sync_peer(struct bench *b) {
	bool ready = false;
	wl_callback_add_listener(wl_display_sync(b->peer.display), &sync_listener, &ready);
	for (unsigned i = 0; !ready && i < 50; ++i)
		cycle(b);
	assert(ready);
}

static void setup(struct bench *b, unsigned count, bool native) {
	struct tp_wire_seat *seat = NULL;
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	if (native) {
		b->loop = tam_loop_new();
		b->native = tp_wire_display_create(b->loop);
		assert(b->native && tp_wire_surface_enable(b->native,
			&(struct tp_wire_surface_options){.created = surface_created, .data = b}));
		seat = tp_wire_seat_enable(b->native, &(struct tp_wire_seat_options){.name = "seat0"});
		struct tam_keymap map;
		assert(seat && tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us"},
			NULL) == TAM_KEYMAP_OK);
		assert(tp_wire_seat_keymap(seat, &map, 25, 600));
		assert(tp_wire_seat_capabilities(seat, TP_WIRE_POINTER | TP_WIRE_KEYBOARD));
		assert(tp_wire_data_enable(b->native, NULL));
		assert(tp_wire_display_adopt(b->native, fd[0], 0));
	} else {
		b->reference = wl_display_create();
		assert(b->reference && wlr_compositor_create(b->reference, 6, NULL));
		assert(wlr_data_device_manager_create(b->reference));
		b->reference_seat = wlr_seat_create(b->reference, "seat0");
		assert(b->reference_seat);
		wlr_seat_set_capabilities(b->reference_seat, WL_SEAT_CAPABILITY_POINTER |
			WL_SEAT_CAPABILITY_KEYBOARD);
		b->select.notify = select_request;
		wl_signal_add(&b->reference_seat->events.request_set_selection, &b->select);
		b->reference_client = wl_client_create(b->reference, fd[0]);
		assert(b->reference_client);
	}
	b->peer.version = 7;
	b->peer.display = wl_display_connect_to_fd(fd[1]);
	assert(b->peer.display);
	b->peer.registry = wl_display_get_registry(b->peer.display);
	wl_registry_add_listener(b->peer.registry, &globals, b);
	sync_peer(b);
	assert(b->manager && b->peer.seat && b->peer.compositor);
	b->surface = wl_compositor_create_surface(b->peer.compositor);
	b->pointer = wl_seat_get_pointer(b->peer.seat);
	for (unsigned i = 0; i < count; ++i) {
		struct device *d = &b->devices[i];
		d->proxy = wl_data_device_manager_get_data_device(b->manager, b->peer.seat);
		wl_data_device_add_listener(d->proxy, &device_events, d);
	}
	sync_peer(b);
	if (native) {
		assert(b->native_surface);
		tp_wire_seat_keyboard_focus(seat, b->native_surface);
		tp_wire_seat_pointer_focus(seat, b->native_surface, 0, 0);
		b->serial = tp_wire_seat_button(seat, 1, BTN_LEFT, true);
	} else {
		uint32_t id = wl_proxy_get_id((struct wl_proxy *)b->surface);
		struct wl_resource *resource = wl_client_get_object(b->reference_client, id);
		struct wlr_surface *surface = wlr_surface_from_resource(resource);
		struct wlr_keyboard_modifiers mods = {0};
		wlr_seat_keyboard_enter(b->reference_seat, surface, NULL, 0, &mods);
		wlr_seat_pointer_enter(b->reference_seat, surface, 0, 0);
		b->serial = wlr_seat_pointer_send_button(b->reference_seat, 1, BTN_LEFT,
			WL_POINTER_BUTTON_STATE_PRESSED);
	}
	assert(b->serial);
	sync_peer(b);
}

static struct sample run(struct bench *b, unsigned count, struct wl_data_source **last) {
	int fd[2];
	assert(pipe2(fd, O_NONBLOCK | O_CLOEXEC) == 0);
	struct wl_data_offer *previous = b->devices[0].offer;
	uint64_t start = ns(CLOCK_MONOTONIC);
	b->cpu = 0;
	*last = wl_data_device_manager_create_data_source(b->manager);
	wl_data_source_add_listener(*last, &source_events, NULL);
	wl_data_source_offer(*last, mime);
	wl_data_device_set_selection(b->devices[0].proxy, *last, b->serial);
	cycle(b);
	struct sample result = {.cpu = b->cpu, .offer = ns(CLOCK_MONOTONIC) - start};
	assert(b->devices[0].offer && b->devices[0].offer != previous);
	for (unsigned i = 0; i < count; ++i)
		assert(b->devices[i].offer);
	wl_data_offer_receive(b->devices[0].offer, mime, fd[1]);
	close(fd[1]);
	cycle(b);
	char byte;
	assert(read(fd[0], &byte, 1) == 1 && byte == 'x');
	result.transfer = ns(CLOCK_MONOTONIC) - start;
	close(fd[0]);
	return result;
}

static void teardown(struct bench *b, unsigned count, struct wl_data_source *last) {
	wl_data_source_destroy(last);
	sync_peer(b);
	for (unsigned i = 0; i < count; ++i) {
		assert(!b->devices[i].offer);
		wl_data_device_release(b->devices[i].proxy);
	}
	wl_pointer_release(b->pointer);
	wl_surface_destroy(b->surface);
	wl_proxy_destroy((struct wl_proxy *)b->manager);
	wl_seat_release(b->peer.seat);
	wl_compositor_destroy(b->peer.compositor);
	wl_registry_destroy(b->peer.registry);
	wl_display_disconnect(b->peer.display);
	if (b->native) {
		tp_wire_display_destroy(b->native);
		tam_loop_free(b->loop);
	} else {
		wl_list_remove(&b->select.link);
		wl_display_destroy_clients(b->reference);
		wl_display_destroy(b->reference);
	}
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(void) {
	for (unsigned count = 1; count <= DEVICES; count *= DEVICES) {
		uint64_t cpu[2][ROUNDS * SAMPLES], offer_ns[2][ROUNDS * SAMPLES];
		uint64_t transfer[2][ROUNDS * SAMPLES];
		for (unsigned round = 0; round < ROUNDS; ++round)
			for (unsigned order = 0; order < 2; ++order) {
				unsigned native = (round + order) % 2;
				struct bench b = {0};
				struct wl_data_source *last = NULL;
				setup(&b, count, native);
				for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
					struct sample x = run(&b, count, &last);
					if (i < WARMUP)
						continue;
					unsigned at = round * SAMPLES + i - WARMUP;
					cpu[native][at] = x.cpu;
					offer_ns[native][at] = x.offer;
					transfer[native][at] = x.transfer;
				}
				teardown(&b, count, last);
			}
		for (unsigned i = 0; i < 2; ++i) {
			unsigned n = ROUNDS * SAMPLES;
			qsort(cpu[i], n, sizeof(uint64_t), compare);
			qsort(offer_ns[i], n, sizeof(uint64_t), compare);
			qsort(transfer[i], n, sizeof(uint64_t), compare);
			printf("%2u devices %8s  CPU median %6.2f us  offer p95 %6.2f us  transfer p95 %6.2f us\n",
				count, i ? "tam-pane" : "wlroots", cpu[i][n / 2] / 1000.0,
				offer_ns[i][n * 95 / 100 - 1] / 1000.0, transfer[i][n * 95 / 100 - 1] / 1000.0);
		}
	}
}
