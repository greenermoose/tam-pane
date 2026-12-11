/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main wire_capture_test_main
#include "test_wire_capture.c"
#undef main

#include "tam-pane/allocator.h"
#include "tam-pane/renderer.h"
#include "tam-pane/wire/capture_egl.h"
#include <errno.h>
#include <gbm.h>
#include <linux/dma-buf.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pixman.h>
#include <wlr/render/gles2.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_shm.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>

enum { WIDTH = 1280, HEIGHT = 720, STRIDE = WIDTH * 4, BYTES = STRIDE * HEIGHT,
	CLIENTS = 8, WARMUP = 12, SAMPLES = 80, ROUNDS = 4 };

struct bench_client {
	struct peer peer;
	struct frame frame;
	struct ext_image_copy_capture_session_v1 *session;
	struct wl_buffer *buffer;
	void *pixels;
	struct wlr_buffer *gpu;
	size_t map_size, stride;
	int fd;
};

struct bench {
	struct fixture native;
	struct wl_display *reference;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator, *client_allocator;
	struct wlr_output *output;
	struct wlr_buffer source;
	struct bench_client clients[CLIENTS];
	uint32_t *pixels;
	size_t count;
	bool dma;
};

static void mock_destroy(struct wlr_buffer *buffer) {}
static bool mock_access(struct wlr_buffer *buffer, uint32_t flags,
	void **pixels, uint32_t *format, size_t *stride) {
	struct bench *b = wl_container_of(buffer, b, source);
	*pixels = b->pixels;
	*format = DRM_FORMAT_XRGB8888;
	*stride = STRIDE;
	return true;
}
static void mock_end(struct wlr_buffer *buffer) {}
static const struct wlr_buffer_impl mock_buffer = {
	.destroy = mock_destroy, .begin_data_ptr_access = mock_access, .end_data_ptr_access = mock_end,
};
static const void *bench_pixels(void *data, size_t *stride) {
	*stride = STRIDE;
	return ((struct bench *)data)->pixels;
}

static void bench_dispatch(struct bench *b) {
	if (b->reference) {
		assert(wl_event_loop_dispatch(wl_display_get_event_loop(b->reference), 0) == 0);
		wl_display_flush_clients(b->reference);
	} else
		assert(tam_loop_iterate(b->native.loop, 0) == 0);
}

static void bench_roundtrip(struct bench *b, struct peer *p) {
	bool done = false;
	struct wl_callback *cb = wl_display_sync(p->display);
	wl_callback_add_listener(cb, &sync_listener, &done);
	for (unsigned i = 0; i < 64 && !done; i++) {
		assert(wl_display_flush(p->display) >= 0);
		bench_dispatch(b);
		assert(read_peer(p->display) >= 0);
	}
	assert(done);
}

static void bench_device(void *data, struct ext_image_copy_capture_session_v1 *proxy,
	struct wl_array *a) {
	assert(a->size == sizeof(dev_t));
	((struct frame *)data)->device++;
}

static void bench_format(void *data, struct ext_image_copy_capture_session_v1 *proxy,
	uint32_t format, struct wl_array *a) {
	if (format != DRM_FORMAT_XRGB8888)
		return;
	for (size_t off = 0; off + sizeof(uint64_t) <= a->size; off += sizeof(uint64_t)) {
		uint64_t modifier;
		memcpy(&modifier, (const char *)a->data + off, sizeof(modifier));
		if (modifier == DRM_FORMAT_MOD_LINEAR)
			((struct frame *)data)->dma++;
	}
}

static const struct ext_image_copy_capture_session_v1_listener bench_session_listener = {
	ext_size, ext_shm, bench_device, bench_format, ext_done, ext_stopped,
};

static struct wl_buffer *bench_gpu_buffer(struct bench *b, struct bench_client *c) {
	uint64_t linear = DRM_FORMAT_MOD_LINEAR;
	const struct wlr_drm_format format = {
		.format = DRM_FORMAT_XRGB8888, .len = 1, .capacity = 1, .modifiers = &linear,
	};
	c->gpu = wlr_allocator_create_buffer(b->client_allocator, WIDTH, HEIGHT, &format);
	assert(c->gpu);
	struct wlr_dmabuf_attributes attrs;
	assert(wlr_buffer_get_dmabuf(c->gpu, &attrs));
	assert(attrs.n_planes == 1 && attrs.modifier == linear && attrs.offset[0] == 0);
	c->stride = attrs.stride[0];
	assert(c->stride >= STRIDE);
	c->map_size = c->stride * HEIGHT;
	c->fd = attrs.fd[0];
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(c->peer.dmabuf);
	zwp_linux_buffer_params_v1_add(params, c->fd, 0, 0, c->stride, 0, 0);
	struct wl_buffer *buffer = zwp_linux_buffer_params_v1_create_immed(params,
		WIDTH, HEIGHT, DRM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	return buffer;
}

static void sync_pixels(struct bench_client *c, uint64_t phase) {
	if (!c->gpu)
		return;
	struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_READ | phase};
	int rc;
	do {
		rc = ioctl(c->fd, DMA_BUF_IOCTL_SYNC, &sync);
	} while (rc < 0 && errno == EINTR);
	assert(rc == 0);
}

static void setup(struct bench *b, bool reference, size_t count, int drm) {
	b->count = count;
	b->dma = drm >= 0;
	if (b->dma) {
		b->client_allocator = tp_gbm_allocator_create(drm, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
		assert(b->client_allocator);
	}
	wlr_buffer_init(&b->source, &mock_buffer, WIDTH, HEIGHT);
	b->pixels = calloc(HEIGHT, STRIDE);
	assert(b->pixels);
	for (unsigned i = 0; i < WIDTH * HEIGHT; i++)
		b->pixels[i] = 0xff000000u | i;

	if (reference) {
		b->reference = wl_display_create();
		assert(b->reference);
		b->backend = wlr_headless_backend_create(wl_display_get_event_loop(b->reference));
		b->renderer = b->dma ? wlr_gles2_renderer_create_with_drm_fd(drm) : wlr_pixman_renderer_create();
		assert(b->backend && b->renderer);
		b->allocator = wlr_allocator_autocreate(b->backend, b->renderer);
		b->output = wlr_headless_add_output(b->backend, WIDTH, HEIGHT);
		assert(b->allocator && b->output);
		assert(wlr_output_init_render(b->output, b->allocator, b->renderer));
		assert(wlr_backend_start(b->backend));
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, true);
		assert(wlr_output_commit_state(b->output, &state));
		wlr_output_state_finish(&state);
		wlr_output_create_global(b->output, b->reference);
		assert(wlr_shm_create_with_renderer(b->reference, 1, b->renderer));
		assert(wlr_ext_output_image_capture_source_manager_v1_create(b->reference, 1));
		assert(wlr_ext_image_copy_capture_manager_v1_create(b->reference, 1));
		if (b->dma)
			assert(wlr_linux_dmabuf_v1_create_with_renderer(b->reference, 4, b->renderer));
	} else {
		if (b->dma) {
			b->renderer = tp_egl_renderer_create(drm);
			assert(b->renderer);
		}
		init(&b->native);
		assert(tp_wire_output_update(b->native.output, &(struct tp_wire_output_state){
			.name = "capture-test", .description = "", .make = "", .model = "",
			.width = WIDTH, .height = HEIGHT, .logical_width = WIDTH, .logical_height = HEIGHT,
			.scale = 1, .refresh_mhz = 60000}));
		assert(tp_wire_capture_configure(b->native.target, TP_WIRE_CAPTURE_CONTENT,
			WIDTH, HEIGHT, 0, b->dma));
	}
	for (size_t i = 0; i < count; i++) {
		struct bench_client *c = &b->clients[i];
		if (reference) {
			int fd[2];
			assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
			assert(wl_client_create(b->reference, fd[0]));
			c->peer.display = wl_display_connect_to_fd(fd[1]);
			assert(c->peer.display);
			c->peer.registry = wl_display_get_registry(c->peer.display);
			wl_registry_add_listener(c->peer.registry, &registry_listener, &c->peer);
			bench_roundtrip(b, &c->peer);
		} else
			connect_peer(&b->native, &c->peer, TP_WIRE_ROLE_CAPTURE);
		struct ext_image_capture_source_v1 *src =
			ext_output_image_capture_source_manager_v1_create_source(c->peer.source, c->peer.output);
		c->session = ext_image_copy_capture_manager_v1_create_session(c->peer.copy, src, 0);
		ext_image_copy_capture_session_v1_add_listener(c->session, &bench_session_listener, &c->frame);
		ext_image_capture_source_v1_destroy(src);
		bench_roundtrip(b, &c->peer);
		assert(c->frame.negotiated == 1 && c->frame.width == WIDTH && c->frame.height == HEIGHT);
		if (b->dma) {
			assert(c->frame.dma && c->frame.device && c->peer.dmabuf);
			c->buffer = bench_gpu_buffer(b, c);
		} else {
			assert(c->frame.format == WL_SHM_FORMAT_XRGB8888);
			c->stride = c->frame.stride = STRIDE;
			c->map_size = BYTES;
			c->fd = storage(BYTES, true);
			c->buffer = shm(&c->peer, &c->frame, c->fd);
		}
		c->pixels = mmap(NULL, c->map_size, PROT_READ, MAP_SHARED, c->fd, 0);
		assert(c->pixels != MAP_FAILED);
		bench_roundtrip(b, &c->peer);
	}
}

static void teardown(struct bench *b) {
	for (size_t i = 0; i < b->count; i++) {
		struct bench_client *c = &b->clients[i];
		sync_pixels(c, DMA_BUF_SYNC_START);
		for (unsigned y = 0; y < HEIGHT; y++) {
			const uint32_t *row = (const void *)((const char *)c->pixels + y * c->stride);
			for (unsigned x = 0; x < WIDTH; x++)
				assert(!((row[x] ^ b->pixels[y * WIDTH + x]) & 0x00ffffffu));
		}
		sync_pixels(c, DMA_BUF_SYNC_END);
		wl_buffer_destroy(c->buffer);
		ext_image_copy_capture_session_v1_destroy(c->session);
		disconnect_peer(&c->peer);
		munmap(c->pixels, c->map_size);
		if (c->gpu)
			wlr_buffer_drop(c->gpu);
		else
			close(c->fd);
	}
	if (b->reference) {
		wl_display_destroy_clients(b->reference);
		wlr_backend_destroy(b->backend);
		wlr_allocator_destroy(b->allocator);
		wl_display_destroy(b->reference);
	} else {
		tp_wire_output_remove(b->native.output);
		tp_wire_display_destroy(b->native.display);
		tam_loop_free(b->native.loop);
	}
	wlr_buffer_drop(&b->source);
	if (b->renderer)
		wlr_renderer_destroy(b->renderer);
	if (b->client_allocator)
		wlr_allocator_destroy(b->client_allocator);
	free(b->pixels);
}

static void publish(struct bench *b, struct tp_wire_capture_box diff) {
	if (b->reference) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		pixman_region32_t damage;
		pixman_region32_init_rect(&damage, diff.x, diff.y, diff.width, diff.height);
		wlr_output_state_set_buffer(&state, &b->source);
		wlr_output_state_set_damage(&state, &damage);
		assert(wlr_output_commit_state(b->output, &state));
		pixman_region32_fini(&damage);
		wlr_output_state_finish(&state);
	} else {
		tp_wire_capture_damage(b->native.target, TP_WIRE_CAPTURE_CONTENT, &diff);
		if (b->dma) {
			struct tp_capture_egl_sample context;
			struct tp_wire_capture_sample sample = tp_capture_egl_sample_init(&context,
				b->renderer, &b->source, TP_WIRE_CAPTURE_CONTENT, (struct timespec){17, 313});
			tp_wire_capture_sample(b->native.target, TP_WIRE_CAPTURE_CONTENT, &sample);
			tp_capture_egl_sample_finish(&context);
		} else {
			tp_wire_capture_sample(b->native.target, TP_WIRE_CAPTURE_CONTENT,
				&(struct tp_wire_capture_sample){.width = WIDTH, .height = HEIGHT,
					.timestamp = {17, 313}, .data = b, .read_shm = bench_pixels});
		}
	}
}

/* Presentation time belongs to the reference output's own clock. */
static void bench_time(void *data, struct ext_image_copy_capture_frame_v1 *proxy,
	uint32_t hi, uint32_t lo, uint32_t nsec) {
	assert(nsec < 1000000000);
}
static const struct ext_image_copy_capture_frame_v1_listener bench_frame_listener = {
	ext_transform, ext_damage, bench_time, ext_ready, ext_failed,
};

static uint64_t ns(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void run(bool reference, size_t count, bool small, int drm,
	uint64_t *cpu, uint64_t *latency) {
	struct bench b = {0};
	setup(&b, reference, count, drm);
	for (unsigned i = 0; i < WARMUP + SAMPLES; i++) {
		struct tp_wire_capture_box diff = small && i ?
			(struct tp_wire_capture_box){16, 16, 16, 16} :
			(struct tp_wire_capture_box){0, 0, WIDTH, HEIGHT};
		for (int32_t y = diff.y; y < diff.y + diff.height; y++)
			for (int32_t x = diff.x; x < diff.x + diff.width; x++)
				b.pixels[y * WIDTH + x] ^= 0x0000ffff;
		struct ext_image_copy_capture_frame_v1 *frames[CLIENTS];
		for (size_t j = 0; j < count; j++) {
			struct bench_client *c = &b.clients[j];
			frames[j] = ext_image_copy_capture_session_v1_create_frame(c->session);
			ext_image_copy_capture_frame_v1_add_listener(frames[j], &bench_frame_listener, &c->frame);
			ext_image_copy_capture_frame_v1_attach_buffer(frames[j], c->buffer);
			if (!i)
				ext_image_copy_capture_frame_v1_damage_buffer(frames[j], 0, 0, WIDTH, HEIGHT);
			ext_image_copy_capture_frame_v1_capture(frames[j]);
		}
		uint64_t start = ns(CLOCK_MONOTONIC);
		for (size_t j = 0; j < count; j++)
			assert(wl_display_flush(b.clients[j].peer.display) >= 0);
		uint64_t cpu_start = ns(CLOCK_THREAD_CPUTIME_ID);
		bench_dispatch(&b);
		publish(&b, diff);
		bench_dispatch(&b);
		uint64_t server_cpu = ns(CLOCK_THREAD_CPUTIME_ID) - cpu_start;
		for (unsigned attempt = 0; attempt < 64; attempt++) {
			bool ready = true;
			for (size_t j = 0; j < count; j++) {
				struct bench_client *c = &b.clients[j];
				assert(read_peer(c->peer.display) >= 0 && !c->frame.failed);
				ready &= c->frame.ready == i + 1;
			}
			if (ready)
				break;
			uint64_t extra_cpu = ns(CLOCK_THREAD_CPUTIME_ID);
			assert(b.native.loop && tam_loop_iterate(b.native.loop, 100) == 0);
			server_cpu += ns(CLOCK_THREAD_CPUTIME_ID) - extra_cpu;
		}
		for (size_t j = 0; j < count; j++) {
			struct bench_client *c = &b.clients[j];
			assert(c->frame.ready == i + 1 && !c->frame.failed);
			ext_image_copy_capture_frame_v1_destroy(frames[j]);
			sync_pixels(c, DMA_BUF_SYNC_START);
			const uint32_t *row = (const void *)((const char *)c->pixels + diff.y * c->stride);
			assert(!((row[diff.x] ^ b.pixels[diff.y * WIDTH + diff.x]) & 0x00ffffffu));
			sync_pixels(c, DMA_BUF_SYNC_END);
		}
		if (i >= WARMUP) {
			cpu[i - WARMUP] = server_cpu;
			latency[i - WARMUP] = ns(CLOCK_MONOTONIC) - start;
		}
	}
	teardown(&b);
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(int argc, char **argv) {
	int drm = -1;
	if (argc == 2) {
		drm = open(argv[1], O_RDWR | O_CLOEXEC);
		assert(drm >= 0);
	}
	printf("1280x720 %s, microseconds (tam-pane / wlroots)\n", drm >= 0 ? "linear DMA-BUF" : "sealed SHM");
	puts("clients damage median-server-CPU p95-read-safe-latency");
	for (size_t clients = 1; clients <= CLIENTS; clients *= CLIENTS) {
		for (unsigned small = 0; small < 2; small++) {
			uint64_t cpu[2][ROUNDS * SAMPLES], latency[2][ROUNDS * SAMPLES];
			for (unsigned round = 0; round < ROUNDS; round++) {
				for (unsigned i = 0; i < 2; i++) {
					unsigned ref = (i + round) % 2;
					run(ref, clients, small, drm, cpu[ref] + round * SAMPLES,
						latency[ref] + round * SAMPLES);
				}
			}
			for (unsigned i = 0; i < 2; i++) {
				qsort(cpu[i], ROUNDS * SAMPLES, sizeof(uint64_t), compare);
				qsort(latency[i], ROUNDS * SAMPLES, sizeof(uint64_t), compare);
			}
			size_t median = ROUNDS * SAMPLES / 2, p95 = ROUNDS * SAMPLES * 95 / 100;
			printf("%zu %s %.2f / %.2f %.2f / %.2f\n", clients, small ? "16x16" : "full",
				cpu[0][median] / 1000., cpu[1][median] / 1000.,
				latency[0][p95] / 1000., latency[1][p95] / 1000.);
		}
	}
	if (drm >= 0)
		close(drm);
}
