/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pointer cursor ownership (P6 0.7.18): TAM_PANE_CURSOR=tam; wlr retired.
 * Per-output software-cursor compositing owned here (P6 0.7.49),
 * replacing wlr_output_cursor: image, scaled position, hotspot, and
 * visibility are tracked per output; move/image changes damage the old
 * and new boxes through the output damage signal, and the scene paint
 * path blits the cursor topmost via tp_cursor_add_to_render_pass. */
#include "tam-pane/renderer.h"
#include "tam-pane/cursor.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif
#include "tam-pane/output_layout.h"
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_pointer.h>
#endif

/* Fixed bounds (R2 finding 1): pointer devices are capped below the 64
 * input devices, and outputs by the CRTCs one GPU drives (at most 6-8
 * today). Past a bound the device or output gets no software cursor and
 * an error is logged. */
#define TP_CURSOR_MAX_DEVICES 32
#define TP_CURSOR_MAX_OUTPUTS 16

struct tp_cursor_device {
	struct tp_cursor *cursor;
	struct tp_hw_input_device *device;
	struct tp_hw_output *mapped_output;
	struct tp_listener motion;
	struct tp_listener motion_absolute;
	struct tp_listener button;
	struct tp_listener axis;
	struct tp_listener frame;
	struct tp_listener destroy;
	bool active;
};

/* One output's cursor presentation. x/y are scaled (= logical output
 * coords times output scale, wlroots wlr_output_cursor convention);
 * width/height and hotspot are buffer pixels in that scaled space. */
struct tp_cursor_output {
	struct tp_cursor *cursor;
	struct tp_hw_output *output;
	struct tp_listener destroy;
	struct tp_listener commit;
	bool active;
	bool image_applied;
	bool hw_cursor; /* presented on output->impl->set_cursor / move_cursor */
	bool surface_entered; /* st->surface has had wl_surface.enter here */
	bool visible;
	bool tex_owned;
	struct tp_hw_buffer *applied_buf;
	struct tp_hw_texture *texture;
	/* Renderer that handed us `texture`, recorded by the holder.
	 * After a GPU reset the old renderer frees its texture
	 * wrappers, so staleness must be judged from this pointer,
	 * never by dereferencing the (possibly freed) texture. */
	struct tp_hw_renderer *texture_renderer;
	double x, y;
	int32_t width, height;
	int32_t applied_hx, applied_hy;
};

struct tp_cursor_state {
	struct tp_cursor *cursor;
	const struct tp_cursor_ops *ops;
	void *ops_ctx;
	tp_cursor_damage_fn damage;
	struct tp_output_layout *layout;
	struct tp_listener layout_add;
	struct tp_listener layout_change;
	struct tp_listener layout_destroy;
	struct tp_cursor_device devices[TP_CURSOR_MAX_DEVICES];
	struct tp_cursor_output outputs[TP_CURSOR_MAX_OUTPUTS];
	struct tp_hw_buffer *buffer;
	struct tp_hw_surface *surface;
	struct tp_listener surface_commit;
	struct tp_listener surface_destroy;
	int32_t hotspot_x, hotspot_y;
	float buffer_scale;
	int client_width, client_height;
	struct tp_frect client_source;
	enum tp_hw_output_transform client_transform;
};

static void present_on_outputs(struct tp_cursor *cur, bool force_image);
static void tam_resync_outputs(struct tp_cursor *cur);

static void prod_layout_closest_point(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly) {
	(void)ctx;
	tp_output_layout_closest_point(layout, reference, lx, ly, dest_lx, dest_ly);
}

static bool prod_layout_contains_point(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, int lx, int ly) {
	(void)ctx;
	return tp_output_layout_contains_point(layout, reference, lx, ly);
}

static void prod_layout_output_coords(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, double *lx, double *ly) {
	(void)ctx;
	tp_output_layout_output_coords(layout, reference, lx, ly);
}

static void prod_layout_get_box(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, struct tp_rect *dest_box) {
	(void)ctx;
	tp_output_layout_get_box(layout, reference, dest_box);
}

static struct tp_hw_texture *prod_texture_from_buffer(void *ctx,
	struct tp_hw_output *output, struct tp_hw_buffer *buffer, bool *out_owned) {
	(void)ctx;
	if (out_owned)
		*out_owned = true;
	if (!output || !output->renderer || !buffer)
		return NULL;
#ifndef TP_NATIVE_PRODUCTION
	struct wlr_client_buffer *client = wlr_client_buffer_get(buffer);
	if (client && client->texture) {
		if (out_owned)
			*out_owned = false;
		return client->texture;
	}
#endif
	return tp_hw_texture_from_buffer(output->renderer, buffer);
}

static void prod_texture_destroy(void *ctx, struct tp_hw_texture *texture) {
	(void)ctx;
	tp_hw_texture_destroy(texture);
}

static bool prod_add_texture_to_pass(void *ctx,
	struct tp_egl_render_pass *pass, struct tp_hw_output *output,
	struct tp_hw_texture *texture, const struct tp_rect *dst_box,
	const struct tp_region *clip) {
	(void)ctx;
	if (!pass || !output || !texture || !dst_box)
		return false;
	tp_egl_add_texture(pass, &(struct tp_hw_render_texture_options){
		.texture = texture,
		.dst_box = {.x = dst_box->x, .y = dst_box->y,
			.width = dst_box->w, .height = dst_box->h},
		.transform = output->transform,
	}, clip);
	return true;
}

static const struct tp_cursor_ops tp_cursor_prod_ops = {
	.layout_closest_point = prod_layout_closest_point,
	.layout_contains_point = prod_layout_contains_point,
	.layout_output_coords = prod_layout_output_coords,
	.layout_get_box = prod_layout_get_box,
	.texture_from_buffer = prod_texture_from_buffer,
	.texture_destroy = prod_texture_destroy,
	.add_texture_to_pass = prod_add_texture_to_pass,
};

bool tp_cursor_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_CURSOR");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_CURSOR=wlr was retired in P6 0.7.18; "
			"tam-pane owns the pointer cursor");
		return false;
	}
	tam_log_error("unknown TAM_PANE_CURSOR='%s' (expected 'tam')",
		choice);
	return false;
}

static void signal_init_all(struct tp_cursor *cur) {
	tp_signal_init(&cur->events.motion);
	tp_signal_init(&cur->events.motion_absolute);
	tp_signal_init(&cur->events.button);
	tp_signal_init(&cur->events.axis);
	tp_signal_init(&cur->events.frame);
}

/* B28: a client cursor surface enters the outputs showing it and leaves
 * the rest, as in wlroots' wlr_cursor, and receives preferred/fractional scale. */
#ifndef TP_NATIVE_PRODUCTION
static void update_surface_preferred_scale(struct tp_cursor_state *st) {
	if (!st->surface)
		return;
	float max_scale = 1.0f;
	bool any = false;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active || !o->surface_entered || !o->output)
			continue;
		if (!any || o->output->scale > max_scale)
			max_scale = o->output->scale;
		any = true;
	}
	if (any && max_scale > 0.0f) {
		wlr_fractional_scale_v1_notify_scale(st->surface, max_scale);
		wlr_surface_set_preferred_buffer_scale(st->surface,
			(int32_t)ceilf(max_scale));
	}
}

static void sync_surface_output(struct tp_cursor_state *st,
	struct tp_cursor_output *o) {
	bool shown = st->surface && o->image_applied && o->visible;
	if (shown == o->surface_entered)
		return;
	o->surface_entered = shown;
	if (!st->surface)
		return;
	if (shown)
		wlr_surface_send_enter(st->surface, o->output);
	else
		wlr_surface_send_leave(st->surface, o->output);
	update_surface_preferred_scale(st);
}

static void leave_surface_outputs(struct tp_cursor_state *st) {
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (o->active && o->surface_entered && st->surface)
			wlr_surface_send_leave(st->surface, o->output);
		o->surface_entered = false;
	}
}
#endif

static void clear_surface_listeners(struct tp_cursor_state *st) {
	if (st->surface_commit.notify) {
		tp_list_remove(&st->surface_commit.link);
		st->surface_commit.notify = NULL;
	}
	if (st->surface_destroy.notify) {
		tp_list_remove(&st->surface_destroy.link);
		st->surface_destroy.notify = NULL;
	}
	st->surface = NULL;
}

static void drop_buffer(struct tp_cursor_state *st) {
	if (st->buffer) {
		tp_hw_buffer_unlock(st->buffer);
		st->buffer = NULL;
	}
}

static void output_box_of(const struct tp_cursor_output *o,
	struct tp_rect *box) {
	box->x = (int)o->x - o->applied_hx;
	box->y = (int)o->y - o->applied_hy;
	box->w = o->width;
	box->h = o->height;
}

/* Damage the whole applied cursor box and schedule a frame, as
 * wlroots' output_cursor_damage_whole did for software cursors. */
static void damage_whole(struct tp_cursor_state *st,
	struct tp_cursor_output *o) {
	if (!o->active || !o->image_applied || !o->output)
		return;
	struct tp_rect box;
	output_box_of(o, &box);
	if (box.w <= 0 || box.h <= 0)
		return;
	if (st->damage) {
		st->damage(o->output, &box);
	} else if (st->ops->damage_output) {
		st->ops->damage_output(st->ops_ctx, o->output, &box);
		st->ops->schedule_output_frame(st->ops_ctx, o->output);
	}
}

/* Release the cached texture. A texture from a previous renderer
 * (GPU reset recreates it) must not be destroyed: its renderer is
 * gone, so the pointer is dropped, as wlroots did on renderer destroy. */
static void release_texture(struct tp_cursor_state *st,
	struct tp_cursor_output *o) {
	if (o->texture && o->tex_owned &&
		(!o->output || !o->output->renderer ||
			o->texture_renderer == o->output->renderer))
		st->ops->texture_destroy(st->ops_ctx, o->texture);
	o->texture = NULL;
	o->texture_renderer = NULL;
	o->tex_owned = false;
}

static void clear_hw_cursor(struct tp_cursor_output *o) {
	if (o->hw_cursor && o->output && o->output->impl &&
			o->output->impl->set_cursor) {
		o->output->impl->set_cursor(o->output, NULL, 0, 0);
	}
	o->hw_cursor = false;
}

static void clear_output_cursor_image(struct tp_cursor_state *st,
	struct tp_cursor_output *o) {
	clear_hw_cursor(o);
	release_texture(st, o);
	o->image_applied = false;
	o->applied_buf = NULL;
	o->width = 0;
	o->height = 0;
	o->applied_hx = 0;
	o->applied_hy = 0;
}

static void hide_output_cursors(struct tp_cursor *cur) {
	struct tp_cursor_state *st = cur->state;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active || !o->image_applied)
			continue;
		if (!o->hw_cursor)
			damage_whole(st, o);
		clear_output_cursor_image(st, o);
#ifndef TP_NATIVE_PRODUCTION
		sync_surface_output(st, o);
#endif
	}
}

static void present_on_outputs(struct tp_cursor *cur, bool force_image) {
	struct tp_cursor_state *st = cur->state;
	if (!st->layout)
		return;
	struct tp_hw_buffer *buf = st->buffer;
#ifndef TP_NATIVE_PRODUCTION
	if (st->surface && st->surface->buffer)
		buf = &st->surface->buffer->base;
#endif
	if (!buf) {
		hide_output_cursors(cur);
		return;
	}
	float bscale = st->buffer_scale > 0.0f ? st->buffer_scale : 1.0f;
	double logical_w = (double)buf->width / (double)bscale;
	double logical_h = (double)buf->height / (double)bscale;
	if (st->client_width > 0 && st->client_height > 0) {
		logical_w = st->client_width;
		logical_h = st->client_height;
	}
#ifndef TP_NATIVE_PRODUCTION
	if (st->surface && st->surface->current.width > 0 &&
			st->surface->current.height > 0) {
		logical_w = (double)st->surface->current.width;
		logical_h = (double)st->surface->current.height;
	}
#endif
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active || !o->output)
			continue;
		double ox = cur->x, oy = cur->y;
		st->ops->layout_output_coords(st->ops_ctx, st->layout,
			o->output, &ox, &oy);
		float oscale = o->output->scale > 0.0f ? o->output->scale : 1.0f;
		double nx = ox * (double)oscale, ny = oy * (double)oscale;
		int32_t pw = (int32_t)lround(logical_w * (double)oscale);
		int32_t ph = (int32_t)lround(logical_h * (double)oscale);
		if (pw < 1 && buf->width > 0)
			pw = 1;
		if (ph < 1 && buf->height > 0)
			ph = 1;
		int32_t hx = (int32_t)lround((double)st->hotspot_x * (double)oscale);
		int32_t hy = (int32_t)lround((double)st->hotspot_y * (double)oscale);

		int tw = 0, th = 0;
		tp_transformed_size(o->output->width, o->output->height,
			o->output->transform, &tw, &th);
		struct tp_rect out_box = {.w = tw, .h = th};
		struct tp_rect new_box = {
			.x = (int)nx - hx, .y = (int)ny - hy, .w = pw, .h = ph,
		};
		struct tp_rect hit;
		bool now_visible = tp_rect_intersection(&hit, &out_box, &new_box);
		if (!now_visible) {
			if (o->image_applied) {
				if (!o->hw_cursor)
					damage_whole(st, o);
				clear_output_cursor_image(st, o);
				o->visible = false;
#ifndef TP_NATIVE_PRODUCTION
				sync_surface_output(st, o);
#endif
			}
			continue;
		}
		bool hw_eligible = (st->ops == &tp_cursor_prod_ops) &&
			o->output->impl && o->output->impl->set_cursor &&
			o->output->impl->move_cursor &&
			o->output->software_cursor_locks == 0 &&
			o->output->transform == WL_OUTPUT_TRANSFORM_NORMAL &&
			!st->client_width && pw == buf->width && ph == buf->height;
		bool changed = force_image || !o->image_applied ||
			o->applied_buf != buf || o->width != pw || o->height != ph ||
			o->applied_hx != hx || o->applied_hy != hy ||
			(o->hw_cursor && !hw_eligible);
		if (changed) {
			bool was_sw = o->image_applied && !o->hw_cursor;
			if (was_sw)
				damage_whole(st, o);
			bool hw_ok = false;
			if (hw_eligible) {
				if (o->output->impl->set_cursor(o->output, buf, hx, hy) &&
						o->output->impl->move_cursor(o->output,
							(int)nx, (int)ny)) {
					hw_ok = true;
				} else {
					clear_hw_cursor(o);
				}
			} else {
				clear_hw_cursor(o);
			}
			o->hw_cursor = hw_ok;
			release_texture(st, o);
			if (!hw_ok) {
				o->texture = st->ops->texture_from_buffer(st->ops_ctx,
					o->output, buf, &o->tex_owned);
				o->texture_renderer = o->texture ? o->output->renderer : NULL;
			}
			o->x = nx;
			o->y = ny;
			o->width = pw;
			o->height = ph;
			o->applied_hx = hx;
			o->applied_hy = hy;
			o->applied_buf = buf;
			o->image_applied = true;
			o->visible = true;
			if (!hw_ok)
				damage_whole(st, o);
		} else if (o->x != nx || o->y != ny) {
			if (o->hw_cursor) {
				if (o->output->impl->move_cursor(o->output, (int)nx, (int)ny)) {
					o->x = nx;
					o->y = ny;
					o->visible = true;
				} else {
					/* Hardware move failed; fall back to software cursor. */
					clear_hw_cursor(o);
					o->x = nx;
					o->y = ny;
					o->visible = true;
					o->texture = st->ops->texture_from_buffer(st->ops_ctx,
						o->output, buf, &o->tex_owned);
					o->texture_renderer = o->texture ? o->output->renderer : NULL;
					damage_whole(st, o);
				}
			} else {
				damage_whole(st, o);
				o->x = nx;
				o->y = ny;
				o->visible = true;
				damage_whole(st, o);
			}
		}
#ifndef TP_NATIVE_PRODUCTION
		sync_surface_output(st, o);
#endif
	}
}

static void finish_output_slot(struct tp_cursor_output *o) {
	if (!o->active)
		return;
	if (o->destroy.notify) {
		tp_list_remove(&o->destroy.link);
		o->destroy.notify = NULL;
	}
	if (o->commit.notify) {
		tp_list_remove(&o->commit.link);
		o->commit.notify = NULL;
	}
	if (o->cursor && o->cursor->state) {
		struct tp_cursor_state *st = o->cursor->state;
		damage_whole(st, o);
		clear_output_cursor_image(st, o);
	}
	o->output = NULL;
	o->cursor = NULL;
	o->active = false;
	o->surface_entered = false;
	o->visible = false;
	o->x = 0;
	o->y = 0;
}

static void on_output_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_output *o = tp_container_of(l, o, destroy);
	finish_output_slot(o);
}

static void on_output_commit(struct tp_listener *l, void *data) {
	struct tp_cursor_output *o = tp_container_of(l, o, commit);
	struct tp_hw_output_event_commit *ev = data;
	if (!o->cursor || !ev || !ev->state)
		return;
	if (ev->state->committed &
			(TP_HW_OUTPUT_STATE_SCALE | TP_HW_OUTPUT_STATE_TRANSFORM)) {
		present_on_outputs(o->cursor, true);
	}
}

static struct tp_cursor_output *find_output_slot(struct tp_cursor_state *st,
	struct tp_hw_output *output) {
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		if (st->outputs[i].active && st->outputs[i].output == output)
			return &st->outputs[i];
	}
	return NULL;
}

static struct tp_cursor_output *alloc_output_slot(struct tp_cursor *cur,
	struct tp_hw_output *output) {
	struct tp_cursor_state *st = cur->state;
	struct tp_cursor_output *existing = find_output_slot(st, output);
	if (existing)
		return existing;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (o->active)
			continue;
		o->cursor = cur;
		o->output = output;
		o->active = true;
		o->visible = true; /* default position is at (0, 0) */
		o->destroy.notify = on_output_destroy;
		tp_signal_add(&output->events.destroy, &o->destroy);
		o->commit.notify = on_output_commit;
		tp_signal_add(&output->events.commit, &o->commit);
		return o;
	}
	tam_log_error("tam cursor: output cursor table full");
	return NULL;
}

static void tam_resync_outputs(struct tp_cursor *cur) {
	struct tp_cursor_state *st = cur->state;
	if (!st->layout)
		return;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active)
			continue;
		if (!tp_output_layout_get(st->layout, o->output))
			finish_output_slot(o);
	}
	struct tp_output_layout_output *lout;
	tp_list_for_each(lout, &st->layout->outputs, link)
		(void)alloc_output_slot(cur, lout->output);
	present_on_outputs(cur, true);
}

static void on_layout_add(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = tp_container_of(l, st, layout_add);
	tam_resync_outputs(st->cursor);
}

static void on_layout_change(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = tp_container_of(l, st, layout_change);
	tam_resync_outputs(st->cursor);
}

static void on_layout_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = tp_container_of(l, st, layout_destroy);
	struct tp_cursor *cur = st->cursor;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
		finish_output_slot(&st->outputs[i]);
	if (st->layout_add.notify) {
		tp_list_remove(&st->layout_add.link);
		st->layout_add.notify = NULL;
	}
	if (st->layout_change.notify) {
		tp_list_remove(&st->layout_change.link);
		st->layout_change.notify = NULL;
	}
	if (st->layout_destroy.notify) {
		tp_list_remove(&st->layout_destroy.link);
		st->layout_destroy.notify = NULL;
	}
	st->layout = NULL;
	(void)cur;
}

/* ---- Device signal bridging (tam path) ---- */

static void finish_device_slot(struct tp_cursor_device *d) {
	if (!d->active)
		return;
	struct tp_listener *ls[] = {
		&d->motion, &d->motion_absolute, &d->button, &d->axis, &d->frame,
		&d->destroy,
	};
	for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++) {
		if (ls[i]->notify) {
			tp_list_remove(&ls[i]->link);
			ls[i]->notify = NULL;
		}
	}
	d->device = NULL;
	d->mapped_output = NULL;
	d->cursor = NULL;
	d->active = false;
}

static void on_device_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_device *d = tp_container_of(l, d, destroy);
	finish_device_slot(d);
}

static void on_device_motion(struct tp_listener *l, void *data) {
	struct tp_cursor_device *d = tp_container_of(l, d, motion);
	tp_signal_emit_mutable(&d->cursor->events.motion, data);
}

static void on_device_motion_absolute(struct tp_listener *l, void *data) {
	struct tp_cursor_device *d = tp_container_of(l, d, motion_absolute);
	tp_signal_emit_mutable(&d->cursor->events.motion_absolute, data);
}

static void on_device_button(struct tp_listener *l, void *data) {
	struct tp_cursor_device *d = tp_container_of(l, d, button);
	tp_signal_emit_mutable(&d->cursor->events.button, data);
}

static void on_device_axis(struct tp_listener *l, void *data) {
	struct tp_cursor_device *d = tp_container_of(l, d, axis);
	tp_signal_emit_mutable(&d->cursor->events.axis, data);
}

static void on_device_frame(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_device *d = tp_container_of(l, d, frame);
	tp_signal_emit_mutable(&d->cursor->events.frame, NULL);
}

static struct tp_cursor_device *find_device_slot(struct tp_cursor_state *st,
	struct tp_hw_input_device *dev) {
	for (size_t i = 0; i < TP_CURSOR_MAX_DEVICES; i++) {
		if (st->devices[i].active && st->devices[i].device == dev)
			return &st->devices[i];
	}
	return NULL;
}

/* ---- Surface image ---- */

#ifndef TP_NATIVE_PRODUCTION
static void on_surface_commit(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = tp_container_of(l, st, surface_commit);
	drop_buffer(st);
	if (st->surface) {
		st->hotspot_x -= st->surface->current.dx;
		st->hotspot_y -= st->surface->current.dy;
		if (st->surface->buffer) {
			st->buffer_scale = st->surface->current.scale > 0 ?
				(float)st->surface->current.scale : 1.0f;
		}
	}
	present_on_outputs(st->cursor, true);
}
#endif

static void on_surface_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = tp_container_of(l, st, surface_destroy);
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
		st->outputs[i].surface_entered = false;
	clear_surface_listeners(st);
	drop_buffer(st);
	hide_output_cursors(st->cursor);
}

/* ---- Create / destroy ---- */

struct tp_cursor *tp_cursor_create_with_ops(const struct tp_cursor_ops *ops,
	void *ops_ctx) {
	if (!tp_cursor_env_valid(NULL))
		return NULL;
	if (ops && (!ops->layout_closest_point || !ops->layout_contains_point ||
		!ops->layout_output_coords || !ops->layout_get_box ||
		!ops->texture_from_buffer || !ops->texture_destroy ||
		!ops->add_texture_to_pass || !ops->damage_output ||
		!ops->schedule_output_frame))
		return NULL;
	if (!ops)
		ops = &tp_cursor_prod_ops;

	struct tp_cursor *cur = calloc(1, sizeof(*cur));
	if (!cur)
		return NULL;
	struct tp_cursor_state *st = calloc(1, sizeof(*st));
	if (!st) {
		free(cur);
		return NULL;
	}
	cur->state = st;
	st->cursor = cur;
	st->ops = ops;
	st->ops_ctx = ops_ctx;
	st->buffer_scale = 1.0f;
	signal_init_all(cur);
	tam_log_info("cursor: tam (layout-constrained, own output cursors)");
	return cur;
}

struct tp_cursor *tp_cursor_create(tp_cursor_damage_fn damage) {
	struct tp_cursor *cursor = tp_cursor_create_with_ops(NULL, NULL);
	if (cursor)
		cursor->state->damage = damage;
	return cursor;
}

void tp_cursor_destroy(struct tp_cursor *cur) {
	if (!cur)
		return;
	struct tp_cursor_state *st = cur->state;
	if (st) {
#ifndef TP_NATIVE_PRODUCTION
		leave_surface_outputs(st);
#endif
		clear_surface_listeners(st);
		drop_buffer(st);
		for (size_t i = 0; i < TP_CURSOR_MAX_DEVICES; i++)
			finish_device_slot(&st->devices[i]);
		for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
			finish_output_slot(&st->outputs[i]);
		if (st->layout_add.notify) {
			tp_list_remove(&st->layout_add.link);
			st->layout_add.notify = NULL;
		}
		if (st->layout_change.notify) {
			tp_list_remove(&st->layout_change.link);
			st->layout_change.notify = NULL;
		}
		if (st->layout_destroy.notify) {
			tp_list_remove(&st->layout_destroy.link);
			st->layout_destroy.notify = NULL;
		}
		st->layout = NULL;
		free(st);
		cur->state = NULL;
	}
	free(cur);
}

void tp_cursor_attach_output_layout(struct tp_cursor *cur,
	struct tp_output_layout *layout) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	if (st->layout_add.notify) {
		tp_list_remove(&st->layout_add.link);
		st->layout_add.notify = NULL;
	}
	if (st->layout_change.notify) {
		tp_list_remove(&st->layout_change.link);
		st->layout_change.notify = NULL;
	}
	if (st->layout_destroy.notify) {
		tp_list_remove(&st->layout_destroy.link);
		st->layout_destroy.notify = NULL;
	}
	st->layout = layout;
	if (!layout) {
#ifndef TP_NATIVE_PRODUCTION
		leave_surface_outputs(st);
#endif
		for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
			finish_output_slot(&st->outputs[i]);
		return;
	}
	st->layout_add.notify = on_layout_add;
	tp_signal_add(&layout->events.add, &st->layout_add);
	st->layout_change.notify = on_layout_change;
	tp_signal_add(&layout->events.change, &st->layout_change);
	st->layout_destroy.notify = on_layout_destroy;
	tp_signal_add(&layout->events.destroy, &st->layout_destroy);
	tam_resync_outputs(cur);
}

void tp_cursor_attach_input_device(struct tp_cursor *cur,
	struct tp_hw_input_device *dev) {
	if (!cur || !cur->state || !dev)
		return;
	struct tp_cursor_state *st = cur->state;
	if (dev->type != TP_HW_INPUT_DEVICE_POINTER)
		return;
	if (find_device_slot(st, dev))
		return;
	struct tp_cursor_device *slot = NULL;
	for (size_t i = 0; i < TP_CURSOR_MAX_DEVICES; i++) {
		if (!st->devices[i].active) {
			slot = &st->devices[i];
			break;
		}
	}
	if (!slot) {
		tam_log_error("tam cursor: device table full");
		return;
	}
	struct tp_hw_pointer *pointer = tp_hw_pointer_from_input_device(dev);
	if (!pointer)
		return;
	slot->cursor = cur;
	slot->device = dev;
	slot->mapped_output = NULL;
	slot->active = true;
	slot->motion.notify = on_device_motion;
	tp_signal_add(&pointer->events.motion, &slot->motion);
	slot->motion_absolute.notify = on_device_motion_absolute;
	tp_signal_add(&pointer->events.motion_absolute, &slot->motion_absolute);
	slot->button.notify = on_device_button;
	tp_signal_add(&pointer->events.button, &slot->button);
	slot->axis.notify = on_device_axis;
	tp_signal_add(&pointer->events.axis, &slot->axis);
	slot->frame.notify = on_device_frame;
	tp_signal_add(&pointer->events.frame, &slot->frame);
	slot->destroy.notify = on_device_destroy;
	tp_signal_add(&dev->events.destroy, &slot->destroy);
}

void tp_cursor_map_input_to_output(struct tp_cursor *cur,
	struct tp_hw_input_device *dev, struct tp_hw_output *output) {
	if (!cur || !cur->state || !dev)
		return;
	struct tp_cursor_state *st = cur->state;
	struct tp_cursor_device *slot = find_device_slot(st, dev);
	if (slot)
		slot->mapped_output = output;
}

static struct tp_hw_output *device_mapped_output(struct tp_cursor *cur,
	struct tp_hw_input_device *dev) {
	if (!dev)
		return NULL;
	struct tp_cursor_device *slot = find_device_slot(cur->state, dev);
	return slot ? slot->mapped_output : NULL;
}

static void constrain_move(struct tp_cursor *cur, struct tp_hw_input_device *dev,
	double *nx, double *ny) {
	struct tp_cursor_state *st = cur->state;
	struct tp_hw_output *ref = device_mapped_output(cur, dev);
	if (!st->layout) {
		cur->x = *nx;
		cur->y = *ny;
		return;
	}
	st->ops->layout_closest_point(st->ops_ctx, st->layout, ref,
		*nx, *ny, nx, ny);
	cur->x = *nx;
	cur->y = *ny;
}

void tp_cursor_move(struct tp_cursor *cur, struct tp_hw_input_device *dev,
	double delta_x, double delta_y) {
	if (!cur || !cur->state)
		return;
	double nx = cur->x, ny = cur->y;
	if (!isnan(delta_x))
		nx += delta_x;
	if (!isnan(delta_y))
		ny += delta_y;
	constrain_move(cur, dev, &nx, &ny);
	present_on_outputs(cur, false);
}

bool tp_cursor_warp(struct tp_cursor *cur, struct tp_hw_input_device *dev,
	double lx, double ly) {
	if (!cur || !cur->state)
		return false;
	struct tp_cursor_state *st = cur->state;
	if (!st->layout) {
		cur->x = lx;
		cur->y = ly;
		present_on_outputs(cur, false);
		return true;
	}
	struct tp_hw_output *ref = device_mapped_output(cur, dev);
	/* Warp only when the point already lies in the usable layout. */
	struct tp_rect box;
	st->ops->layout_get_box(st->ops_ctx, st->layout, ref, &box);
	if (box.w <= 0 || box.h <= 0)
		return false;
	if (lx < box.x || ly < box.y || lx >= box.x + box.w ||
		ly >= box.y + box.h)
		return false;
	if (!st->ops->layout_contains_point(st->ops_ctx, st->layout,
			ref, (int)floor(lx), (int)floor(ly)))
		return false;
	cur->x = lx;
	cur->y = ly;
	present_on_outputs(cur, false);
	return true;
}

void tp_cursor_warp_absolute(struct tp_cursor *cur,
	struct tp_hw_input_device *dev, double x, double y) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	struct tp_rect box = {0};
	struct tp_hw_output *ref = device_mapped_output(cur, dev);
	if (st->layout)
		st->ops->layout_get_box(st->ops_ctx, st->layout, ref, &box);
	double lx = cur->x, ly = cur->y;
	if (!isnan(x) && box.w > 0)
		lx = box.x + x * box.w;
	if (!isnan(y) && box.h > 0)
		ly = box.y + y * box.h;
	constrain_move(cur, dev, &lx, &ly);
	present_on_outputs(cur, false);
}

static void set_buffer(struct tp_cursor *cur, struct tp_hw_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, float scale, int width, int height,
	const struct tp_frect *source, enum tp_hw_output_transform transform) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
#ifndef TP_NATIVE_PRODUCTION
	leave_surface_outputs(st);
#endif
	clear_surface_listeners(st);
	drop_buffer(st);
	st->hotspot_x = hotspot_x;
	st->hotspot_y = hotspot_y;
	st->buffer_scale = scale > 0.0f ? scale : 1.0f;
	st->client_width = width;
	st->client_height = height;
	st->client_source = source ? *source : (struct tp_frect){0};
	st->client_transform = transform;
	if (buffer) {
		st->buffer = tp_hw_buffer_lock(buffer);
		if (!st->buffer) {
			hide_output_cursors(cur);
			return;
		}
	}
	present_on_outputs(cur, true);
}

void tp_cursor_set_buffer(struct tp_cursor *cur, struct tp_hw_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, float scale) {
	set_buffer(cur, buffer, hotspot_x, hotspot_y, scale, 0, 0, NULL,
		WL_OUTPUT_TRANSFORM_NORMAL);
}

void tp_cursor_set_client_buffer(struct tp_cursor *cur, struct tp_hw_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, int width, int height,
	const struct tp_frect *source, enum tp_hw_output_transform transform) {
	set_buffer(cur, buffer, hotspot_x, hotspot_y, 1, width, height, source, transform);
}

#ifndef TP_NATIVE_PRODUCTION
void tp_cursor_set_surface(struct tp_cursor *cur, struct tp_hw_surface *surface,
	int32_t hotspot_x, int32_t hotspot_y) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	if (surface && surface == st->surface) {
		st->hotspot_x = hotspot_x;
		st->hotspot_y = hotspot_y;
		if (surface->current.scale > 0)
			st->buffer_scale = (float)surface->current.scale;
		present_on_outputs(cur, false);
		return;
	}
	leave_surface_outputs(st);
	clear_surface_listeners(st);
	drop_buffer(st);
	st->hotspot_x = hotspot_x;
	st->hotspot_y = hotspot_y;
	st->buffer_scale = 1.0f;
	st->client_width = st->client_height = 0;
	if (!surface) {
		hide_output_cursors(cur);
		return;
	}
	st->surface = surface;
	st->surface_commit.notify = on_surface_commit;
	tp_signal_add(&surface->events.commit, &st->surface_commit);
	st->surface_destroy.notify = on_surface_destroy;
	tp_signal_add(&surface->events.destroy, &st->surface_destroy);
	if (surface->current.scale > 0)
		st->buffer_scale = (float)surface->current.scale;
	present_on_outputs(cur, true);
}

void tp_cursor_send_frame_done(struct tp_cursor *cur, struct tp_hw_output *output,
	const struct timespec *when) {
	if (!cur || !cur->state || !cur->state->surface || !output || !when)
		return;
	struct tp_cursor_output *o = find_output_slot(cur->state, output);
	if (o && o->surface_entered)
		wlr_surface_send_frame_done(cur->state->surface, when);
}
#endif

bool tp_cursor_output_box(struct tp_cursor *cur, struct tp_hw_output *output,
	struct tp_rect *dst_box) {
	if (!cur || !cur->state || !output || !dst_box)
		return false;
	struct tp_cursor_output *o = find_output_slot(cur->state, output);
	if (!o || !o->image_applied)
		return false;
	output_box_of(o, dst_box);
	return true;
}

bool tp_cursor_needs_software(struct tp_cursor *cur, struct tp_hw_output *output) {
	if (!cur || !cur->state || !output)
		return false;
	struct tp_cursor_output *o = find_output_slot(cur->state, output);
	if (!o || !o->image_applied || !o->visible)
		return false;
	return !o->hw_cursor || output->software_cursor_locks > 0;
}

bool tp_cursor_add_to_render_pass(struct tp_cursor *cur,
	struct tp_egl_render_pass *pass, struct tp_hw_output *output,
	const struct tp_region *clip) {
	if (!cur || !cur->state || !pass || !output)
		return false;
	struct tp_cursor_state *st = cur->state;
	struct tp_cursor_output *o = find_output_slot(st, output);
	if (!o || !o->image_applied || o->width <= 0 || o->height <= 0)
		return false;
	if (o->hw_cursor && output->software_cursor_locks == 0)
		return false;
	/* A GPU reset replaces the renderer and frees the old
	 * renderer's texture wrappers; judge staleness from the
	 * holder-recorded renderer, never by dereferencing the
	 * texture. release_texture drops it without destroying. */
	if (o->texture && output->renderer &&
		o->texture_renderer != output->renderer)
		release_texture(st, o);
	if (!o->texture) {
		o->texture = st->ops->texture_from_buffer(st->ops_ctx,
			output, o->applied_buf, &o->tex_owned);
		o->texture_renderer = o->texture ? output->renderer : NULL;
		if (!o->texture)
			return false;
	}
	int tw = 0, th = 0;
	tp_transformed_size(output->width, output->height,
			output->transform, &tw, &th);
	struct tp_rect box;
	output_box_of(o, &box);
	enum tp_hw_output_transform inv =
		tp_transform_invert(output->transform);
	tp_rect_transform(&box, &box, inv, tw, th);
	struct tp_region cursor_damage;
	tp_region_init_rect(&cursor_damage, box.x, box.y,
		(unsigned)box.w, (unsigned)box.h);
	/* The EGL draw intersects the borrowed clip with the cursor box.
	 * Keep the clipped region for callers using the injected ops seam. */
	const struct tp_region *draw_clip = &cursor_damage;
	if (clip && st->ops == &tp_cursor_prod_ops) {
		if (tp_region_contains_rectangle(clip, tp_region_extents(&cursor_damage)) == TP_REGION_OUT)
			return false;
		draw_clip = clip;
	} else if (clip && !tp_region_intersect(&cursor_damage, &cursor_damage, clip)) {
		tp_region_fini(&cursor_damage);
		return false;
	}
	if (tp_region_empty(&cursor_damage)) {
		tp_region_fini(&cursor_damage);
		return false;
	}
	bool ok;
	if (st->ops == &tp_cursor_prod_ops && (st->surface || st->client_width)) {
		struct tp_hw_fbox src_box = {
			st->client_source.x, st->client_source.y, st->client_source.w, st->client_source.h,
		};
		enum tp_hw_output_transform buffer_transform = st->client_transform;
#ifndef TP_NATIVE_PRODUCTION
		if (st->surface) {
			wlr_surface_get_buffer_source_box(st->surface, &src_box);
			buffer_transform = st->surface->current.transform;
		}
#endif
		enum tp_hw_output_transform surf_tr = tp_transform_invert(buffer_transform);
		enum tp_hw_output_transform tr =
			tp_transform_compose(surf_tr, output->transform);
		tp_egl_add_texture(pass, &(struct tp_hw_render_texture_options){
			.texture = o->texture,
			.src_box = src_box,
			.dst_box = {.x = box.x, .y = box.y,
				.width = box.w, .height = box.h},
			.transform = tr,
		}, draw_clip);
		ok = true;
	} else {
		ok = st->ops->add_texture_to_pass(st->ops_ctx, pass, output,
			o->texture, &box, draw_clip);
	}
	tp_region_fini(&cursor_damage);
	return ok;
}
