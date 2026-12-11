/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/cursor.c via tp_cursor_ops. */
#include "check.h"
#include "tam-pane/cursor.h"
#include <stdlib.h>
#include <string.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#include "tam-pane/output_layout.h"

struct fake {
	struct tp_rect layout_box;
	int closest_calls;
	double last_lx, last_ly;
	int texture_create_calls;
	int texture_destroy_calls;
	int add_texture_calls;
	struct tp_rect last_dst_box;
	int damage_calls;
	struct tp_rect last_damage_box;
	int schedule_calls;
	struct wlr_buffer *last_tex_buf;
};

static void fake_closest(void *ctx, struct tp_output_layout *layout,
	struct wlr_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly) {
	struct fake *f = ctx;
	(void)layout;
	(void)reference;
	f->closest_calls++;
	f->last_lx = lx;
	f->last_ly = ly;
	if (lx < f->layout_box.x)
		lx = f->layout_box.x;
	if (ly < f->layout_box.y)
		ly = f->layout_box.y;
	if (lx > f->layout_box.x + f->layout_box.w)
		lx = f->layout_box.x + f->layout_box.w;
	if (ly > f->layout_box.y + f->layout_box.h)
		ly = f->layout_box.y + f->layout_box.h;
	*dest_lx = lx;
	*dest_ly = ly;
}

static bool fake_contains(void *ctx, struct tp_output_layout *layout,
	struct wlr_output *reference, int lx, int ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
	return true;
}

static void fake_output_coords(void *ctx, struct tp_output_layout *layout,
	struct wlr_output *reference, double *lx, double *ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
}

static void fake_get_box(void *ctx, struct tp_output_layout *layout,
	struct wlr_output *reference, struct tp_rect *dest_box) {
	struct fake *f = ctx;
	(void)layout;
	(void)reference;
	*dest_box = f->layout_box;
}

static struct wlr_texture *fake_texture_from_buffer(void *ctx,
	struct wlr_output *output, struct wlr_buffer *buffer, bool *out_owned) {
	struct fake *f = ctx;
	(void)output;
	if (out_owned)
		*out_owned = true;
	if (f) {
		f->texture_create_calls++;
		f->last_tex_buf = buffer;
	}
	return (struct wlr_texture *)0x1;
}

static void fake_texture_destroy(void *ctx, struct wlr_texture *texture) {
	struct fake *f = ctx;
	(void)texture;
	if (f)
		f->texture_destroy_calls++;
}

static bool fake_add_texture(void *ctx, struct tp_egl_render_pass *pass,
	struct wlr_output *output, struct wlr_texture *texture,
	const struct tp_rect *dst_box, const struct tp_region *clip) {
	struct fake *f = ctx;
	(void)pass;
	(void)output;
	(void)texture;
	(void)clip;
	if (f) {
		f->add_texture_calls++;
		if (dst_box)
			f->last_dst_box = *dst_box;
	}
	return true;
}

static bool fake_damage_output(void *ctx, struct wlr_output *output,
	const struct tp_rect *box) {
	struct fake *f = ctx;
	(void)output;
	if (f) {
		f->damage_calls++;
		if (box)
			f->last_damage_box = *box;
	}
	return true;
}

static bool fake_schedule_frame(void *ctx, struct wlr_output *output) {
	struct fake *f = ctx;
	(void)output;
	if (f)
		f->schedule_calls++;
	return true;
}

static const struct tp_cursor_ops fake_ops = {
	.layout_closest_point = fake_closest,
	.layout_contains_point = fake_contains,
	.layout_output_coords = fake_output_coords,
	.layout_get_box = fake_get_box,
	.texture_from_buffer = fake_texture_from_buffer,
	.texture_destroy = fake_texture_destroy,
	.add_texture_to_pass = fake_add_texture,
	.damage_output = fake_damage_output,
	.schedule_output_frame = fake_schedule_frame,
};

static void test_env_validation(void) {
	bool use_tam = true;

	unsetenv("TAM_PANE_CURSOR");
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "", 1);
	use_tam = false;
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "wlr", 1);
	use_tam = false;
	CHECK(!tp_cursor_env_valid(&use_tam));

	setenv("TAM_PANE_CURSOR", "tam", 1);
	use_tam = false;
	CHECK(tp_cursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_CURSOR", "bogus", 1);
	use_tam = true;
	CHECK(!tp_cursor_env_valid(&use_tam));

	setenv("TAM_PANE_CURSOR", "WLR", 1);
	CHECK(!tp_cursor_env_valid(NULL));

	unsetenv("TAM_PANE_CURSOR");
}

static void test_tam_move_without_layout(void) {
	struct fake f = {
		.layout_box = { .x = 0, .y = 0, .w = 1920, .h = 1080 },
	};
	setenv("TAM_PANE_CURSOR", "tam", 1);
	struct tp_cursor *cur = tp_cursor_create_with_ops(&fake_ops, &f);
	CHECK(cur != NULL);
	CHECK(cur->x == 0 && cur->y == 0);

	/* Without a layout, move applies deltas with no constrain call. */
	tp_cursor_move(cur, NULL, 50, -25);
	CHECK(cur->x == 50 && cur->y == -25);
	CHECK(f.closest_calls == 0);

	tp_cursor_move(cur, NULL, 10, 20);
	CHECK(cur->x == 60 && cur->y == -5);

	/* Warp without layout always succeeds. */
	CHECK(tp_cursor_warp(cur, NULL, 100, 200));
	CHECK(cur->x == 100 && cur->y == 200);

	/* Absolute without layout keeps current coords (empty box). */
	tp_cursor_warp_absolute(cur, NULL, 0.5, 0.25);
	CHECK(cur->x == 100 && cur->y == 200);

	/* Clear image is a no-op without outputs. */
	tp_cursor_set_buffer(cur, NULL, 0, 0, 1.0f);
	tp_cursor_set_surface(cur, NULL, 0, 0);

	tp_cursor_destroy(cur);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_bogus_env_rejected(void) {
	setenv("TAM_PANE_CURSOR", "nope", 1);
	CHECK(tp_cursor_create(NULL) == NULL);
	CHECK(tp_cursor_create_with_ops(&fake_ops, NULL) == NULL);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_null_ops_rejected(void) {
	setenv("TAM_PANE_CURSOR", "tam", 1);
	struct tp_cursor_ops bad = fake_ops;
	bad.layout_closest_point = NULL;
	CHECK(tp_cursor_create_with_ops(&bad, NULL) == NULL);
	unsetenv("TAM_PANE_CURSOR");
}

static void test_wlr_retired(void) {
	/* Default (unset) is tam. TAM_PANE_CURSOR=wlr and WLR are rejected. */
	unsetenv("TAM_PANE_CURSOR");
	struct tp_cursor *cur = tp_cursor_create(NULL);
	CHECK(cur != NULL);
	tp_cursor_destroy(cur);

	setenv("TAM_PANE_CURSOR", "wlr", 1);
	CHECK(tp_cursor_create(NULL) == NULL);
	CHECK(tp_cursor_create_with_ops(&fake_ops, NULL) == NULL);

	setenv("TAM_PANE_CURSOR", "WLR", 1);
	CHECK(tp_cursor_create(NULL) == NULL);
	unsetenv("TAM_PANE_CURSOR");
}

#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/interfaces/wlr_output.h>

static void dummy_buf_destroy(struct wlr_buffer *buffer) {
	free(buffer);
}

static const struct wlr_buffer_impl dummy_buf_impl = {
	.destroy = dummy_buf_destroy,
};

static struct wlr_buffer *make_dummy_buf(int w, int h) {
	struct wlr_buffer *b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;
	wlr_buffer_init(b, &dummy_buf_impl, w, h);
	return b;
}

static bool dummy_backend_start(struct wlr_backend *b) { (void)b; return true; }
static const struct wlr_backend_impl dummy_backend_impl = {
	.start = dummy_backend_start,
};

static bool dummy_output_commit(struct wlr_output *o,
	const struct wlr_output_state *st) { (void)o; (void)st; return true; }
static const struct wlr_output_impl dummy_output_impl = {
	.commit = dummy_output_commit,
};

static void test_motion_no_redundant_set_buffer_and_hotspot_scale(void) {
	struct fake f = {
		.layout_box = { .x = 0, .y = 0, .w = 1920, .h = 1080 },
	};
	struct wl_display *dpy = wl_display_create();
	CHECK(dpy != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(dpy);
	struct tp_output_layout *layout = tp_output_layout_create(dpy);
	CHECK(layout != NULL);

	struct wlr_backend backend = {0};
	wlr_backend_init(&backend, &dummy_backend_impl);
	struct wlr_output out = {0};
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	wlr_output_state_set_custom_mode(&st, 2400, 1350, 60000);
	wlr_output_state_set_scale(&st, 1.25f);
	wlr_output_init(&out, &backend, &dummy_output_impl, loop, &st);
	wlr_output_state_finish(&st);

	tp_output_layout_add(layout, &out, 0, 0);

	struct tp_cursor *cur = tp_cursor_create_with_ops(&fake_ops, &f);
	CHECK(cur != NULL);
	tp_cursor_attach_output_layout(cur, layout);

	struct wlr_buffer *buf = make_dummy_buf(30, 30);
	CHECK(buf != NULL);

	/* Logical hotspot (10, 12) at buffer scale 1.25 -> buffer pixels (13, 15).
	 * Cursor is at (0, 0), so the scaled box starts at (-13, -15). */
	tp_cursor_set_buffer(cur, buf, 10, 12, 1.25f);
	CHECK(f.texture_create_calls == 1);
	CHECK(f.last_tex_buf == buf);
	struct tp_rect cbox = {0};
	CHECK(tp_cursor_output_box(cur, &out, &cbox));
	CHECK(cbox.x == -13 && cbox.y == -15);
	CHECK(cbox.w == 30 && cbox.h == 30);
	CHECK(f.damage_calls == 1);
	CHECK(f.last_damage_box.x == -13 && f.last_damage_box.y == -15);

	/* Subsequent moves must only move/damage, never re-import the texture. */
	tp_cursor_move(cur, NULL, 10, 20);
	tp_cursor_move(cur, NULL, 5, 5);
	tp_cursor_move(cur, NULL, 1, 2);
	CHECK(f.texture_create_calls == 1);
	CHECK(f.damage_calls == 1 + 3 * 2);
	CHECK(f.schedule_calls == f.damage_calls);

	/* Paint query: output scale 1.25, cursor at (16, 27) logical ->
	 * scaled (20, 33) minus hotspot (13, 15) = box (7, 18), 30x30. */
	struct tp_region clip;
	tp_region_init_rect(&clip, 0, 0, 2400, 1350);
	CHECK(tp_cursor_add_to_render_pass(cur, (void *)0x1, &out, &clip));
	CHECK(f.add_texture_calls == 1);
	CHECK(f.last_dst_box.x == 7 && f.last_dst_box.y == 18);
	CHECK(f.last_dst_box.w == 30 && f.last_dst_box.h == 30);
	tp_region_fini(&clip);

	/* Replacing the image destroys the old texture and damages old+new. */
	struct wlr_buffer *buf2 = make_dummy_buf(24, 24);
	CHECK(buf2 != NULL);
	int dmg_before = f.damage_calls;
	tp_cursor_set_buffer(cur, buf2, 4, 4, 1.0f);
	CHECK(f.texture_create_calls == 2);
	CHECK(f.texture_destroy_calls == 1);
	CHECK(f.damage_calls == dmg_before + 2);
	CHECK(tp_cursor_output_box(cur, &out, &cbox));
	/* Logical 24x24 buffer at buffer_scale 1.0 on a 1.25x output scales
	 * to 30x30 physical pixels (mixed-DPI parity with wlroots). */
	CHECK(cbox.w == 30 && cbox.h == 30);
	wlr_buffer_drop(buf2);

	/* Clearing the buffer hides once; clearing again is a no-op. */
	dmg_before = f.damage_calls;
	tp_cursor_set_buffer(cur, NULL, 0, 0, 1.0f);
	CHECK(f.damage_calls == dmg_before + 1);
	CHECK(f.texture_destroy_calls == 2);
	CHECK(!tp_cursor_output_box(cur, &out, &cbox));
	dmg_before = f.damage_calls;
	tp_cursor_set_buffer(cur, NULL, 0, 0, 1.0f);
	CHECK(f.damage_calls == dmg_before);

	/* Detaching output layout cleans up output slots and listeners. */
	tp_cursor_attach_output_layout(cur, NULL);
	CHECK(!tp_cursor_output_box(cur, &out, &cbox));

	tp_cursor_destroy(cur);
	wlr_buffer_drop(buf);
	tp_output_layout_remove(layout, &out);
	wlr_output_finish(&out);
	wlr_backend_finish(&backend);
	wl_display_destroy(dpy);
}

int main(void) {
	test_env_validation();
	test_tam_move_without_layout();
	test_bogus_env_rejected();
	test_null_ops_rejected();
	test_wlr_retired();
	test_motion_no_redundant_set_buffer_and_hotspot_scale();
	CHECK_DONE("test_cursor");
}
