/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/backend.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <tam.h>
#include "tam-pane/color_transform.h"

/* ---- Minimal fake DMABUF tp_hw_buffer ---- */

struct fake_buf {
	struct tp_hw_buffer base;
	uint32_t format;
};

static void fake_buf_destroy(struct tp_hw_buffer *tp_hw_buf) {
	struct fake_buf *fb = tp_container_of(tp_hw_buf, fb, base);
	tp_hw_buffer_finish(tp_hw_buf);
	free(fb);
}

static bool fake_buf_get_dmabuf(struct tp_hw_buffer *tp_hw_buf,
	struct tp_hw_dmabuf_attributes *attribs) {
	struct fake_buf *fb = tp_container_of(tp_hw_buf, fb, base);
	memset(attribs, 0, sizeof(*attribs));
	attribs->width = tp_hw_buf->width;
	attribs->height = tp_hw_buf->height;
	attribs->format = fb->format;
	attribs->modifier = 0;
	attribs->n_planes = 1;
	attribs->fd[0] = 99;
	attribs->stride[0] = (uint32_t)tp_hw_buf->width * 4u;
	return true;
}

static const struct tp_hw_buffer_impl fake_buf_impl = {
	.destroy = fake_buf_destroy,
	.get_dmabuf = fake_buf_get_dmabuf,
};

static struct tp_hw_buffer *fake_buf_create(int w, int h) {
	struct fake_buf *fb = calloc(1, sizeof(*fb));
	assert(fb != NULL);
	tp_hw_buffer_init(&fb->base, &fake_buf_impl, w, h);
	fb->format = 0x34325258u; /* XR24 */
	return &fb->base;
}

/* ---- Fake tam_kms ops ---- */

enum {
	P_CONN_CRTC = 10,
	P_CRTC_ACTIVE = 20,
	P_CRTC_MODE = 21,
	P_CRTC_GAMMA = 22,
	P_PLANE_CRTC = 31,
	P_PLANE_FB = 32,
	P_PLANE_SX = 33,
	P_PLANE_SY = 34,
	P_PLANE_SW = 35,
	P_PLANE_SH = 36,
	P_PLANE_CX = 37,
	P_PLANE_CY = 38,
	P_PLANE_CW = 39,
	P_PLANE_CH = 40,
};

struct fake_kms {
	uint32_t kernel_crtc[3];
	bool third_connected;
	int snapshot_reads;
	int test_calls;
	int commit_calls;
	int fail_next_tests;
	int fail_next_mode_blobs;
	int fail_errno;
	bool is_master;
	bool set_master_grants;
	int set_master_calls;
	int gamma_blobs_created;
	int fb_imports;
	int fb_destroys;
	uint32_t next_blob;
	uint32_t next_fb;
	struct tam_kms_request last_commit_req;
	unsigned int last_commit_flags;
	uint64_t last_flip_user_data;
	/* Like amdgpu and nouveau: a commit that will not wait is refused
	 * until the earlier pointer commit or page flip has been reported. */
	bool pointer_planes;
	bool busy;
	bool refuse_pointer;
	int refused;
	int waited;
};

static enum tam_kms_result f_snapshot_read(void *ctx, int fd,
	struct tam_kms_snapshot **out, struct tam_kms_error *err) {
	(void)fd;
	(void)err;
	struct fake_kms *f = ctx;
	f->snapshot_reads++;

	struct tam_kms_snapshot *s = calloc(1, sizeof(*s));
	assert(s != NULL);
	snprintf(s->driver, sizeof(s->driver), "fake");
	s->crtc_count = 3;
	uint32_t cids[3] = {108, 114, 120};
	for (size_t i = 0; i < 3; ++i) {
		s->crtcs[i].id = cids[i];
		s->crtcs[i].index = (uint32_t)i;
		s->crtcs[i].active = true;
		s->crtcs[i].gamma_lut_size = 256;
		s->crtcs[i].props.active = P_CRTC_ACTIVE;
		s->crtcs[i].props.mode_id = P_CRTC_MODE;
		s->crtcs[i].props.gamma_lut = P_CRTC_GAMMA;
	}

	const char *names[3] = {"HDMI-A-1", "DP-1", "DP-2"};
	uint32_t ids[3] = {128, 139, 148};
	s->connector_count = 3;
	for (size_t i = 0; i < 3; ++i) {
		s->connectors[i].id = ids[i];
		snprintf(s->connectors[i].name, sizeof(s->connectors[i].name), "%s", names[i]);
		s->connectors[i].connection = (i == 2 && !f->third_connected)
			? TAM_KMS_CONN_DISCONNECTED
			: TAM_KMS_CONN_CONNECTED;
		s->connectors[i].possible_crtcs = 0x7u;
		s->connectors[i].crtc_id = f->kernel_crtc[i];
		s->connectors[i].props.crtc_id = P_CONN_CRTC;
		s->connectors[i].mode_count = 2;
		s->connectors[i].modes[0] = (struct tam_kms_mode){
			.clock = 148500, .hdisplay = 1920, .htotal = 2200,
			.vdisplay = 1080, .vtotal = 1125, .vrefresh = 60,
			.type = (1u << 3), .name = "1920x1080"
		};
		s->connectors[i].modes[1] = (struct tam_kms_mode){
			.clock = 241500, .hdisplay = 2560, .htotal = 2720,
			.vdisplay = 1440, .vtotal = 1481, .vrefresh = 60,
			.type = 0, .name = "2560x1440"
		};
	}

	uint32_t pids[3] = {68, 60, 52};
	s->plane_count = 3;
	for (size_t i = 0; i < 3; ++i) {
		s->planes[i].id = pids[i];
		s->planes[i].type = TAM_KMS_PLANE_PRIMARY;
		s->planes[i].possible_crtcs = 1u << i;
		s->planes[i].crtc_id = cids[i];
		s->planes[i].props.crtc_id = P_PLANE_CRTC;
		s->planes[i].props.fb_id = P_PLANE_FB;
		s->planes[i].props.src_x = P_PLANE_SX;
		s->planes[i].props.src_y = P_PLANE_SY;
		s->planes[i].props.src_w = P_PLANE_SW;
		s->planes[i].props.src_h = P_PLANE_SH;
		s->planes[i].props.crtc_x = P_PLANE_CX;
		s->planes[i].props.crtc_y = P_PLANE_CY;
		s->planes[i].props.crtc_w = P_PLANE_CW;
		s->planes[i].props.crtc_h = P_PLANE_CH;
		s->planes[i].format_count = 1;
		s->planes[i].formats[0].fourcc = 0x34325258u;
		s->planes[i].formats[0].modifier_count = 1;
		s->planes[i].formats[0].modifiers[0] = 0;
	}

	for (size_t i = 0; f->pointer_planes && i < 3; ++i) {
		s->planes[3 + i] = s->planes[i];
		s->planes[3 + i].id = pids[i] + 100;
		s->planes[3 + i].type = TAM_KMS_PLANE_CURSOR;
		s->planes[3 + i].crtc_id = 0;
		s->plane_count = 4 + i;
	}

	*out = s;
	return TAM_KMS_OK;
}

static void f_snapshot_free(void *ctx, struct tam_kms_snapshot *snap) {
	(void)ctx;
	free(snap);
}

static bool has_pointer(const struct tam_kms_request *req) {
	for (size_t i = 0; i < req->count; ++i)
		if (req->entries[i].obj_id == 168)
			return true;
	return false;
}

static enum tam_kms_result f_apply(void *ctx, int fd,
	const struct tam_kms_request *req, unsigned int flags,
	uint64_t user_data, struct tam_kms_error *err) {
	(void)fd;
	struct fake_kms *f = ctx;
	if (flags & TAM_KMS_APPLY_TEST_ONLY) {
		f->test_calls++;
		if (f->fail_next_tests > 0) {
			f->fail_next_tests--;
			err->code = TAM_KMS_IO;
			err->system_errno = f->fail_errno ? f->fail_errno : EINVAL;
			snprintf(err->message, sizeof(err->message), "injected test failure");
			return TAM_KMS_IO;
		}
		return TAM_KMS_OK;
	}
	if (f->pointer_planes) {
		if (!(flags & TAM_KMS_APPLY_NONBLOCK)) {
			f->waited++;
			f->busy = false;
		} else if (f->refuse_pointer && has_pointer(req)) {
			err->code = TAM_KMS_IO;
			err->system_errno = EINVAL;
			return TAM_KMS_IO;
		} else if (f->busy) {
			f->refused++;
			err->code = TAM_KMS_IO;
			err->system_errno = EBUSY;
			return TAM_KMS_IO;
		}
		if (flags & TAM_KMS_APPLY_NONBLOCK) {
			assert(flags & TAM_KMS_APPLY_PAGE_FLIP_EVENT);
			f->busy = true;
		}
	}
	f->commit_calls++;
	f->last_commit_req = *req;
	f->last_commit_flags = flags;
	if (flags & TAM_KMS_APPLY_PAGE_FLIP_EVENT)
		f->last_flip_user_data = user_data;
	return TAM_KMS_OK;
}

static enum tam_kms_result f_blob_mode(void *ctx, int fd,
	const struct tam_kms_mode *mode, struct tam_kms_blob *out,
	struct tam_kms_error *err) {
	(void)fd; (void)mode;
	struct fake_kms *f = ctx;
	if (f->fail_next_mode_blobs > 0) {
		f->fail_next_mode_blobs--;
		err->code = TAM_KMS_IO;
		err->system_errno = EINVAL;
		return TAM_KMS_IO;
	}
	out->id = ++f->next_blob;
	out->owned = true;
	return TAM_KMS_OK;
}

static enum tam_kms_result f_blob_gamma(void *ctx, int fd,
	const struct tam_kms_gamma_lut_entry *lut, size_t count,
	struct tam_kms_blob *out, struct tam_kms_error *err) {
	(void)fd; (void)lut; (void)err;
	assert(count == 256);
	struct fake_kms *f = ctx;
	f->gamma_blobs_created++;
	out->id = ++f->next_blob;
	out->owned = true;
	return TAM_KMS_OK;
}

static enum tam_kms_result f_blob_destroy(void *ctx, int fd,
	struct tam_kms_blob *blob, struct tam_kms_error *err) {
	(void)ctx; (void)fd; (void)err;
	blob->id = 0;
	blob->owned = false;
	return TAM_KMS_OK;
}

static enum tam_kms_result f_fb_import(void *ctx, int fd,
	const struct tam_kms_dmabuf *buf, struct tam_kms_fb *out,
	struct tam_kms_error *err) {
	(void)fd; (void)buf; (void)err;
	struct fake_kms *f = ctx;
	f->fb_imports++;
	out->fb_id = ++f->next_fb;
	out->owned = true;
	return TAM_KMS_OK;
}

static enum tam_kms_result f_fb_destroy(void *ctx, int fd,
	struct tam_kms_fb *fb, struct tam_kms_error *err) {
	(void)fd; (void)err;
	struct fake_kms *f = ctx;
	if (fb->owned)
		f->fb_destroys++;
	fb->fb_id = 0;
	fb->owned = false;
	return TAM_KMS_OK;
}

static bool f_is_master(void *ctx, int fd) {
	(void)fd;
	struct fake_kms *f = ctx;
	return f->is_master;
}

static bool f_set_master(void *ctx, int fd) {
	(void)fd;
	struct fake_kms *f = ctx;
	f->set_master_calls++;
	if (!f->set_master_grants)
		return false;
	f->is_master = true;
	return true;
}

static const struct tp_kms_ops fake_ops = {
	.snapshot_read = f_snapshot_read,
	.snapshot_free = f_snapshot_free,
	.apply = f_apply,
	.blob_create_mode = f_blob_mode,
	.blob_create_gamma = f_blob_gamma,
	.blob_destroy = f_blob_destroy,
	.fb_import_dmabuf = f_fb_import,
	.fb_destroy = f_fb_destroy,
	.is_master = f_is_master,
	.set_master = f_set_master,
};

struct test_harness {
	struct tp_hw_output *outs[4];
	size_t out_count;
	int destroy_count;
	int frame_count;
	int present_count;
	bool last_presented;
	struct tp_listener new_output;
	struct tp_listener out_destroy[4];
	struct tp_listener out_frame[4];
	struct tp_listener out_present[4];
};

static void on_out_destroy(struct tp_listener *l, void *data) {
	struct tp_hw_output *o = data;
	struct test_harness *h = o->data;
	for (size_t i = 0; i < h->out_count; ++i) {
		if (h->outs[i] == o) {
			h->outs[i] = NULL;
			tp_list_remove(&h->out_frame[i].link);
			tp_list_remove(&h->out_present[i].link);
			break;
		}
	}
	h->destroy_count++;
	tp_list_remove(&l->link);
}

static void on_out_frame(struct tp_listener *l, void *data) {
	struct tp_hw_output *o = data;
	struct test_harness *h = o->data;
	(void)l;
	h->frame_count++;
}

static void on_out_present(struct tp_listener *l, void *data) {
	struct tp_hw_output_event_present *ev = data;
	struct test_harness *h = ev->output->data;
	(void)l;
	h->present_count++;
	h->last_presented = ev->presented;
}

static void on_new_output(struct tp_listener *l, void *data) {
	struct test_harness *h = tp_container_of(l, h, new_output);
	struct tp_hw_output *o = data;
	size_t idx = h->out_count++;
	assert(idx < 4);
	h->outs[idx] = o;
	o->data = h;
	h->out_destroy[idx].notify = on_out_destroy;
	tp_signal_add(&o->events.destroy, &h->out_destroy[idx]);
	h->out_frame[idx].notify = on_out_frame;
	tp_signal_add(&o->events.frame, &h->out_frame[idx]);
	h->out_present[idx].notify = on_out_present;
	tp_signal_add(&o->events.present, &h->out_present[idx]);
}

static bool req_has(const struct tam_kms_request *req,
	uint32_t obj, uint32_t prop, uint64_t val) {
	for (size_t i = 0; i < req->count; ++i) {
		if (req->entries[i].obj_id == obj &&
			req->entries[i].prop_id == prop &&
			req->entries[i].value == val)
			return true;
	}
	return false;
}

/* The pointer stays in hardware when the display is busy. On a GeForce 9400M
 * the first move came too soon after the image was set; it was refused, the
 * image stayed at the top left, and a second pointer was drawn. */
/* The kernel reports the update in flight. */
static void report(struct tp_hw_backend *be, struct fake_kms *fk) {
	fk->busy = false;
	struct tam_kms_flip_event ev = {
		.crtc_id = 108, .user_data = fk->last_flip_user_data,
	};
	tp_kms_backend_handle_flip(be, &ev);
}

static bool draw(struct tp_hw_output *o, struct tp_hw_buffer *buf) {
	struct tp_hw_output_state frame;
	tp_hw_output_state_init(&frame);
	tp_hw_output_state_set_buffer(&frame, buf);
	bool ok = tp_hw_output_commit_state(o, &frame);
	tp_hw_output_state_finish(&frame);
	return ok;
}

struct redraw {
	struct tp_listener frame;
	struct tp_hw_output *output;
	struct tp_hw_buffer *buf;
	int frames;
	bool animate;
};

static void on_redraw(struct tp_listener *l, void *data) {
	(void)data;
	struct redraw *r = tp_container_of(l, r, frame);
	r->frames++;
	if (r->animate)
		assert(draw(r->output, r->buf));
}

static void test_busy_pointer(void) {
	tam_loop_t *loop = tam_loop_new();
	assert(loop != NULL);
	struct fake_kms fk = {
		.kernel_crtc = {108, 114, 120}, .is_master = true,
		.next_blob = 500, .next_fb = 100, .pointer_planes = true,
	};
	struct tp_hw_backend *be =
		tp_kms_backend_create_with_ops(loop, NULL, NULL, -1, &fake_ops, &fk);
	assert(be != NULL);
	struct test_harness h = {0};
	h.new_output.notify = on_new_output;
	tp_signal_add(&be->events.new_output, &h.new_output);
	assert(tp_hw_backend_start(be) && h.out_count >= 1);
	struct tp_hw_output *o = h.outs[0];
	const uint32_t plane = 168;

	struct tp_hw_buffer *screen = fake_buf_create(1920, 1080);
	struct tp_hw_output_state on;
	tp_hw_output_state_init(&on);
	tp_hw_output_state_set_enabled(&on, true);
	tp_hw_output_state_set_mode(&on, tp_hw_output_preferred_mode(o));
	tp_hw_output_state_set_buffer(&on, screen);
	assert(tp_hw_output_commit_state(o, &on));
	tp_hw_output_state_finish(&on);
	tam_loop_iterate(loop, 0);
	fk.waited = 0;

	struct redraw r = {.output = o, .buf = screen};
	r.frame.notify = on_redraw;
	tp_signal_add(&o->events.frame, &r.frame);
	struct tp_hw_buffer *arrow = fake_buf_create(64, 64);
	struct tp_hw_buffer *hand = fake_buf_create(64, 64);

	/* A mouse faster than the display: one update goes out, the rest are
	 * remembered, and the newest follows. Nothing waits or is refused. */
	int commits = fk.commit_calls;
	assert(o->impl->set_cursor(o, arrow, 3, 1));
	for (int x = 1; x <= 50; x++)
		assert(o->impl->move_cursor(o, x, 100));
	assert(fk.commit_calls == commits + 1);
	report(be, &fk);
	assert(fk.commit_calls == commits + 2);
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_CX, 47));
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_CY, 99));
	report(be, &fk);
	assert(fk.commit_calls == commits + 2 && r.frames == 0);

	/* A frame that comes during a pointer update queues, then takes the
	 * newest pointer with it. */
	assert(o->impl->move_cursor(o, 210, 100));
	assert(draw(o, screen));
	assert(o->impl->move_cursor(o, 220, 100));
	assert(fk.commit_calls == commits + 3);
	report(be, &fk);
	assert(fk.commit_calls == commits + 4 && r.frames == 0);
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_CX, 217));

	/* An animation keeps its full rate while the pointer moves: every
	 * report brings the next frame, with the pointer in it. */
	r.animate = true;
	for (int i = 1; i <= 10; i++) {
		assert(o->impl->move_cursor(o, 300 + i, 100));
		assert(o->impl->move_cursor(o, 400 + i, 100));
		report(be, &fk);
		assert(r.frames == i && fk.commit_calls == commits + 4 + i);
		assert(req_has(&fk.last_commit_req, plane, P_PLANE_CX,
			(uint64_t)(397 + i)));
	}
	r.animate = false;

	/* A new image during a frame goes out alone when nothing is drawn. */
	assert(o->impl->set_cursor(o, hand, 5, 5));
	assert(o->impl->move_cursor(o, 305, 105));
	report(be, &fk);
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_CX, 300));
	report(be, &fk);

	/* A modeset turns the plane off, so the pointer is sent again. */
	commits = fk.commit_calls;
	tp_hw_output_state_init(&on);
	tp_hw_output_state_set_enabled(&on, true);
	tp_hw_output_state_set_mode(&on, tp_hw_output_preferred_mode(o));
	tp_hw_output_state_set_buffer(&on, screen);
	assert(o->impl->move_cursor(o, 306, 105));
	assert(o->impl->commit(o, &on));
	tp_hw_output_state_finish(&on);
	assert(fk.commit_calls == commits + 3);
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_CX, 301));
	assert(fk.waited == 1);
	report(be, &fk);

	/* A refused remembered update makes the next move fail, so the caller
	 * draws the pointer itself; the old image still comes off. */
	assert(o->impl->move_cursor(o, 310, 105));
	assert(o->impl->move_cursor(o, 320, 105));
	fk.refuse_pointer = true;
	report(be, &fk);
	assert(!o->impl->move_cursor(o, 330, 105));
	fk.refuse_pointer = false;
	assert(o->impl->set_cursor(o, NULL, 0, 0));
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_FB, 0));
	report(be, &fk);

	/* A removal during an update is not lost: no second pointer stays. */
	assert(o->impl->set_cursor(o, arrow, 3, 1));
	assert(o->impl->set_cursor(o, NULL, 0, 0));
	assert(!req_has(&fk.last_commit_req, plane, P_PLANE_FB, 0));
	report(be, &fk);
	assert(req_has(&fk.last_commit_req, plane, P_PLANE_FB, 0));
	report(be, &fk);
	assert(!o->impl->move_cursor(o, 1, 1));

	/* The compositor never waited, and never asked too early. */
	assert(fk.waited == 1 && fk.refused == 0);

	tp_list_remove(&r.frame.link);
	tp_list_remove(&h.new_output.link);
	tp_hw_backend_destroy(be);
	tp_hw_buffer_drop(arrow);
	tp_hw_buffer_drop(hand);
	tp_hw_buffer_drop(screen);
	tam_loop_free(loop);
}

static void test_lend_reclaim(void) {
	tam_loop_t *loop = tam_loop_new();
	assert(loop != NULL);
	int p1[2], p2[2], p3[2];
	assert(pipe(p1) == 0 && pipe(p2) == 0 && pipe(p3) == 0);
	struct fake_kms fk = {
		.kernel_crtc = {108, 114, 120},
		.third_connected = true,
		.is_master = true,
		.next_blob = 500,
		.next_fb = 100,
	};
	struct tp_hw_backend *be =
		tp_kms_backend_create_with_ops(loop, NULL, NULL, p1[0], &fake_ops, &fk);
	assert(be != NULL);
	struct test_harness h = {0};
	h.new_output.notify = on_new_output;
	tp_signal_add(&be->events.new_output, &h.new_output);
	assert(tp_hw_backend_start(be) && h.out_count == 3);

	struct tp_hw_buffer *bufs[3];
	uint16_t ramp[256];
	for (size_t i = 0; i < 256; ++i)
		ramp[i] = (uint16_t)(i * 257u);
	struct tp_color_transform *tr =
		tp_color_transform_new(256, ramp, ramp, ramp);
	assert(tr != NULL);
	for (size_t i = 0; i < 3; ++i) {
		bufs[i] = fake_buf_create(1920, 1080);
		struct tp_hw_output_state st;
		tp_hw_output_state_init(&st);
		tp_hw_output_state_set_enabled(&st, true);
		tp_hw_output_state_set_mode(&st, tp_hw_output_preferred_mode(h.outs[i]));
		tp_hw_output_state_set_buffer(&st, bufs[i]);
		if (i == 0)
			assert(tp_backend_set_pending_gamma(h.outs[i], tr));
		assert(tp_hw_output_commit_state(h.outs[i], &st));
		tp_hw_output_state_finish(&st);
	}
	tam_loop_iterate(loop, 0);

	/* Lending while active must fail; after pause it succeeds. */
	assert(!tp_kms_backend_lend(be));
	tp_kms_backend_set_active(be, false);
	assert(tp_kms_backend_lend(be));
	assert(!tp_kms_backend_lend(be)); /* already lent */

	/* Reclaim recreates mode, gamma and front buffers on the new fd. */
	int imports0 = fk.fb_imports, gamma0 = fk.gamma_blobs_created;
	assert(tp_kms_backend_reclaim(be, p2[0]));
	assert(fk.fb_imports == imports0 + 3);
	assert(fk.gamma_blobs_created == gamma0 + 1);
	assert(h.destroy_count == 0);
	tp_kms_backend_set_active(be, true);
	tam_loop_iterate(loop, 0);

	/* Output that cannot be restored on reclaim is destroyed and re-announced. */
	tp_kms_backend_set_active(be, false);
	assert(tp_kms_backend_lend(be));
	fk.fail_next_mode_blobs = 1;
	size_t before_outs = h.out_count;
	assert(tp_kms_backend_reclaim(be, p3[0]));
	assert(h.destroy_count == 1);
	tp_kms_backend_set_active(be, true);
	tam_loop_iterate(loop, 0);
	assert(h.out_count == before_outs + 1);

	for (size_t i = 0; i < 3; ++i)
		tp_hw_buffer_drop(bufs[i]);
	tp_color_transform_unref(tr);
	tp_list_remove(&h.new_output.link);
	tp_hw_backend_destroy(be);
	close(p1[0]); close(p1[1]);
	close(p2[1]);
	close(p3[0]); close(p3[1]);
	tam_loop_free(loop);
}

int main(void) {
	tam_log_set_level(TAM_LOG_ERROR);
	test_busy_pointer();
	test_lend_reclaim();
	tam_loop_t *dispatch = tam_loop_new();
	assert(dispatch != NULL);

	struct fake_kms fk = {
		.kernel_crtc = {108, 114, 120},
		.third_connected = true,
		.is_master = true,
		.next_blob = 500,
		.next_fb = 100,
	};
	struct tp_hw_backend *be =
		tp_kms_backend_create_with_ops(dispatch, NULL, NULL, -1, &fake_ops, &fk);
	assert(be != NULL && tp_backend_is_tam(be));
	assert(be->buffer_caps == TP_HW_BUFFER_CAP_DMABUF);

	struct test_harness h = {0};
	h.new_output.notify = on_new_output;
	tp_signal_add(&be->events.new_output, &h.new_output);

	assert(tp_hw_backend_start(be));
	assert(h.out_count == 3);
	assert(strcmp(h.outs[0]->name, "HDMI-A-1") == 0);
	assert(strcmp(h.outs[1]->name, "DP-1") == 0);
	assert(strcmp(h.outs[2]->name, "DP-2") == 0);
	assert(tp_hw_output_get_gamma_size(h.outs[0]) == 256);
	assert(h.outs[0]->impl->set_cursor(h.outs[0], NULL, 0, 0) == false);

	/* Reject unsupported state bits (tearing, adaptive sync, timelines). */
	struct tp_hw_output_state bad;
	tp_hw_output_state_init(&bad);
	bad.tearing_page_flip = true;
	assert(!tp_hw_output_test_state(h.outs[0], &bad));
	tp_hw_output_state_finish(&bad);

	tp_hw_output_state_init(&bad);
	tp_hw_output_state_set_adaptive_sync_enabled(&bad, true);
	assert(!tp_hw_output_test_state(h.outs[0], &bad));
	tp_hw_output_state_finish(&bad);

	/* Enable all 3 outputs in one multi-output commit + gamma LUT on output 0. */
	uint16_t ramp[256];
	for (size_t i = 0; i < 256; ++i)
		ramp[i] = (uint16_t)(i * 257u);
	struct tp_color_transform *tr =
		tp_color_transform_new(256, ramp, ramp, ramp);
	assert(tr != NULL);

	struct tp_hw_backend_output_state batch[3];
	struct tp_hw_buffer *bufs[3];
	for (size_t i = 0; i < 3; ++i) {
		batch[i].output = h.outs[i];
		tp_hw_output_state_init(&batch[i].base);
		tp_hw_output_state_set_enabled(&batch[i].base, true);
		tp_hw_output_state_set_mode(&batch[i].base, tp_hw_output_preferred_mode(h.outs[i]));
		bufs[i] = fake_buf_create(1920, 1080);
		tp_hw_output_state_set_buffer(&batch[i].base, bufs[i]);
	}
	assert(tp_backend_set_pending_gamma(h.outs[0], tr));
	assert(tp_hw_backend_commit(be, batch, 3));
	tp_backend_clear_pending_gamma(h.outs[0]);
	assert(fk.commit_calls == 1);
	assert(fk.gamma_blobs_created == 1);
	assert(fk.last_commit_req.allow_modeset == true);
	/* Modeset must be synchronous (no NONBLOCK|PAGE_FLIP_EVENT with disabled CRTCs). */
	assert(fk.last_commit_flags == TAM_KMS_APPLY_ALLOW_MODESET);
	assert(req_has(&fk.last_commit_req, 128, P_CONN_CRTC, 108));
	assert(req_has(&fk.last_commit_req, 139, P_CONN_CRTC, 114));
	assert(req_has(&fk.last_commit_req, 148, P_CONN_CRTC, 120));

	/* Synchronous modeset schedules idle present+frame so frame_pending clears. */
	tam_loop_iterate(dispatch, 0);
	assert(h.present_count == 3 && h.last_presented == true);
	assert(h.frame_count == 3);

	/* Backend-optional-only commit (SCALE) must NOT issue any DRM commit,
	 * but must still answer with a frame (B16): the output layer marks the
	 * output frame-pending after every commit and draws nothing until the
	 * frame arrives. No present: nothing new reached the screen. */
	int commits_before_scale = fk.commit_calls;
	int frames_before_scale = h.frame_count;
	int presents_before_scale = h.present_count;
	struct tp_hw_output_state scale_st;
	tp_hw_output_state_init(&scale_st);
	tp_hw_output_state_set_scale(&scale_st, 1.25f);
	assert(tp_hw_output_commit_state(h.outs[0], &scale_st));
	tp_hw_output_state_finish(&scale_st);
	assert(fk.commit_calls == commits_before_scale);
	assert(h.outs[0]->frame_pending);
	tam_loop_iterate(dispatch, 0);
	assert(!h.outs[0]->frame_pending);
	assert(h.frame_count == frames_before_scale + 1);
	assert(h.present_count == presents_before_scale);

	/* B16 reproducer: a request for the mode the output already has. The
	 * output layer drops the unchanged mode, so the backend sees an empty
	 * commit. Before the fix it returned true and never sent a frame, and
	 * the output froze (DP-2 after resume, 2026-12-07). */
	int commits_before_same = fk.commit_calls;
	int frames_before_same = h.frame_count;
	struct tp_hw_output_state same_st;
	tp_hw_output_state_init(&same_st);
	tp_hw_output_state_set_mode(&same_st, h.outs[1]->current_mode);
	assert(tp_hw_output_commit_state(h.outs[1], &same_st));
	tp_hw_output_state_finish(&same_st);
	assert(fk.commit_calls == commits_before_same);
	assert(h.outs[1]->frame_pending);
	tam_loop_iterate(dispatch, 0);
	assert(!h.outs[1]->frame_pending);
	assert(h.frame_count == frames_before_same + 1);
	assert(h.present_count == presents_before_scale);

	/* Non-modeset per-output pageflip uses NONBLOCK|PAGE_FLIP_EVENT and delivers present+frame. */
	int frames_before_flip = h.frame_count;
	int presents_before_flip = h.present_count;
	struct tp_hw_output_state flip_st;
	tp_hw_output_state_init(&flip_st);
	tp_hw_output_state_set_buffer(&flip_st, bufs[0]);
	assert(tp_hw_output_commit_state(h.outs[0], &flip_st));
	tp_hw_output_state_finish(&flip_st);
	assert(fk.last_commit_req.allow_modeset == false);
	assert(fk.last_commit_flags ==
		(TAM_KMS_APPLY_NONBLOCK | TAM_KMS_APPLY_PAGE_FLIP_EVENT));

	struct tam_kms_flip_event ev = {
		.crtc_id = 108, .sequence = 10,
		.tv_sec = 100, .tv_usec = 500000,
		.user_data = fk.last_flip_user_data,
	};
	/* A no-op commit while that flip is in flight leaves the frame to the
	 * flip event: exactly one frame, not two. */
	struct tp_hw_output_state noop_st;
	tp_hw_output_state_init(&noop_st);
	tp_hw_output_state_set_scale(&noop_st, 1.0f);
	assert(tp_hw_output_commit_state(h.outs[0], &noop_st));
	tp_hw_output_state_finish(&noop_st);
	tam_loop_iterate(dispatch, 0);
	assert(h.frame_count == frames_before_flip);
	tp_kms_backend_handle_flip(be, &ev);
	assert(h.present_count == presents_before_flip + 1 &&
		h.last_presented == true);
	assert(h.frame_count == frames_before_flip + 1);
	tam_loop_iterate(dispatch, 0);
	assert(h.frame_count == frames_before_flip + 1);

	/* B17: a modeset of another output supersedes a flip in flight. The
	 * kernel still delivers that flip's event afterwards. It must not be
	 * taken for the output's next flip: no second frame (whose page flip
	 * would fail EBUSY) and no buffer freed early. */
	struct tp_hw_output_state f1_st;
	tp_hw_output_state_init(&f1_st);
	tp_hw_output_state_set_buffer(&f1_st, bufs[0]);
	assert(tp_hw_output_commit_state(h.outs[0], &f1_st));
	tp_hw_output_state_finish(&f1_st);
	struct tam_kms_flip_event stale = {
		.crtc_id = 108, .sequence = 11,
		.tv_sec = 101, .tv_usec = 0,
		.user_data = fk.last_flip_user_data,
	};
	int presents_before_b17 = h.present_count;
	int frames_before_b17 = h.frame_count;
	struct tp_hw_output_state b17_off;
	tp_hw_output_state_init(&b17_off);
	tp_hw_output_state_set_enabled(&b17_off, false);
	assert(tp_hw_output_commit_state(h.outs[2], &b17_off));
	tp_hw_output_state_finish(&b17_off);
	/* The superseded flip's content is what the modeset scans out. */
	assert(h.present_count == presents_before_b17 + 1);
	tam_loop_iterate(dispatch, 0);
	assert(h.frame_count == frames_before_b17 + 2); /* outs[0], outs[1] */
	struct tp_hw_output_state f2_st;
	tp_hw_output_state_init(&f2_st);
	tp_hw_output_state_set_buffer(&f2_st, bufs[0]);
	assert(tp_hw_output_commit_state(h.outs[0], &f2_st));
	tp_hw_output_state_finish(&f2_st);
	assert(fk.last_flip_user_data != stale.user_data);
	struct tam_kms_flip_event fresh = {
		.crtc_id = 108, .sequence = 12,
		.tv_sec = 101, .tv_usec = 16000,
		.user_data = fk.last_flip_user_data,
	};
	int fb_destroys_before_stale = fk.fb_destroys;
	int frames_before_stale = h.frame_count;
	tp_kms_backend_handle_flip(be, &stale);
	tam_loop_iterate(dispatch, 0);
	assert(h.frame_count == frames_before_stale);
	assert(fk.fb_destroys == fb_destroys_before_stale);
	assert(h.outs[0]->frame_pending);
	tp_kms_backend_handle_flip(be, &fresh);
	assert(h.frame_count == frames_before_stale + 1);
	assert(!h.outs[0]->frame_pending);
	/* E2: each flip commits once (no TEST_ONLY first), and a buffer's
	 * framebuffer is imported once and reused on later flips. */
	{
		struct tp_hw_buffer *flip_b = fake_buf_create(1920, 1080);
		int imports0 = fk.fb_imports, tests0 = fk.test_calls;
		int commits0 = fk.commit_calls;
		struct tp_hw_buffer *seq[3] = {flip_b, bufs[0], flip_b};
		for (size_t i = 0; i < 3; ++i) {
			struct tp_hw_output_state fs;
			tp_hw_output_state_init(&fs);
			tp_hw_output_state_set_buffer(&fs, seq[i]);
			assert(tp_hw_output_commit_state(h.outs[0], &fs));
			tp_hw_output_state_finish(&fs);
			struct tam_kms_flip_event ev = {
				.crtc_id = 108, .sequence = 20 + (uint32_t)i,
				.tv_sec = 102, .user_data = fk.last_flip_user_data,
			};
			tp_kms_backend_handle_flip(be, &ev);
			tam_loop_iterate(dispatch, 0);
		}
		assert(fk.fb_imports == imports0 + 1); /* bufs[0] already cached */
		assert(fk.test_calls == tests0);
		assert(fk.commit_calls == commits0 + 3);
		/* flip_b is on screen: dropping our reference keeps its FB. */
		int destroys0 = fk.fb_destroys;
		tp_hw_buffer_drop(flip_b);
		assert(fk.fb_destroys == destroys0);
	}
	/* Turn outs[2] back on for the tests below. */
	struct tp_hw_output_state b17_on;
	tp_hw_output_state_init(&b17_on);
	tp_hw_output_state_set_enabled(&b17_on, true);
	tp_hw_output_state_set_mode(&b17_on, tp_hw_output_preferred_mode(h.outs[2]));
	tp_hw_output_state_set_buffer(&b17_on, bufs[2]);
	assert(tp_hw_output_commit_state(h.outs[2], &b17_on));
	tp_hw_output_state_finish(&b17_on);
	tam_loop_iterate(dispatch, 0);

	/* R5 + R6 + R8: Pause -> ZERO commits, outputs survive; queue hotplug while paused. */
	int commits_before_pause = fk.commit_calls;
	tp_kms_backend_set_active(be, false);
	assert(fk.commit_calls == commits_before_pause); /* R5: zero commits on pause */
	assert(!tp_hw_backend_test(be, batch, 3)); /* R5: refuses commits while paused */

	/* Hotplug arrives while paused (DP-2 disconnects) -> queued (R8). */
	fk.third_connected = false;
	tp_kms_backend_handle_hotplug(be);
	/* Snapshot was NOT re-read while paused! */
	int reads_before_resume = fk.snapshot_reads;

	/* Simulate kernel routing on resume (R1 + R3 + R6 + R8). */
	fk.third_connected = true; /* Keep DP-2 connected for resume restore check first. */
	fk.kernel_crtc[0] = 108;
	fk.kernel_crtc[1] = 114;
	fk.kernel_crtc[2] = 120;
	int frames_before_resume = h.frame_count;
	tp_kms_backend_set_active(be, true);
	tam_loop_iterate(dispatch, 0); /* Event-loop idle runs resume restore. */
	assert(fk.snapshot_reads > reads_before_resume); /* R1 fresh read */
	assert(fk.commit_calls == commits_before_pause + 1); /* R6 single R2 restore commit */
	assert(h.frame_count == frames_before_resume + 3); /* R6 sends frame events */

	/* R4 fallback ladder: inject 1 TEST_ONLY failure -> retries with IGNORE_HISTORY and succeeds. */
	fk.fail_errno = EINVAL;
	fk.fail_next_tests = 1;
	assert(tp_hw_backend_test(be, batch, 3));

	/* B42: retry without input, hotplug, or an unrelated frame event. */
	tp_kms_backend_set_active(be, false);
	fk.is_master = false;
	int commits_before_nomaster = fk.commit_calls;
	tp_kms_backend_set_active(be, true);
	tam_loop_iterate(dispatch, 0);
	assert(h.destroy_count == 0); /* Outputs survived! */
	assert(fk.commit_calls == commits_before_nomaster);
	fk.is_master = true;
	for (int i = 0; i < 5 && fk.commit_calls == commits_before_nomaster; ++i)
		assert(tam_loop_iterate(dispatch, 250) == 0);
	assert(h.destroy_count == 0);
	assert(fk.commit_calls == commits_before_nomaster + 1);

	/* B42: resume takes master itself when the kernel has not
	 * re-granted it, completing in the same attempt. */
	tp_kms_backend_set_active(be, false);
	fk.is_master = false;
	fk.set_master_grants = true;
	int commits_before_setmaster = fk.commit_calls;
	tp_kms_backend_set_active(be, true);
	tam_loop_iterate(dispatch, 0);
	assert(h.destroy_count == 0);
	assert(fk.set_master_calls >= 1);
	assert(fk.is_master);
	assert(fk.commit_calls == commits_before_setmaster + 1);

	/* DPMS off (enabled=false) on output 2. */
	struct tp_hw_output_state off;
	tp_hw_output_state_init(&off);
	tp_hw_output_state_set_enabled(&off, false);
	assert(tp_hw_output_commit_state(h.outs[2], &off));
	assert(req_has(&fk.last_commit_req, 148, P_CONN_CRTC, 0));
	assert(req_has(&fk.last_commit_req, 120, P_CRTC_ACTIVE, 0));
	tp_hw_output_state_finish(&off);

	/* Hotplug disconnect must emit tp_hw_output.events.destroy (no UAF). */
	fk.third_connected = false;
	tp_kms_backend_handle_hotplug(be);
	assert(h.destroy_count == 1);

	for (size_t i = 0; i < 3; ++i) {
		tp_hw_output_state_finish(&batch[i].base);
		tp_hw_buffer_drop(bufs[i]);
	}
	tp_color_transform_unref(tr);
	tp_list_remove(&h.new_output.link);
	tp_hw_backend_destroy(be);
	assert(h.destroy_count == 3);
	/* Every cached framebuffer is removed with its buffer or backend. */
	assert(fk.fb_destroys == fk.fb_imports);
	tam_loop_free(dispatch);
	printf("test_kms_backend: all assertions passed\n");
	return 0;
}
