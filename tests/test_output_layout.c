/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for the own output layout (P6 0.7.48). */
#include "check.h"
#include "tam-pane/output_layout.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool dbl_eq(double a, double b) {
	return fabs(a - b) < 0.01;
}
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/types/wlr_output.h>

static bool dummy_backend_start(struct wlr_backend *b) {
	(void)b;
	return true;
}

static const struct wlr_backend_impl dummy_backend_impl = {
	.start = dummy_backend_start,
};

static bool dummy_output_commit(struct wlr_output *o,
	const struct wlr_output_state *st) {
	(void)o;
	(void)st;
	return true;
}

static const struct wlr_output_impl dummy_output_impl = {
	.commit = dummy_output_commit,
};

static void make_output(struct wlr_backend *backend,
	struct wl_event_loop *loop, struct wlr_output *out,
	int32_t w, int32_t h, float scale) {
	memset(out, 0, sizeof(*out));
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	wlr_output_state_set_custom_mode(&st, w, h, 60000);
	wlr_output_state_set_scale(&st, scale);
	wlr_output_init(out, backend, &dummy_output_impl, loop, &st);
	wlr_output_state_finish(&st);
}

struct counters {
	int adds;
	int changes;
	int destroys;
	int entry_destroys;
	struct tp_output_layout_output *last_added;
	struct wl_listener add;
	struct wl_listener change;
	struct wl_listener destroy;
	struct wl_listener entry_destroy;
};

static void on_add(struct wl_listener *l, void *data) {
	struct counters *c = wl_container_of(l, c, add);
	c->adds++;
	c->last_added = data;
}

static void on_change(struct wl_listener *l, void *data) {
	struct counters *c = wl_container_of(l, c, change);
	(void)data;
	c->changes++;
}

static void on_destroy(struct wl_listener *l, void *data) {
	struct counters *c = wl_container_of(l, c, destroy);
	(void)data;
	c->destroys++;
	/* Self-remove: the layout frees its signal lists right after
	 * emitting destroy, so no listener may stay linked into them. */
	wl_list_remove(&c->destroy.link);
	c->destroy.notify = NULL;
}

static void on_entry_destroy(struct wl_listener *l, void *data) {
	struct counters *c = wl_container_of(l, c, entry_destroy);
	(void)data;
	c->entry_destroys++;
}

static void watch(struct tp_output_layout *layout, struct counters *c) {
	memset(c, 0, sizeof(*c));
	c->add.notify = on_add;
	wl_signal_add(&layout->events.add, &c->add);
	c->change.notify = on_change;
	wl_signal_add(&layout->events.change, &c->change);
	c->destroy.notify = on_destroy;
	wl_signal_add(&layout->events.destroy, &c->destroy);
}

static void unwatch(struct counters *c) {
	if (c->add.notify) {
		wl_list_remove(&c->add.link);
		c->add.notify = NULL;
	}
	if (c->change.notify) {
		wl_list_remove(&c->change.link);
		c->change.notify = NULL;
	}
	if (c->destroy.notify) {
		wl_list_remove(&c->destroy.link);
		c->destroy.notify = NULL;
	}
	if (c->entry_destroy.notify) {
		wl_list_remove(&c->entry_destroy.link);
		c->entry_destroy.notify = NULL;
	}
}

static void test_empty_layout(void) {
	struct wl_display *dpy = wl_display_create();
	CHECK(dpy != NULL);
	struct tp_output_layout *layout = tp_output_layout_create(dpy);
	CHECK(layout != NULL);

	struct tp_rect box = { .x = 9, .y = 9, .w = 9, .h = 9 };
	tp_output_layout_get_box(layout, NULL, &box);
	CHECK(box.x == 0 && box.y == 0 && box.w == 0 && box.h == 0);

	CHECK(tp_output_layout_output_at(layout, 10, 10) == NULL);
	CHECK(!tp_output_layout_contains_point(layout, NULL, 10, 10));

	double dx = -1, dy = -1;
	tp_output_layout_closest_point(layout, NULL, 5, 6, &dx, &dy);
	CHECK(dx == 5 && dy == 6);

	struct tp_rect target = { .x = 0, .y = 0, .w = 10, .h = 10 };
	CHECK(!tp_output_layout_intersects(layout, NULL, &target));

	/* NULL reference and NULL output are safe no-ops. */
	CHECK(tp_output_layout_get(layout, NULL) == NULL);
	tp_output_layout_remove(layout, NULL);
	tp_output_layout_output_coords(layout, NULL, &dx, &dy);

	tp_output_layout_destroy(layout);
	wl_display_destroy(dpy);
}

static void test_add_and_auto(void) {
	struct wl_display *dpy = wl_display_create();
	CHECK(dpy != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(dpy);
	struct tp_output_layout *layout = tp_output_layout_create(dpy);
	CHECK(layout != NULL);
	struct counters c;
	watch(layout, &c);

	struct wlr_backend backend = {0};
	wlr_backend_init(&backend, &dummy_backend_impl);
	struct wlr_output out1, out2;
	make_output(&backend, loop, &out1, 1920, 1080, 1.0f);
	make_output(&backend, loop, &out2, 1280, 720, 1.0f);

	CHECK(tp_output_layout_add(layout, &out1, 0, 0) != NULL);
	CHECK(c.adds == 1 && c.changes == 1);
	CHECK(tp_output_layout_get(layout, &out1) != NULL);
	CHECK(tp_output_layout_get(layout, &out2) == NULL);

	struct tp_rect box = {0};
	tp_output_layout_get_box(layout, &out1, &box);
	CHECK(box.x == 0 && box.y == 0 && box.w == 1920 &&
		box.h == 1080);

	CHECK(tp_output_layout_output_at(layout, 100, 100) == &out1);
	CHECK(tp_output_layout_output_at(layout, 2000, 100) == NULL);
	CHECK(tp_output_layout_contains_point(layout, &out1, 100, 100));
	CHECK(!tp_output_layout_contains_point(layout, &out2, 100, 100));

	/* Auto output packs right of the manual one. */
	CHECK(tp_output_layout_add_auto(layout, &out2) != NULL);
	CHECK(c.adds == 2);
	tp_output_layout_get_box(layout, &out2, &box);
	CHECK(box.x == 1920 && box.y == 0 && box.w == 1280 &&
		box.h == 720);
	tp_output_layout_get_box(layout, NULL, &box);
	CHECK(box.x == 0 && box.y == 0 && box.w == 3200 &&
		box.h == 1080);
	CHECK(tp_output_layout_output_at(layout, 2000, 100) == &out2);

	/* Re-adding moves without a second add event. The auto output
	 * re-packs right of the moved manual output: (2020, 200). */
	CHECK(tp_output_layout_add(layout, &out1, 100, 200) != NULL);
	CHECK(c.adds == 2 && c.changes == 3);
	tp_output_layout_get_box(layout, &out1, &box);
	CHECK(box.x == 100 && box.y == 200);
	tp_output_layout_get_box(layout, &out2, &box);
	CHECK(box.x == 2020 && box.y == 200 && box.w == 1280 &&
		box.h == 720);

	/* Output coordinates are layout minus the entry origin. */
	double lx = 2100, ly = 300;
	tp_output_layout_output_coords(layout, &out2, &lx, &ly);
	CHECK(lx == 80 && ly == 100);

	/* Closest point across the whole layout (tp_rect_closest_point
	 * rounds through wl_fixed, so compare with tolerance). */
	double cx = -1, cy = -1;
	tp_output_layout_closest_point(layout, NULL, 5000, 5000, &cx, &cy);
	CHECK(dbl_eq(cx, 3300) && dbl_eq(cy, 920));
	/* Reference filters to that output's box. */
	cx = -1;
	cy = -1;
	tp_output_layout_closest_point(layout, &out1, 5000, 5000, &cx, &cy);
	CHECK(dbl_eq(cx, 2020) && dbl_eq(cy, 1280));

	/* Adjacent outputs from the output centers. */
	struct wlr_output *adj = tp_output_layout_adjacent_output(
		layout, TP_DIR_RIGHT, &out1, 1060, 740);
	CHECK(adj == &out2);
	CHECK(tp_output_layout_adjacent_output(layout, TP_DIR_LEFT,
		&out1, 1060, 740) == NULL);
	CHECK(tp_output_layout_adjacent_output(layout, TP_DIR_LEFT,
		&out2, 2660, 560) == &out1);

	/* Box intersection. */
	struct tp_rect hit = { .x = 3000, .y = 300, .w = 100, .h = 100 };
	struct tp_rect miss = { .x = 5000, .y = 5000, .w = 10, .h = 10 };
	CHECK(tp_output_layout_intersects(layout, NULL, &hit));
	CHECK(!tp_output_layout_intersects(layout, NULL, &miss));
	CHECK(tp_output_layout_intersects(layout, &out2, &hit));
	CHECK(!tp_output_layout_intersects(layout, &out1, &hit));

	/* Entry destroy signal fires on remove. */
	struct tp_output_layout_output *pub =
		tp_output_layout_get(layout, &out2);
	c.entry_destroy.notify = on_entry_destroy;
	wl_signal_add(&pub->events.destroy, &c.entry_destroy);
	tp_output_layout_remove(layout, &out2);
	CHECK(c.entry_destroys == 1);
	wl_list_remove(&c.entry_destroy.link);
	c.entry_destroy.notify = NULL;
	CHECK(tp_output_layout_get(layout, &out2) == NULL);
	CHECK(tp_output_layout_output_at(layout, 2000, 100) == NULL);
	tp_output_layout_get_box(layout, NULL, &box);
	CHECK(box.w == 1920 && box.h == 1080);

	/* Removing again is a no-op. */
	tp_output_layout_remove(layout, &out2);

	/* Destroying an output withdraws its entry via the addon. */
	CHECK(tp_output_layout_add_auto(layout, &out2) != NULL);
	CHECK(tp_output_layout_get(layout, &out2) != NULL);
	wlr_output_finish(&out2);
	CHECK(tp_output_layout_get(layout, &out2) == NULL);

	unwatch(&c);
	tp_output_layout_destroy(layout);
	wlr_output_finish(&out1);
	wlr_backend_finish(&backend);
	wl_display_destroy(dpy);
}

static void test_scale_and_destroy(void) {
	struct wl_display *dpy = wl_display_create();
	CHECK(dpy != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(dpy);
	struct tp_output_layout *layout = tp_output_layout_create(dpy);
	CHECK(layout != NULL);
	struct counters c;
	watch(layout, &c);

	struct wlr_backend backend = {0};
	wlr_backend_init(&backend, &dummy_backend_impl);
	struct wlr_output out;
	make_output(&backend, loop, &out, 1920, 1080, 2.0f);

	CHECK(tp_output_layout_add(layout, &out, 10, 20) != NULL);
	struct tp_rect box = {0};
	tp_output_layout_get_box(layout, &out, &box);
	CHECK(box.x == 10 && box.y == 20 && box.w == 960 &&
		box.h == 540);
	CHECK(tp_output_layout_output_at(layout, 500, 300) == &out);
	CHECK(tp_output_layout_output_at(layout, 1000, 300) == NULL);

	unwatch(&c);
	tp_output_layout_destroy(layout);
	/* Destroying the layout first leaves a plain output behind. */
	CHECK(tp_output_layout_get(NULL, &out) == NULL);
	wlr_output_finish(&out);
	wlr_backend_finish(&backend);
	wl_display_destroy(dpy);

	/* Layout destroy emits destroy and drops the display listener. */
	struct wl_display *dpy2 = wl_display_create();
	CHECK(dpy2 != NULL);
	struct tp_output_layout *layout2 = tp_output_layout_create(dpy2);
	CHECK(layout2 != NULL);
	struct counters c2;
	watch(layout2, &c2);
	/* Add/change listeners must come off before the layout frees
	 * its signal lists; the destroy listener removes itself. */
	wl_list_remove(&c2.add.link);
	c2.add.notify = NULL;
	wl_list_remove(&c2.change.link);
	c2.change.notify = NULL;
	tp_output_layout_destroy(layout2);
	CHECK(c2.destroys == 1);
	unwatch(&c2);
	wl_display_destroy(dpy2);
}

int main(void) {
	test_empty_layout();
	test_add_and_auto();
	test_scale_and_destroy();
	CHECK_DONE("test_output_layout");
}
