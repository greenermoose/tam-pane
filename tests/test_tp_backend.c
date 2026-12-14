/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for the native tp_backend registry, tp_buffer view,
 * tp_output snapshot and tp_input_device kind (P6 0.7.56). */
#include "check.h"
#include "tam-pane/allocator.h"
#include "tam-pane/buffer.h"
#include "tam-pane/headless.h"
#include "tam-pane/input.h"
#include "tam-pane/tp_backend.h"
#include "tam-pane/tp_output.h"
#include <drm/drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>

struct output_watch {
	int count;
	struct wlr_output *last;
};

static void on_new_output(void *data, struct wlr_output *output) {
	struct output_watch *w = data;
	w->count++;
	w->last = output;
}

static void test_empty_registry(void) {
	struct tp_backend_registry r;
	tp_backend_registry_init(&r);
	CHECK(tp_backend_registry_len(&r) == 0);
	CHECK(tp_backend_registry_primary_wlr(&r) == NULL);
	CHECK(tp_backend_registry_drm_fd(&r) == -1);
	CHECK(!tp_backend_registry_start(&r));
	CHECK(tp_backend_registry_test_or_commit(&r, NULL, 0, false));
	CHECK(tp_backend_registry_test_or_commit(&r, NULL, 0, true));
	CHECK(!tp_backend_registry_test_or_commit(&r, NULL, 1, false));
	tp_backend_registry_destroy(&r);
	CHECK(tp_backend_registry_len(&r) == 0);
}

static void test_buffer_resolve(void) {
	struct tp_buffer view;
	CHECK(!tp_buffer_resolve(NULL, &view));
	struct wlr_allocator *alloc = tp_shm_allocator_create();
	CHECK(alloc != NULL);
	struct wlr_drm_format fmt = {.format = DRM_FORMAT_XRGB8888};
	struct wlr_buffer *b = wlr_allocator_create_buffer(alloc, 64, 32, &fmt);
	CHECK(b != NULL);
	CHECK(tp_buffer_resolve(b, &view));
	CHECK(view.wlr == b);
	CHECK(view.width == 64 && view.height == 32);
	CHECK(view.has_shm && !view.has_dmabuf);
	CHECK(view.caps == WLR_BUFFER_CAP_SHM);
	CHECK(view.shm.format == DRM_FORMAT_XRGB8888);
	CHECK(view.shm.stride == 64 * 4);
	CHECK(view.shm.fd >= 0);

	/* Lock/unlock/drop wrappers forward (create returns one lock). */
	struct wlr_buffer *locked = tp_buffer_lock(b);
	CHECK(locked == b);
	tp_buffer_unlock(locked);
	tp_buffer_unlock(NULL);
	tp_buffer_drop(NULL);
	CHECK(tp_buffer_lock(NULL) == NULL);
	tp_buffer_drop(b);
	wlr_allocator_destroy(alloc);
}

static void test_output_modes(void) {
	struct tp_output out = {0};
	struct tp_mode modes[] = {
		{1920, 1080, 60000, false, NULL},
		{1920, 1080, 59940, true, NULL},
		{1280, 720, 60000, false, NULL},
	};
	memcpy(out.modes, modes, sizeof(modes));
	out.modes_len = 3;
	out.has_preferred = true;
	out.preferred_index = 1;

	const struct tp_mode *pref = tp_output_preferred_mode(&out);
	CHECK(pref && pref->refresh == 59940);
	/* No flagged preference: wlroots semantics fall back to first. */
	out.has_preferred = false;
	pref = tp_output_preferred_mode(&out);
	CHECK(pref && pref->refresh == 60000 && pref->width == 1920);
	out.has_preferred = true;
	out.preferred_index = 1;

	const struct tp_mode *m =
		tp_output_find_mode(&out, 1920, 1080, 0);
	CHECK(m && m->refresh == 60000);
	m = tp_output_find_mode(&out, 1920, 1080, 59950);
	CHECK(m && m->refresh == 59940);
	m = tp_output_find_mode(&out, 800, 600, 60000);
	CHECK(m == NULL);
	CHECK(tp_output_preferred_mode(NULL) == NULL);
	CHECK(tp_output_find_mode(NULL, 1, 1, 0) == NULL);

	struct tp_output empty = {0};
	CHECK(tp_output_preferred_mode(&empty) == NULL);
	CHECK(!tp_output_snapshot(NULL, &out));
}

static void test_input_kinds(void) {
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_KEYBOARD) ==
		TP_INPUT_DEVICE_KIND_KEYBOARD);
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_POINTER) ==
		TP_INPUT_DEVICE_KIND_POINTER);
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_TOUCH) ==
		TP_INPUT_DEVICE_KIND_TOUCH);
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_TABLET) ==
		TP_INPUT_DEVICE_KIND_TABLET);
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_TABLET_PAD) ==
		TP_INPUT_DEVICE_KIND_TABLET_PAD);
	CHECK(tp_input_device_kind_from_wlr(WLR_INPUT_DEVICE_SWITCH) ==
		TP_INPUT_DEVICE_KIND_SWITCH);
	CHECK(tp_input_device_kind_from_wlr(999) ==
		TP_INPUT_DEVICE_KIND_OTHER);
	CHECK(strcmp(tp_input_device_kind_name(TP_INPUT_DEVICE_KIND_TOUCH),
		"touch") == 0);
	CHECK(strcmp(tp_input_device_type_name(WLR_INPUT_DEVICE_TABLET_PAD),
		"tablet_pad") == 0);
	CHECK(strcmp(tp_input_device_type_name(999), "unknown") == 0);
}

static void test_registry_headless(void) {
	unsetenv("TAM_PANE_HEADLESS");
	setenv("WLR_HEADLESS_OUTPUTS", "1", 1);

	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);

	struct output_watch watch = {0};
	struct tp_backend_registry r;
	tp_backend_registry_init(&r);
	tp_backend_registry_set_new_output_callback(&r, on_new_output, &watch);

	struct wlr_backend *b1 = tp_headless_backend_create(dispatch, loop);
	CHECK(b1 != NULL);
	CHECK(tp_backend_registry_add(&r, b1, TP_BACKEND_HEADLESS));
	CHECK(tp_backend_registry_len(&r) == 1);
	CHECK(tp_backend_registry_primary_wlr(&r) == b1);
	CHECK(tp_backend_registry_drm_fd(&r) == -1);
	CHECK(r.entries[0].buffer_caps == b1->buffer_caps);
	CHECK(tp_backend_registry_start(&r));
	CHECK(r.entries[0].started);
	CHECK(watch.count == 1 && watch.last != NULL);
	struct wlr_output *o1 = watch.last;

	struct wlr_output *o2 = tp_headless_add_output(b1, 800, 600);
	CHECK(o2 != NULL);
	CHECK(watch.count == 2 && watch.last == o2);

	/* Grouped test/commit on one backend. */
	struct wlr_backend_output_state states[1];
	memset(states, 0, sizeof(states));
	states[0].output = o1;
	wlr_output_state_init(&states[0].base);
	wlr_output_state_set_enabled(&states[0].base, true);
	CHECK(tp_backend_registry_test_or_commit(&r, states, 1, false));
	CHECK(tp_backend_registry_test_or_commit(&r, states, 1, true));
	CHECK(o1->enabled);
	wlr_output_state_finish(&states[0].base);

	/* A state with no output is refused without touching backends. */
	struct wlr_backend_output_state bad[1];
	memset(bad, 0, sizeof(bad));
	CHECK(!tp_backend_registry_test_or_commit(&r, bad, 1, true));

	tp_backend_registry_destroy(&r);
	CHECK(tp_backend_registry_len(&r) == 0);
	wl_display_destroy(display);
	tam_loop_free(dispatch);
	unsetenv("WLR_HEADLESS_OUTPUTS");
}

static void test_registry_two_backends_and_cap(void) {
	unsetenv("TAM_PANE_HEADLESS");
	setenv("WLR_HEADLESS_OUTPUTS", "1", 1);

	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);

	struct output_watch w2 = {0};
	struct tp_backend_registry r;
	tp_backend_registry_init(&r);
	tp_backend_registry_set_new_output_callback(&r, on_new_output, &w2);

	struct wlr_backend *b1 = tp_headless_backend_create(dispatch, loop);
	struct wlr_backend *b2 = tp_headless_backend_create(dispatch, loop);
	CHECK(b1 != NULL && b2 != NULL);
	CHECK(tp_backend_registry_add(&r, b1, TP_BACKEND_HEADLESS));
	/* Callback swap applies to already-registered entries. */
	tp_backend_registry_set_new_output_callback(&r, on_new_output, &w2);
	CHECK(tp_backend_registry_add(&r, b2, TP_BACKEND_HEADLESS));
	CHECK(tp_backend_registry_start(&r));
	CHECK(w2.count == 2);

	/* Interleaved states across both backends commit in one call. */
	struct wlr_output *extra2 = tp_headless_add_output(b2, 640, 480);
	struct wlr_output *extra1 = tp_headless_add_output(b1, 640, 480);
	CHECK(extra1 != NULL && extra2 != NULL);
	struct wlr_output *firsts[2] = {extra1, extra2};
	struct wlr_backend_output_state states[2];
	memset(states, 0, sizeof(states));
	states[0].output = firsts[1];
	states[1].output = firsts[0];
	for (int i = 0; i < 2; i++) {
		wlr_output_state_init(&states[i].base);
		wlr_output_state_set_enabled(&states[i].base, true);
	}
	CHECK(tp_backend_registry_test_or_commit(&r, states, 2, false));
	CHECK(tp_backend_registry_test_or_commit(&r, states, 2, true));
	CHECK(firsts[0]->enabled && firsts[1]->enabled);
	for (int i = 0; i < 2; i++)
		wlr_output_state_finish(&states[i].base);

	/* Cap: two slots used, two more fit, the fifth is refused and
	 * stays caller-owned. */
	struct wlr_backend *b3 = tp_headless_backend_create(dispatch, loop);
	struct wlr_backend *b4 = tp_headless_backend_create(dispatch, loop);
	struct wlr_backend *b5 = tp_headless_backend_create(dispatch, loop);
	CHECK(b3 != NULL && b4 != NULL && b5 != NULL);
	CHECK(tp_backend_registry_add(&r, b3, TP_BACKEND_HEADLESS));
	CHECK(tp_backend_registry_add(&r, b4, TP_BACKEND_HEADLESS));
	CHECK(!tp_backend_registry_add(&r, b5, TP_BACKEND_HEADLESS));
	wlr_backend_destroy(b5);

	tp_backend_registry_destroy(&r);
	wl_display_destroy(display);
	tam_loop_free(dispatch);
	unsetenv("WLR_HEADLESS_OUTPUTS");
}

static void test_child_self_destroy_safe(void) {
	setenv("WLR_HEADLESS_OUTPUTS", "0", 1);
	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);
	struct wlr_backend *b1 = tp_headless_backend_create(dispatch, loop);
	struct wlr_backend *b2 = tp_headless_backend_create(dispatch, loop);
	CHECK(b1 != NULL && b2 != NULL);

	struct tp_backend_registry r;
	tp_backend_registry_init(&r);
	CHECK(tp_backend_registry_add(&r, b1, TP_BACKEND_HEADLESS));
	CHECK(tp_backend_registry_add(&r, b2, TP_BACKEND_HEADLESS));

	/* Child self-destructs before registry teardown (e.g. nested disconnect):
	 * registry must unlink listeners and not double-free or UAF. */
	wlr_backend_destroy(b1);
	CHECK(r.entries[0].wlr == NULL);
	CHECK(r.entries[1].wlr == b2);

	tp_backend_registry_destroy(&r);
	wl_display_destroy(display);
	tam_loop_free(dispatch);
	unsetenv("WLR_HEADLESS_OUTPUTS");
}

int main(void) {
	test_empty_registry();
	test_buffer_resolve();
	test_output_modes();
	test_input_kinds();
	test_registry_headless();
	test_registry_two_backends_and_cap();
	test_child_self_destroy_safe();
	CHECK_DONE("test_tp_backend");
}
