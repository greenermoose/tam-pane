/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/swapchain.h"
#include <drm/drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/backend.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/allocator.h>
#include <wlr/render/interface.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>

/* ---- Fake allocator and buffer ---- */

struct fake_buf {
	struct wlr_buffer base;
	int id;
};

static int bufs_created;
static int bufs_destroyed;

static void fake_buf_destroy(struct wlr_buffer *wlr_buf) {
	struct fake_buf *fb = wl_container_of(wlr_buf, fb, base);
	free(fb);
	bufs_destroyed++;
}

static bool fake_buf_get_dmabuf(struct wlr_buffer *wlr_buf,
		struct wlr_dmabuf_attributes *attribs) {
	(void)wlr_buf;
	(void)attribs;
	return false;
}

static bool fake_buf_begin_data_ptr(struct wlr_buffer *wlr_buf,
		uint32_t flags, void **data, uint32_t *format, size_t *stride) {
	(void)wlr_buf;
	(void)flags;
	(void)data;
	(void)format;
	(void)stride;
	return false;
}

static void fake_buf_end_data_ptr(struct wlr_buffer *wlr_buf) {
	(void)wlr_buf;
}

static const struct wlr_buffer_impl fake_buf_impl = {
	.destroy = fake_buf_destroy,
	.get_dmabuf = fake_buf_get_dmabuf,
	.begin_data_ptr_access = fake_buf_begin_data_ptr,
	.end_data_ptr_access = fake_buf_end_data_ptr,
};

struct fake_alloc {
	struct wlr_allocator base;
};

static struct wlr_buffer *fake_alloc_create(struct wlr_allocator *alloc,
		int width, int height, const struct wlr_drm_format *format) {
	(void)alloc;
	(void)format;
	struct fake_buf *buf = calloc(1, sizeof(*buf));
	if (!buf)
		return NULL;
	wlr_buffer_init(&buf->base, &fake_buf_impl, width, height);
	buf->id = bufs_created++;
	return &buf->base;
}

static void fake_alloc_destroy(struct wlr_allocator *alloc) {
	struct fake_alloc *fa = wl_container_of(alloc, fa, base);
	free(fa);
}

static const struct wlr_allocator_interface fake_alloc_impl = {
	.create_buffer = fake_alloc_create,
	.destroy = fake_alloc_destroy,
};

static struct wlr_allocator *fake_allocator_new(void) {
	struct fake_alloc *alloc = calloc(1, sizeof(*alloc));
	wlr_allocator_init(&alloc->base, &fake_alloc_impl,
		WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_DATA_PTR);
	return &alloc->base;
}

static struct wlr_drm_format make_format(uint32_t fmt, uint64_t mod0,
		uint64_t mod1) {
	struct wlr_drm_format f = {0};
	f.format = fmt;
	f.len = mod1 == UINT64_MAX ? 1 : 2;
	f.capacity = f.len;
	f.modifiers = malloc(f.len * sizeof(uint64_t));
	f.modifiers[0] = mod0;
	if (f.len == 2)
		f.modifiers[1] = mod1;
	return f;
}

static void test_configure_acquire(void) {
	struct wlr_allocator *alloc = fake_allocator_new();
	struct tp_swapchain sc;
	tp_swapchain_init(&sc);
	CHECK(tp_swapchain_acquire(&sc) == NULL);

	struct wlr_drm_format fmt = make_format(DRM_FORMAT_XRGB8888,
		DRM_FORMAT_MOD_LINEAR, UINT64_MAX);
	CHECK(tp_swapchain_configure(&sc, alloc, 64, 32, &fmt));
	CHECK(tp_swapchain_matches(&sc, 64, 32, DRM_FORMAT_XRGB8888));
	CHECK(!tp_swapchain_matches(&sc, 32, 64, DRM_FORMAT_XRGB8888));

	struct wlr_buffer *a = tp_swapchain_acquire(&sc);
	struct wlr_buffer *b = tp_swapchain_acquire(&sc);
	CHECK(a && b && a != b);
	CHECK(bufs_created == 2);
	/* Same configure again keeps slots (no new buffers). */
	CHECK(tp_swapchain_configure(&sc, alloc, 64, 32, &fmt));
	struct wlr_buffer *c = tp_swapchain_acquire(&sc);
	CHECK(c && c != a && c != b);
	CHECK(bufs_created == 3);
	/* Releasing makes the slot reusable without allocation. */
	wlr_buffer_unlock(a);
	struct wlr_buffer *d = tp_swapchain_acquire(&sc);
	CHECK(d == a);
	CHECK(bufs_created == 3);
	wlr_buffer_unlock(b);
	wlr_buffer_unlock(c);
	wlr_buffer_unlock(d);

	/* Resize drops slots; next acquire allocates fresh at new size. */
	CHECK(tp_swapchain_configure(&sc, alloc, 32, 32, &fmt));
	struct wlr_buffer *e = tp_swapchain_acquire(&sc);
	CHECK(e && e->width == 32 && e->height == 32);
	wlr_buffer_unlock(e);

	/* Exhaustion: hold all four slots. */
	struct wlr_buffer *held[TP_SWAPCHAIN_CAP];
	for (int i = 0; i < TP_SWAPCHAIN_CAP; i++)
		held[i] = tp_swapchain_acquire(&sc);
	CHECK(tp_swapchain_acquire(&sc) == NULL);
	for (int i = 0; i < TP_SWAPCHAIN_CAP; i++)
		wlr_buffer_unlock(held[i]);

	tp_swapchain_finish(&sc);
	CHECK(!sc.inited && sc.format.modifiers == NULL);
	wlr_drm_format_finish(&fmt);
	wlr_allocator_destroy(alloc);
	CHECK(bufs_created == bufs_destroyed);
}

/* ---- Fake output + renderer for configure_output ---- */

static bool fake_test_result = true;
static int fake_test_calls;
static int fake_test_fail_next;

static bool fake_output_commit(struct wlr_output *output,
		const struct wlr_output_state *state) {
	(void)output;
	(void)state;
	return true;
}

static bool fake_output_test(struct wlr_output *output,
		const struct wlr_output_state *state) {
	(void)output;
	(void)state;
	fake_test_calls++;
	if (fake_test_fail_next > 0) {
		fake_test_fail_next--;
		return false;
	}
	return fake_test_result;
}

static void fake_output_destroy(struct wlr_output *output) {
	(void)output;
}

static const struct wlr_output_impl fake_output_impl = {
	.destroy = fake_output_destroy,
	.commit = fake_output_commit,
	.test = fake_output_test,
};

static void fake_backend_destroy(struct wlr_backend *backend) {
	(void)backend;
}

static bool fake_backend_start(struct wlr_backend *backend) {
	(void)backend;
	return true;
}

static const struct wlr_backend_impl fake_backend_impl = {
	.destroy = fake_backend_destroy,
	.start = fake_backend_start,
};

static struct wlr_drm_format_set render_set;
static uint64_t render_mods[2] = {DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID};

static const struct wlr_drm_format_set *fake_get_render_formats(
		struct wlr_renderer *renderer) {
	(void)renderer;
	return &render_set;
}

static void fake_renderer_destroy(struct wlr_renderer *renderer) {
	(void)renderer;
}

static struct wlr_render_pass *fake_begin_buffer_pass(
		struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		const struct wlr_buffer_pass_options *options) {
	(void)renderer;
	(void)buffer;
	(void)options;
	return NULL;
}

static const struct wlr_drm_format_set *fake_get_texture_formats(
		struct wlr_renderer *renderer, uint32_t buffer_caps) {
	(void)renderer;
	(void)buffer_caps;
	return &render_set;
}

static const struct wlr_renderer_impl fake_renderer_impl = {
	.get_texture_formats = fake_get_texture_formats,
	.get_render_formats = fake_get_render_formats,
	.destroy = fake_renderer_destroy,
	.begin_buffer_pass = fake_begin_buffer_pass,
};

static void test_configure_output(void) {
	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);

	struct wlr_backend backend;
	memset(&backend, 0, sizeof(backend));
	wlr_backend_init(&backend, &fake_backend_impl);
	backend.buffer_caps = WLR_BUFFER_CAP_DMABUF;

	struct wlr_renderer renderer;
	memset(&renderer, 0, sizeof(renderer));
	wlr_renderer_init(&renderer, &fake_renderer_impl,
		WLR_BUFFER_CAP_DMABUF);

	render_set.len = 1;
	render_set.capacity = 1;
	render_set.formats = calloc(1, sizeof(struct wlr_drm_format));
	render_set.formats[0].format = DRM_FORMAT_XRGB8888;
	render_set.formats[0].len = 2;
	render_set.formats[0].capacity = 2;
	render_set.formats[0].modifiers = render_mods;

	struct wlr_allocator *alloc = fake_allocator_new();
	struct wlr_output output;
	memset(&output, 0, sizeof(output));
	struct wlr_output_state init_state;
	wlr_output_state_init(&init_state);
	wlr_output_init(&output, &backend, &fake_output_impl, loop, &init_state);
	wlr_output_state_finish(&init_state);
	output.width = 800;
	output.height = 600;
	output.enabled = true;
	wlr_output_set_name(&output, "FAKE-1");
	CHECK(wlr_output_init_render(&output, alloc, &renderer));

	struct tp_swapchain sc;
	tp_swapchain_init(&sc);
	/* Happy path: explicit modifiers tested once, chain adopted. */
	fake_test_result = true;
	fake_test_calls = 0;
	CHECK(tp_swapchain_configure_output(&sc, &output, alloc, NULL));
	CHECK(tp_swapchain_matches(&sc, 800, 600, DRM_FORMAT_XRGB8888));
	CHECK(fake_test_calls == 1);
	struct wlr_buffer *buf = tp_swapchain_acquire(&sc);
	CHECK(buf && buf->width == 800);
	wlr_buffer_unlock(buf);
	/* Reuse: matching size needs no retest. */
	CHECK(tp_swapchain_configure_output(&sc, &output, alloc, NULL));
	CHECK(fake_test_calls == 1);
	/* Size change with failing test: old chain untouched. */
	output.width = 1024;
	fake_test_result = false;
	CHECK(!tp_swapchain_configure_output(&sc, &output, alloc, NULL));
	CHECK(tp_swapchain_matches(&sc, 800, 600, DRM_FORMAT_XRGB8888));
	CHECK(fake_test_calls == 3); /* explicit + implicit attempts */
	/* Retry: explicit test fails once, implicit-only format succeeds. */
	fake_test_result = true;
	fake_test_fail_next = 1;
	CHECK(tp_swapchain_configure_output(&sc, &output, alloc, NULL));
	CHECK(fake_test_calls == 5);
	CHECK(tp_swapchain_matches(&sc, 1024, 600, DRM_FORMAT_XRGB8888));
	CHECK(sc.format.len == 1 &&
		sc.format.modifiers[0] == DRM_FORMAT_MOD_INVALID);
	buf = tp_swapchain_acquire(&sc);
	CHECK(buf && buf->width == 1024);
	wlr_buffer_unlock(buf);

	tp_swapchain_finish(&sc);
	wlr_output_finish(&output);
	wlr_allocator_destroy(alloc);
	wlr_renderer_destroy(&renderer);
	wlr_backend_finish(&backend);
	/* render_set mods are static; don't let finish free them. */
	render_set.formats[0].modifiers = NULL;
	wlr_drm_format_set_finish(&render_set);
	wl_display_destroy(display);
	CHECK(bufs_created == bufs_destroyed);
}

int main(void) {
	test_configure_acquire();
	test_configure_output();
	CHECK_DONE("test_swapchain");
}
