/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pointer cursor ownership (P6 0.7.18): TAM_PANE_CURSOR=tam; wlr retired. */
#include "tam-pane/cursor.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/util/box.h>

/* Fixed bounds (R2 finding 1): pointer devices are capped below the 64
 * input devices, and outputs by the CRTCs one GPU drives (at most 6-8
 * today). Past a bound the device or output gets no software cursor and
 * an error is logged. The per-output cursor milestone (0.7.49) revisits
 * the output table. */
#define TP_CURSOR_MAX_DEVICES 32
#define TP_CURSOR_MAX_OUTPUTS 16

struct tp_cursor_device {
	struct tp_cursor *cursor;
	struct wlr_input_device *device;
	struct wlr_output *mapped_output;
	struct wl_listener motion;
	struct wl_listener motion_absolute;
	struct wl_listener button;
	struct wl_listener axis;
	struct wl_listener frame;
	struct wl_listener destroy;
	bool active;
};

struct tp_cursor_output {
	struct tp_cursor *cursor;
	struct wlr_output *output;
	struct wlr_output_cursor *oc;
	struct wl_listener destroy;
	bool active;
	bool image_applied;
	bool surface_entered; /* st->surface has had wl_surface.enter here */
	struct wlr_buffer *applied_buf;
	int32_t applied_hx, applied_hy;
};

struct tp_cursor_state {
	struct tp_cursor *cursor;
	const struct tp_cursor_ops *ops;
	void *ops_ctx;
	struct wlr_output_layout *layout;
	struct wl_listener layout_add;
	struct wl_listener layout_change;
	struct wl_listener layout_destroy;
	struct tp_cursor_device devices[TP_CURSOR_MAX_DEVICES];
	struct tp_cursor_output outputs[TP_CURSOR_MAX_OUTPUTS];
	struct wlr_buffer *buffer;
	struct wlr_surface *surface;
	struct wl_listener surface_commit;
	struct wl_listener surface_destroy;
	int32_t hotspot_x, hotspot_y;
	float buffer_scale;
};

static void present_on_outputs(struct tp_cursor *cur, bool force_image);
static void tam_resync_outputs(struct tp_cursor *cur);

static void prod_layout_closest_point(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly) {
	(void)ctx;
	wlr_output_layout_closest_point(layout, reference, lx, ly, dest_lx, dest_ly);
}

static bool prod_layout_contains_point(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, int lx, int ly) {
	(void)ctx;
	return wlr_output_layout_contains_point(layout, reference, lx, ly);
}

static void prod_layout_output_coords(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, double *lx, double *ly) {
	(void)ctx;
	wlr_output_layout_output_coords(layout, reference, lx, ly);
}

static void prod_layout_get_box(void *ctx, struct wlr_output_layout *layout,
	struct wlr_output *reference, struct wlr_box *dest_box) {
	(void)ctx;
	wlr_output_layout_get_box(layout, reference, dest_box);
}

static struct wlr_output_cursor *prod_output_cursor_create(void *ctx,
	struct wlr_output *output) {
	(void)ctx;
	return wlr_output_cursor_create(output);
}

static bool prod_output_cursor_set_buffer(void *ctx,
	struct wlr_output_cursor *cursor, struct wlr_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y) {
	(void)ctx;
	return wlr_output_cursor_set_buffer(cursor, buffer, hotspot_x, hotspot_y);
}

static bool prod_output_cursor_move(void *ctx, struct wlr_output_cursor *cursor,
	double x, double y) {
	(void)ctx;
	return wlr_output_cursor_move(cursor, x, y);
}

static void prod_output_cursor_destroy(void *ctx,
	struct wlr_output_cursor *cursor) {
	(void)ctx;
	wlr_output_cursor_destroy(cursor);
}

static const struct tp_cursor_ops tp_cursor_prod_ops = {
	.layout_closest_point = prod_layout_closest_point,
	.layout_contains_point = prod_layout_contains_point,
	.layout_output_coords = prod_layout_output_coords,
	.layout_get_box = prod_layout_get_box,
	.output_cursor_create = prod_output_cursor_create,
	.output_cursor_set_buffer = prod_output_cursor_set_buffer,
	.output_cursor_move = prod_output_cursor_move,
	.output_cursor_destroy = prod_output_cursor_destroy,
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
	wl_signal_init(&cur->events.motion);
	wl_signal_init(&cur->events.motion_absolute);
	wl_signal_init(&cur->events.button);
	wl_signal_init(&cur->events.axis);
	wl_signal_init(&cur->events.frame);
}

/* B28: a client cursor surface enters the outputs showing it and leaves
 * the rest, as in wlroots' wlr_cursor. */
static void sync_surface_output(struct tp_cursor_state *st,
	struct tp_cursor_output *o) {
	bool shown = st->surface && o->image_applied;
	if (shown == o->surface_entered)
		return;
	o->surface_entered = shown;
	if (!st->surface)
		return;
	if (shown)
		wlr_surface_send_enter(st->surface, o->output);
	else
		wlr_surface_send_leave(st->surface, o->output);
}

static void leave_surface_outputs(struct tp_cursor_state *st) {
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (o->active && o->surface_entered && st->surface)
			wlr_surface_send_leave(st->surface, o->output);
		o->surface_entered = false;
	}
}

static void clear_surface_listeners(struct tp_cursor_state *st) {
	if (st->surface_commit.notify) {
		wl_list_remove(&st->surface_commit.link);
		st->surface_commit.notify = NULL;
	}
	if (st->surface_destroy.notify) {
		wl_list_remove(&st->surface_destroy.link);
		st->surface_destroy.notify = NULL;
	}
	st->surface = NULL;
}

static void drop_buffer(struct tp_cursor_state *st) {
	if (st->buffer) {
		wlr_buffer_unlock(st->buffer);
		st->buffer = NULL;
	}
}

static void clear_output_cursor_image(struct tp_cursor_output *o) {
	o->image_applied = false;
	o->applied_buf = NULL;
	o->applied_hx = 0;
	o->applied_hy = 0;
}

static void hide_output_cursors(struct tp_cursor *cur) {
	struct tp_cursor_state *st = cur->state;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active || !o->oc || !o->image_applied)
			continue;
		st->ops->output_cursor_set_buffer(st->ops_ctx, o->oc, NULL, 0, 0);
		clear_output_cursor_image(o);
		sync_surface_output(st, o);
	}
}

static void present_on_outputs(struct tp_cursor *cur, bool force_image) {
	struct tp_cursor_state *st = cur->state;
	if (!st->layout)
		return;
	struct wlr_buffer *buf = st->buffer;
	if (st->surface && st->surface->buffer)
		buf = &st->surface->buffer->base;
	if (!buf) {
		hide_output_cursors(cur);
		return;
	}
	float bscale = st->buffer_scale > 0.0f ? st->buffer_scale : 1.0f;
	/* wlr_output_cursor_set_buffer takes hotspot in buffer pixels;
	 * st->hotspot_x/y are logical, so multiply by the buffer's scale. */
	int32_t hx = (int32_t)lround((double)st->hotspot_x * (double)bscale);
	int32_t hy = (int32_t)lround((double)st->hotspot_y * (double)bscale);
	int lx = (int)floor(cur->x), ly = (int)floor(cur->y);
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (!o->active || !o->output || !o->oc)
			continue;
		if (!st->ops->layout_contains_point(st->ops_ctx, st->layout,
				o->output, lx, ly)) {
			if (o->image_applied) {
				st->ops->output_cursor_set_buffer(st->ops_ctx, o->oc,
					NULL, 0, 0);
				clear_output_cursor_image(o);
				sync_surface_output(st, o);
			}
			continue;
		}
		double ox = cur->x, oy = cur->y;
		st->ops->layout_output_coords(st->ops_ctx, st->layout,
			o->output, &ox, &oy);
		st->ops->output_cursor_move(st->ops_ctx, o->oc, ox, oy);
		if (force_image || !o->image_applied || o->applied_buf != buf ||
			o->applied_hx != hx || o->applied_hy != hy) {
			st->ops->output_cursor_set_buffer(st->ops_ctx, o->oc, buf, hx, hy);
			o->image_applied = true;
			o->applied_buf = buf;
			o->applied_hx = hx;
			o->applied_hy = hy;
		}
		sync_surface_output(st, o);
	}
}

static void finish_output_slot(struct tp_cursor_output *o) {
	if (!o->active)
		return;
	if (o->destroy.notify) {
		wl_list_remove(&o->destroy.link);
		o->destroy.notify = NULL;
	}
	if (o->oc && o->cursor && o->cursor->state)
		o->cursor->state->ops->output_cursor_destroy(
			o->cursor->state->ops_ctx, o->oc);
	o->oc = NULL;
	o->output = NULL;
	o->cursor = NULL;
	o->active = false;
	o->surface_entered = false;
	o->image_applied = false;
	o->applied_buf = NULL;
	o->applied_hx = 0;
	o->applied_hy = 0;
}

static void on_output_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_output *o = wl_container_of(l, o, destroy);
	finish_output_slot(o);
}

static struct tp_cursor_output *find_output_slot(struct tp_cursor_state *st,
	struct wlr_output *output) {
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		if (st->outputs[i].active && st->outputs[i].output == output)
			return &st->outputs[i];
	}
	return NULL;
}

static struct tp_cursor_output *alloc_output_slot(struct tp_cursor *cur,
	struct wlr_output *output) {
	struct tp_cursor_state *st = cur->state;
	struct tp_cursor_output *existing = find_output_slot(st, output);
	if (existing)
		return existing;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++) {
		struct tp_cursor_output *o = &st->outputs[i];
		if (o->active)
			continue;
		struct wlr_output_cursor *oc =
			st->ops->output_cursor_create(st->ops_ctx, output);
		if (!oc)
			return NULL;
		o->cursor = cur;
		o->output = output;
		o->oc = oc;
		o->active = true;
		o->destroy.notify = on_output_destroy;
		wl_signal_add(&output->events.destroy, &o->destroy);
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
		if (!wlr_output_layout_get(st->layout, o->output))
			finish_output_slot(o);
	}
	struct wlr_output_layout_output *lout;
	wl_list_for_each(lout, &st->layout->outputs, link)
		(void)alloc_output_slot(cur, lout->output);
	present_on_outputs(cur, true);
}

static void on_layout_add(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = wl_container_of(l, st, layout_add);
	tam_resync_outputs(st->cursor);
}

static void on_layout_change(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = wl_container_of(l, st, layout_change);
	tam_resync_outputs(st->cursor);
}

static void on_layout_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = wl_container_of(l, st, layout_destroy);
	struct tp_cursor *cur = st->cursor;
	for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
		finish_output_slot(&st->outputs[i]);
	if (st->layout_add.notify) {
		wl_list_remove(&st->layout_add.link);
		st->layout_add.notify = NULL;
	}
	if (st->layout_change.notify) {
		wl_list_remove(&st->layout_change.link);
		st->layout_change.notify = NULL;
	}
	if (st->layout_destroy.notify) {
		wl_list_remove(&st->layout_destroy.link);
		st->layout_destroy.notify = NULL;
	}
	st->layout = NULL;
	(void)cur;
}

/* ---- Device signal bridging (tam path) ---- */

static void finish_device_slot(struct tp_cursor_device *d) {
	if (!d->active)
		return;
	struct wl_listener *ls[] = {
		&d->motion, &d->motion_absolute, &d->button, &d->axis, &d->frame,
		&d->destroy,
	};
	for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++) {
		if (ls[i]->notify) {
			wl_list_remove(&ls[i]->link);
			ls[i]->notify = NULL;
		}
	}
	d->device = NULL;
	d->mapped_output = NULL;
	d->cursor = NULL;
	d->active = false;
}

static void on_device_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_device *d = wl_container_of(l, d, destroy);
	finish_device_slot(d);
}

static void on_device_motion(struct wl_listener *l, void *data) {
	struct tp_cursor_device *d = wl_container_of(l, d, motion);
	wl_signal_emit_mutable(&d->cursor->events.motion, data);
}

static void on_device_motion_absolute(struct wl_listener *l, void *data) {
	struct tp_cursor_device *d = wl_container_of(l, d, motion_absolute);
	wl_signal_emit_mutable(&d->cursor->events.motion_absolute, data);
}

static void on_device_button(struct wl_listener *l, void *data) {
	struct tp_cursor_device *d = wl_container_of(l, d, button);
	wl_signal_emit_mutable(&d->cursor->events.button, data);
}

static void on_device_axis(struct wl_listener *l, void *data) {
	struct tp_cursor_device *d = wl_container_of(l, d, axis);
	wl_signal_emit_mutable(&d->cursor->events.axis, data);
}

static void on_device_frame(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_device *d = wl_container_of(l, d, frame);
	wl_signal_emit_mutable(&d->cursor->events.frame, NULL);
}

static struct tp_cursor_device *find_device_slot(struct tp_cursor_state *st,
	struct wlr_input_device *dev) {
	for (size_t i = 0; i < TP_CURSOR_MAX_DEVICES; i++) {
		if (st->devices[i].active && st->devices[i].device == dev)
			return &st->devices[i];
	}
	return NULL;
}

/* ---- Surface image ---- */

static void on_surface_commit(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = wl_container_of(l, st, surface_commit);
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

static void on_surface_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_cursor_state *st = wl_container_of(l, st, surface_destroy);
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
	if (!ops)
		ops = &tp_cursor_prod_ops;
	if (!ops->layout_closest_point || !ops->layout_contains_point ||
		!ops->layout_output_coords || !ops->layout_get_box ||
		!ops->output_cursor_create || !ops->output_cursor_set_buffer ||
		!ops->output_cursor_move || !ops->output_cursor_destroy)
		return NULL;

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
	tam_log_info("cursor: tam (layout-constrained, output cursors)");
	return cur;
}

struct tp_cursor *tp_cursor_create(void) {
	return tp_cursor_create_with_ops(NULL, NULL);
}

void tp_cursor_destroy(struct tp_cursor *cur) {
	if (!cur)
		return;
	struct tp_cursor_state *st = cur->state;
	if (st) {
		leave_surface_outputs(st);
		clear_surface_listeners(st);
		drop_buffer(st);
		for (size_t i = 0; i < TP_CURSOR_MAX_DEVICES; i++)
			finish_device_slot(&st->devices[i]);
		for (size_t i = 0; i < TP_CURSOR_MAX_OUTPUTS; i++)
			finish_output_slot(&st->outputs[i]);
		if (st->layout_add.notify) {
			wl_list_remove(&st->layout_add.link);
			st->layout_add.notify = NULL;
		}
		if (st->layout_change.notify) {
			wl_list_remove(&st->layout_change.link);
			st->layout_change.notify = NULL;
		}
		if (st->layout_destroy.notify) {
			wl_list_remove(&st->layout_destroy.link);
			st->layout_destroy.notify = NULL;
		}
		st->layout = NULL;
		free(st);
		cur->state = NULL;
	}
	free(cur);
}

void tp_cursor_attach_output_layout(struct tp_cursor *cur,
	struct wlr_output_layout *layout) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	if (st->layout_add.notify) {
		wl_list_remove(&st->layout_add.link);
		st->layout_add.notify = NULL;
	}
	if (st->layout_change.notify) {
		wl_list_remove(&st->layout_change.link);
		st->layout_change.notify = NULL;
	}
	if (st->layout_destroy.notify) {
		wl_list_remove(&st->layout_destroy.link);
		st->layout_destroy.notify = NULL;
	}
	st->layout = layout;
	if (!layout)
		return;
	st->layout_add.notify = on_layout_add;
	wl_signal_add(&layout->events.add, &st->layout_add);
	st->layout_change.notify = on_layout_change;
	wl_signal_add(&layout->events.change, &st->layout_change);
	st->layout_destroy.notify = on_layout_destroy;
	wl_signal_add(&layout->events.destroy, &st->layout_destroy);
	tam_resync_outputs(cur);
}

void tp_cursor_attach_input_device(struct tp_cursor *cur,
	struct wlr_input_device *dev) {
	if (!cur || !cur->state || !dev)
		return;
	struct tp_cursor_state *st = cur->state;
	if (dev->type != WLR_INPUT_DEVICE_POINTER)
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
	struct wlr_pointer *pointer = wlr_pointer_from_input_device(dev);
	if (!pointer)
		return;
	slot->cursor = cur;
	slot->device = dev;
	slot->mapped_output = NULL;
	slot->active = true;
	slot->motion.notify = on_device_motion;
	wl_signal_add(&pointer->events.motion, &slot->motion);
	slot->motion_absolute.notify = on_device_motion_absolute;
	wl_signal_add(&pointer->events.motion_absolute, &slot->motion_absolute);
	slot->button.notify = on_device_button;
	wl_signal_add(&pointer->events.button, &slot->button);
	slot->axis.notify = on_device_axis;
	wl_signal_add(&pointer->events.axis, &slot->axis);
	slot->frame.notify = on_device_frame;
	wl_signal_add(&pointer->events.frame, &slot->frame);
	slot->destroy.notify = on_device_destroy;
	wl_signal_add(&dev->events.destroy, &slot->destroy);
}

void tp_cursor_map_input_to_output(struct tp_cursor *cur,
	struct wlr_input_device *dev, struct wlr_output *output) {
	if (!cur || !cur->state || !dev)
		return;
	struct tp_cursor_state *st = cur->state;
	struct tp_cursor_device *slot = find_device_slot(st, dev);
	if (slot)
		slot->mapped_output = output;
}

static struct wlr_output *device_mapped_output(struct tp_cursor *cur,
	struct wlr_input_device *dev) {
	if (!dev)
		return NULL;
	struct tp_cursor_device *slot = find_device_slot(cur->state, dev);
	return slot ? slot->mapped_output : NULL;
}

static void constrain_move(struct tp_cursor *cur, struct wlr_input_device *dev,
	double *nx, double *ny) {
	struct tp_cursor_state *st = cur->state;
	struct wlr_output *ref = device_mapped_output(cur, dev);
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

void tp_cursor_move(struct tp_cursor *cur, struct wlr_input_device *dev,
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

bool tp_cursor_warp(struct tp_cursor *cur, struct wlr_input_device *dev,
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
	struct wlr_output *ref = device_mapped_output(cur, dev);
	/* Warp only when the point already lies in the usable layout. */
	struct wlr_box box;
	st->ops->layout_get_box(st->ops_ctx, st->layout, ref, &box);
	if (box.width <= 0 || box.height <= 0)
		return false;
	if (lx < box.x || ly < box.y || lx > box.x + box.width ||
		ly > box.y + box.height)
		return false;
	if (ref && !st->ops->layout_contains_point(st->ops_ctx, st->layout,
			ref, (int)floor(lx), (int)floor(ly)))
		return false;
	cur->x = lx;
	cur->y = ly;
	present_on_outputs(cur, false);
	return true;
}

void tp_cursor_warp_absolute(struct tp_cursor *cur,
	struct wlr_input_device *dev, double x, double y) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	struct wlr_box box = {0};
	struct wlr_output *ref = device_mapped_output(cur, dev);
	if (st->layout)
		st->ops->layout_get_box(st->ops_ctx, st->layout, ref, &box);
	double lx = cur->x, ly = cur->y;
	if (!isnan(x) && box.width > 0)
		lx = box.x + x * box.width;
	if (!isnan(y) && box.height > 0)
		ly = box.y + y * box.height;
	constrain_move(cur, dev, &lx, &ly);
	present_on_outputs(cur, false);
}

void tp_cursor_set_buffer(struct tp_cursor *cur, struct wlr_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, float scale) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	leave_surface_outputs(st);
	clear_surface_listeners(st);
	drop_buffer(st);
	st->hotspot_x = hotspot_x;
	st->hotspot_y = hotspot_y;
	st->buffer_scale = scale > 0.0f ? scale : 1.0f;
	if (buffer) {
		st->buffer = wlr_buffer_lock(buffer);
		if (!st->buffer) {
			hide_output_cursors(cur);
			return;
		}
	}
	present_on_outputs(cur, true);
}

void tp_cursor_set_surface(struct tp_cursor *cur, struct wlr_surface *surface,
	int32_t hotspot_x, int32_t hotspot_y) {
	if (!cur || !cur->state)
		return;
	struct tp_cursor_state *st = cur->state;
	leave_surface_outputs(st);
	clear_surface_listeners(st);
	drop_buffer(st);
	st->hotspot_x = hotspot_x;
	st->hotspot_y = hotspot_y;
	st->buffer_scale = 1.0f;
	if (!surface) {
		hide_output_cursors(cur);
		return;
	}
	st->surface = surface;
	st->surface_commit.notify = on_surface_commit;
	wl_signal_add(&surface->events.commit, &st->surface_commit);
	st->surface_destroy.notify = on_surface_destroy;
	wl_signal_add(&surface->events.destroy, &st->surface_destroy);
	if (surface->current.scale > 0)
		st->buffer_scale = (float)surface->current.scale;
	present_on_outputs(cur, true);
}

void tp_cursor_send_frame_done(struct tp_cursor *cur, struct wlr_output *output,
	const struct timespec *when) {
	if (!cur || !cur->state || !cur->state->surface || !output || !when)
		return;
	struct tp_cursor_output *o = find_output_slot(cur->state, output);
	if (o && o->surface_entered)
		wlr_surface_send_frame_done(cur->state->surface, when);
}
