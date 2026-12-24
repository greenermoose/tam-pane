/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.44: sole scene present with gamma, freeze snapshots, and transforms. */
#include "tam-pane/renderer.h"
#include "tam-pane/cursor.h"
#include "tam-pane/scene.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/platform/native.h"
#include "tam-pane/gamma.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/wire/surface.h"
#include <math.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include "tam-pane/output_layout.h"

struct tp_scene_entry {
	struct tp_scene_node *tp;
	int lx, ly;
};

/* Per-frame scratch item for lazy front-to-back opaque occlusion culling
 * (0.7.58): reused across frames on tp_scene_output_state (zero steady-state
 * heap allocation). */
struct tp_scene_paint_item {
	struct tp_rect dst;
	struct tp_region clip;
	bool visible;
	bool blend_none;
	bool is_single_pixel;
	float sp_color[4];
};

struct tp_scene_output_state {
	struct tp_list link;
	struct tp_monitor *monitor;
	struct tp_damage_ring damage;
	struct tp_swapchain swapchain;
	struct tp_scene_entry *entries;
	size_t entry_len;
	size_t entry_cap;
	struct tp_scene_paint_item *items;
	size_t items_cap;
	struct tp_listener needs_frame;
	struct tp_listener commit;
	struct tp_listener destroy;
};

struct tp_scene_paint_ctx {
	float scale;
	enum tp_hw_output_transform transform;
	int so_x, so_y;
	int trans_width, trans_height;
};

static struct tp_list scene_states = {&scene_states, &scene_states};
static bool states_inited;

/* Step-tagged commit failure evidence (B41): the aggregate
 * "frame commit failed" line in monitor.c carries no cause, and
 * most steps fail silently. Log which step failed, rate-limited
 * globally to one line per 10 s so a failure burst stays readable. */
static void log_commit_step_fail(const char *step,
		struct tp_hw_output *output) {
	static double last_logged_ms;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	double now = (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
	if (last_logged_ms != 0.0 && now - last_logged_ms < 10000.0)
		return;
	last_logged_ms = now;
	tam_log_warn("output %s: scene commit step failed: %s",
		output && output->name ? output->name : "(unnamed)", step);
}

static void free_output_state(struct tp_scene_output_state *st) {
	tp_list_remove(&st->link);
	struct tp_listener *ls[] = {
		&st->needs_frame, &st->commit, &st->destroy,
	};
	for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++) {
		if (ls[i]->notify) {
			tp_list_remove(&ls[i]->link);
			ls[i]->notify = NULL;
		}
	}
	tp_swapchain_finish(&st->swapchain);
	tp_damage_ring_finish(&st->damage);
	free(st->entries);
	free(st->items);
	free(st);
}

static bool damage_transformed_box(struct tp_scene_output_state *st,
		struct tp_rect box) {
	struct tp_hw_output *output = st->monitor->output;
	int width, height;
	tp_transformed_size(output->width, output->height,
		output->transform, &width, &height);
	tp_rect_transform(&box, &box, tp_transform_invert(output->transform),
		width, height);
	struct tp_rect bounds = {.w = output->width, .h = output->height};
	if (!tp_rect_intersection(&box, &box, &bounds))
		return false;
	tp_damage_ring_add_box(&st->damage, &box);
	return true;
}


static void on_output_needs_frame(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_scene_output_state *st =
		tp_container_of(listener, st, needs_frame);
	if (st->monitor && st->monitor->output)
		tp_monitor_schedule_frame(st->monitor);
}

static void on_output_commit(struct tp_listener *listener, void *data) {
	struct tp_scene_output_state *st =
		tp_container_of(listener, st, commit);
	struct tp_hw_output_event_commit *ev = data;
	if (!ev || !ev->state)
		return;
	uint32_t geom_mask = TP_HW_OUTPUT_STATE_TRANSFORM | TP_HW_OUTPUT_STATE_SCALE |
		TP_HW_OUTPUT_STATE_SUBPIXEL | TP_HW_OUTPUT_STATE_MODE |
		TP_HW_OUTPUT_STATE_ENABLED;
	if (ev->state->committed & geom_mask)
		tp_damage_ring_add_whole(&st->damage);
}

static void on_output_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_scene_output_state *st =
		tp_container_of(listener, st, destroy);
	free_output_state(st);
}

static struct tp_scene_output_state *find_output_state(struct tp_monitor *monitor) {
	struct tp_scene_output_state *st;
	tp_list_for_each(st, &scene_states, link) {
		if (st->monitor == monitor)
			return st;
	}
	return NULL;
}

static struct tp_scene_output_state *state_for(struct tp_monitor *monitor) {
	if (!monitor || !monitor->output)
		return NULL;
	if (!states_inited) {
		tp_list_init(&scene_states);
		states_inited = true;
	}
	struct tp_scene_output_state *st = find_output_state(monitor);
	if (st)
		return st;
	/* After abandon + layout_remove, node destroy damage must not reattach a
	 * destroy listener onto the dying output (B12 / wlr_output_finish). */
	if (monitor->server && monitor->server->output_layout &&
		!tp_output_layout_get(monitor->server->output_layout,
			monitor->output))
		return NULL;
	st = calloc(1, sizeof(*st));
	if (!st)
		return NULL;
	st->monitor = monitor;
	tp_damage_ring_init(&st->damage);
	tp_damage_ring_add_whole(&st->damage);
	st->commit.notify = on_output_commit;
	tp_signal_add(&monitor->output->events.commit, &st->commit);
	st->destroy.notify = on_output_destroy;
	tp_signal_add(&monitor->output->events.destroy, &st->destroy);
	tp_list_insert(&scene_states, &st->link);
	return st;
}

static bool ensure_entries(struct tp_scene_output_state *st, size_t need) {
	if (need <= st->entry_cap)
		return true;
	size_t cap = st->entry_cap ? st->entry_cap : 16;
	while (cap < need) {
		if (cap > SIZE_MAX / 2)
			return false;
		cap *= 2;
	}
	if (cap > SIZE_MAX / sizeof(*st->entries))
		return false;
	struct tp_scene_entry *e = realloc(st->entries, cap * sizeof(*e));
	if (!e)
		return false;
	st->entries = e;
	st->entry_cap = cap;
	return true;
}

struct collect_ctx {
	struct tp_scene_output_state *st;
	const struct tp_rect *box;
	bool failed;
};

static void collect_tp_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *user) {
	struct collect_ctx *c = user;
	if (c->failed)
		return;
	int w = 0, h = 0;
	tp_scene_node_wh(leaf, &w, &h);
	if (w <= 0 || h <= 0)
		return;
	struct tp_rect node_box = {.x = lx, .y = ly, .w = w, .h = h};
	struct tp_rect hit;
	if (!tp_rect_intersection(&hit, &node_box, c->box))
		return;
	if (!ensure_entries(c->st, c->st->entry_len + 1)) {
		c->failed = true;
		return;
	}
	c->st->entries[c->st->entry_len++] = (struct tp_scene_entry){
		.tp = leaf,
		.lx = lx,
		.ly = ly,
	};
}

/* Never accept a partial stack for either scanout or painting. */
static bool collect_entries(struct tp_scene_output_state *st,
	struct tp_server *server, const struct tp_rect *box) {
	struct collect_ctx ctx = {.st = st, .box = box};
	st->entry_len = 0;
	for (int layer = 0; layer < TP_LAYER_COUNT; layer++) {
		if (!server->layer_enabled[layer])
			continue;
		tp_scene_visit_anchored(server, layer, TP_SCENE_ANCHOR_BEFORE, collect_tp_leaf, &ctx);
		tp_scene_visit_anchored(server, layer, TP_SCENE_ANCHOR_AFTER, collect_tp_leaf, &ctx);
		if (ctx.failed) {
			st->entry_len = 0;
			return false;
		}
	}
	return true;
}

static bool ensure_paint_items(struct tp_scene_output_state *st, size_t need) {
	if (need <= st->items_cap)
		return true;
	size_t cap = st->items_cap ? st->items_cap * 2 : 32;
	while (cap < need)
		cap *= 2;
	struct tp_scene_paint_item *p = realloc(st->items, cap * sizeof(*p));
	if (!p)
		return false;
	st->items = p;
	st->items_cap = cap;
	return true;
}

static bool single_pixel_color(struct tp_hw_buffer *buffer, float alpha,
	float out[4]) {
	if (!buffer)
		return false;
	return false;
}

/* Subtract opaque rects (translated to buffer coords) from remaining, and
 * report whether they completely cover clip. */
static bool opaque_rects_cull(const struct tp_box32 *rects, size_t count,
	const struct tp_scene_entry *e, const struct tp_scene_paint_ctx *ctx,
	const struct tp_region *clip, struct tp_region *remaining) {
	if (!rects || !count)
		return false;
	/* Only subtract surface-local opaque rects when scale is integral or
	 * exact: fractional scale rounds outward for damage, so shrink inward
	 * by 1px to never over-cull at fractional seams. */
	bool frac = floorf(ctx->scale) != ctx->scale;
	struct tp_region opq;
	tp_region_init(&opq);
	int w, h;
	tp_scene_node_wh(e->tp, &w, &h);
	for (size_t i = 0; i < count; i++) {
		struct tp_box32 rect = rects[i];
		/* The region survives resizes. Clip to the current logical
		 * surface before translating into output coordinates. */
		if (rect.x1 < 0) rect.x1 = 0;
		if (rect.y1 < 0) rect.y1 = 0;
		if (rect.x2 > w) rect.x2 = w;
		if (rect.y2 > h) rect.y2 = h;
		if (rect.x2 <= rect.x1 || rect.y2 <= rect.y1 ||
				(int64_t)e->lx + rect.x2 > INT32_MAX ||
				(int64_t)e->ly + rect.y2 > INT32_MAX)
			continue;
		struct tp_rect b = {
			.x = e->lx + rect.x1,
			.y = e->ly + rect.y1,
			.w = rect.x2 - rect.x1,
			.h = rect.y2 - rect.y1,
		};
		if (b.w <= 0 || b.h <= 0)
			continue;
		tp_scene_layout_to_buffer_box(&b, ctx->so_x, ctx->so_y, ctx->scale,
			ctx->transform, ctx->trans_width, ctx->trans_height);
		if (frac) {
			b.x += 1;
			b.y += 1;
			b.w -= 2;
			b.h -= 2;
		}
		if (b.w > 0 && b.h > 0 &&
				!tp_region_union_rect(&opq, &opq, b.x, b.y, b.w, b.h)) {
			tp_region_fini(&opq);
			return false;
		}
	}
	bool covers_clip = false;
	if (tp_region_not_empty(&opq)) {
		tp_region_subtract(remaining, remaining, &opq);
		struct tp_region diff;
		tp_region_init(&diff);
		covers_clip = tp_region_subtract(&diff, clip, &opq) && tp_region_empty(&diff);
		tp_region_fini(&diff);
	}
	tp_region_fini(&opq);
	return covers_clip;
}

static bool wire_opaque_cull(const struct tp_region *opaque,
	const struct tp_scene_entry *e, const struct tp_scene_paint_ctx *ctx,
	const struct tp_region *clip, struct tp_region *remaining) {
	size_t count = 0;
	const struct tp_box32 *rects = opaque ?
		tp_region_rectangles(opaque, &count) : NULL;
	return opaque_rects_cull(rects, count, e, ctx, clip, remaining);
}

/* Legacy fixture surfaces still carry Pixman opaque regions. */

static bool entry_opaque_cull(const struct tp_scene_entry *e,
	const struct tp_scene_paint_ctx *ctx, const struct tp_region *clip,
	struct tp_region *remaining) {
	struct tp_wire_surface *wire = tp_scene_node_wire_surface(e->tp);
	const struct tp_wire_surface_state *state =
		wire ? tp_wire_surface_current(wire) : NULL;
	if (state && state->opaque)
		return wire_opaque_cull(state->opaque, e, ctx, clip, remaining);
	return false;
}

static struct tp_rect entry_buffer_box(const struct tp_scene_entry *e,
	const struct tp_scene_paint_ctx *ctx) {
	struct tp_rect dst = {.x = e->lx, .y = e->ly};
	tp_scene_node_wh(e->tp, &dst.w, &dst.h);
	if (dst.w > 0 && dst.h > 0)
		tp_scene_layout_to_buffer_box(&dst, ctx->so_x, ctx->so_y,
			ctx->scale, ctx->transform, ctx->trans_width, ctx->trans_height);
	return dst;
}

static void cull_opaque_entry(const struct tp_scene_entry *e,
	const struct tp_scene_paint_ctx *ctx, struct tp_scene_paint_item *it,
	struct tp_region *remaining) {
	if (tp_scene_node_kind(e->tp) == TP_SNODE_RECT) {
		float color[4];
		tp_scene_rect_color(e->tp, color);
		it->blend_none = color[3] >= 1.0f;
	} else {
		struct tp_hw_buffer *buffer = tp_scene_node_buffer(e->tp);
		float alpha = tp_scene_node_opacity(e->tp);
		it->is_single_pixel = single_pixel_color(buffer, alpha, it->sp_color);
		if (it->is_single_pixel)
			it->blend_none = it->sp_color[3] >= 1.0f;
		else if (alpha >= 1.0f && buffer) {
			it->blend_none = tp_hw_buffer_is_opaque(buffer);
			if (!it->blend_none) {
				it->blend_none = entry_opaque_cull(e, ctx, &it->clip, remaining);
				return;
			}
		}
	}

	if (it->blend_none)
		tp_region_subtract(remaining, remaining, &it->clip);
}

/* A visible commit still needs a presentation sample when none of its
 * visible pixels changed. Include one visible pixel in this render pass so
 * normal painting can sample the surface. Keep this out of swapchain age
 * damage: the other buffers only need updates for changed pixels. */
static bool add_feedback_pixels(const struct tp_scene_output_state *st,
	const struct tp_scene_paint_ctx *ctx, struct tp_region *damage,
	int width, int height) {
	if (tp_region_contains_rectangle(damage,
			&(struct tp_box32){0, 0, width, height}) == TP_REGION_IN)
		return true;

	size_t first = 0;
	for (; first < st->entry_len; ++first)
		if (tp_wire_surface_has_feedback(tp_scene_node_wire_surface(st->entries[first].tp)))
			break;
	if (first == st->entry_len)
		return true;

	struct tp_region visible;
	tp_region_init_rect(&visible, 0, 0, width, height);
	struct tp_scene_paint_item item = {0};
	struct tp_region covered;
	tp_region_init(&covered);
	bool ok = true;
	for (size_t i = st->entry_len; i > first && tp_region_not_empty(&visible); --i) {
		const struct tp_scene_entry *e = &st->entries[i - 1];
		item.dst = entry_buffer_box(e, ctx);
		if (item.dst.w <= 0 || item.dst.h <= 0)
			continue;
		ok = tp_region_intersect_rect(&item.clip, &visible,
			item.dst.x, item.dst.y, item.dst.w, item.dst.h);
		if (!ok)
			break;
		if (tp_region_empty(&item.clip))
			continue;

		struct tp_wire_surface *surface = tp_scene_node_wire_surface(e->tp);
		if (tp_wire_surface_has_feedback(surface) && tp_scene_node_opacity(e->tp) > 0.0f) {
			ok = tp_region_intersect(&covered, &item.clip, damage);
			if (!ok)
				break;
			if (tp_region_empty(&covered)) {
				size_t count;
				const struct tp_box32 *box = tp_region_rectangles(&item.clip, &count);
				ok = tp_region_union_rect(damage, damage, box->x1, box->y1, 1, 1);
				if (!ok)
					break;
			}
		}
		item.blend_none = false;
		cull_opaque_entry(e, ctx, &item, &visible);
	}
	tp_region_fini(&covered);
	tp_region_fini(&item.clip);
	tp_region_fini(&visible);
	return ok;
}

/* Lazy frame-time front-to-back opaque occlusion culling + bottom-to-top paint
 * (0.7.58): computes visibility directly against buffer_damage so occluded
 * wallpaper/windows and the background clear are skipped completely, and
 * opaque draws run with WLR_RENDER_BLEND_MODE_NONE (no framebuffer readback). */
static bool paint_entries_culled(struct tp_scene_output_state *st,
	struct tp_egl_render_pass *pass, struct tp_hw_renderer *renderer,
	struct tp_hw_output *output, const struct tp_scene_paint_ctx *ctx,
	const struct tp_region *buffer_damage, int buf_w, int buf_h,
	bool track_own_damage) {
	struct tp_region remaining;
	tp_region_init(&remaining);
	if (!tp_region_copy(&remaining, buffer_damage))
		return false;

	size_t n = st->entry_len;
	size_t first_touched = n;
	if (n && !ensure_paint_items(st, n))
		goto fail;

	for (size_t rev = n; rev > 0; rev--) {
		if (!tp_region_not_empty(&remaining))
			break;
		size_t i = rev - 1;
		first_touched = i;
		struct tp_scene_entry *e = &st->entries[i];
		struct tp_scene_paint_item *it = &st->items[i];
		it->visible = false;
		it->blend_none = false;
		it->is_single_pixel = false;
		tp_region_init(&it->clip);

		it->dst = entry_buffer_box(e, ctx);
		if (it->dst.w <= 0 || it->dst.h <= 0)
			continue;

		if (!tp_region_intersect_rect(&it->clip, &remaining,
				it->dst.x, it->dst.y, it->dst.w, it->dst.h))
			goto fail;
		if (tp_region_empty(&it->clip))
			continue;

		it->visible = true;
		cull_opaque_entry(e, ctx, it, &remaining);
	}

	/* Clear black background ONLY for uncovered damage. */
	if (tp_region_not_empty(&remaining)) {
		tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
			.box = {.width = buf_w, .height = buf_h},
			.color = {.r = 0, .g = 0, .b = 0, .a = 1},
			.blend_mode = TP_HW_RENDER_BLEND_MODE_NONE,
		}, &remaining);
	}
	tp_region_fini(&remaining);


	/* Paint surviving entries bottom-to-top. */
	for (size_t i = first_touched; i < n; i++) {
		struct tp_scene_paint_item *it = &st->items[i];
		if (!it->visible) {
			tp_region_fini(&it->clip);
			continue;
		}
		struct tp_scene_entry *e = &st->entries[i];
		enum tp_hw_render_blend_mode blend = it->blend_none ?
			TP_HW_RENDER_BLEND_MODE_NONE : TP_HW_RENDER_BLEND_MODE_PREMULTIPLIED;
		if (tp_scene_node_kind(e->tp) == TP_SNODE_RECT) {
			float color[4];
			tp_scene_rect_color(e->tp, color);
			tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
				.box = {.x = it->dst.x, .y = it->dst.y,
					.width = it->dst.w, .height = it->dst.h},
				.color = {
					.r = color[0],
					.g = color[1],
					.b = color[2],
					.a = color[3],
				},
				.blend_mode = blend,
			}, &it->clip);
			tp_region_fini(&it->clip);
			continue;
		}
		if (it->is_single_pixel) {
			if (it->sp_color[3] > 0.0f) {
				tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
					.box = {.x = it->dst.x, .y = it->dst.y,
						.width = it->dst.w, .height = it->dst.h},
					.color = {
						.r = it->sp_color[0],
						.g = it->sp_color[1],
						.b = it->sp_color[2],
						.a = it->sp_color[3],
					},
					.blend_mode = blend,
				}, &it->clip);
			}
			if (track_own_damage && it->sp_color[3] > 0.0f)
				tp_native_frame_sample(st->monitor, tp_scene_node_wire_surface(e->tp), false);
			tp_region_fini(&it->clip);
			continue;
		}
		struct tp_hw_buffer *buffer = tp_scene_node_buffer(e->tp);
		struct tp_hw_texture *tex = NULL;
		if (buffer) {
				tex = tp_scene_node_cached_texture(e->tp, renderer);
		}
		if (!tex) {
			if (track_own_damage)
				tp_damage_ring_add_box(&st->damage, &it->dst);
			tp_region_fini(&it->clip);
			continue;
		}
		float alpha = tp_scene_node_opacity(e->tp);
		enum tp_hw_output_transform transform = tp_transform_invert(
			tp_scene_node_transform(e->tp));
		transform = tp_transform_compose(transform, ctx->transform);
		struct tp_frect src_box;
		tp_scene_buffer_source_box(e->tp, &src_box);
		tp_egl_add_texture(pass, &(struct tp_hw_render_texture_options){
			.texture = tex,
			.src_box = {.x = src_box.x, .y = src_box.y,
				.width = src_box.w, .height = src_box.h},
			.dst_box = {.x = it->dst.x, .y = it->dst.y,
				.width = it->dst.w, .height = it->dst.h},
			.alpha = alpha < 1.0f ? &alpha : NULL,
			.transform = transform,
			.blend_mode = blend,
		}, &it->clip);
		if (track_own_damage && alpha > 0.0f)
			tp_native_frame_sample(st->monitor, tp_scene_node_wire_surface(e->tp), false);
		tp_region_fini(&it->clip);
	}
	return true;

fail:
	tp_region_fini(&remaining);
	for (size_t i = first_touched; i < n; i++)
		tp_region_fini(&st->items[i].clip);
	return false;
}

static void fill_paint_ctx(struct tp_scene_paint_ctx *ctx,
	struct tp_monitor *m, int buf_w, int buf_h) {
	struct tp_hw_output *output = m->output;
	ctx->scale = output->scale > 0.0f ? output->scale : 1.0f;
	ctx->transform = output->transform;
	ctx->so_x = m->area.x;
	ctx->so_y = m->area.y;
	tp_scene_trans_size(buf_w, buf_h, ctx->transform, &ctx->trans_width,
		&ctx->trans_height);
}

/* Paint scene into buf. rotate_damage advances the on-screen ring.
 * Snapshot path passes false and paints the whole buffer. */
static bool paint_to_buffer(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct tp_hw_buffer *buf,
	bool rotate_damage, bool software_cursors, struct tp_region *out_damage) {
	struct tp_hw_output *output = m->output;
	struct tp_scene_paint_ctx ctx;
	fill_paint_ctx(&ctx, m, buf->width, buf->height);

	struct tp_rect out_box;
	tp_scene_logical_viewport(&out_box, ctx.so_x, ctx.so_y, buf->width,
		buf->height, ctx.scale, ctx.transform);

	if (!collect_entries(st, m->server, &out_box))
		return false;


	struct tp_region buffer_damage;
	tp_region_init(&buffer_damage);
	if (rotate_damage) {
		tp_damage_ring_set_size(&st->damage, buf->width, buf->height);
		tp_damage_ring_rotate(&st->damage, buf, &buffer_damage);
		if (!add_feedback_pixels(st, &ctx, &buffer_damage, buf->width, buf->height)) {
			tp_region_fini(&buffer_damage);
			tp_damage_ring_add_whole(&st->damage);
			return false;
		}
	} else {
		/* Freeze snapshot: whole buffer, do not advance on-screen rings. */
		tp_region_union_rect(&buffer_damage, &buffer_damage, 0, 0,
			(unsigned)buf->width, (unsigned)buf->height);
	}

	struct tp_egl_render_pass *pass =
		tp_egl_begin_pass(m->server->renderer, buf);
	if (!pass) {
		log_commit_step_fail("begin buffer pass", output);
		if (rotate_damage)
			tp_damage_ring_add_whole(&st->damage);
		tp_region_fini(&buffer_damage);
		return false;
	}

	bool painted = paint_entries_culled(st, pass, m->server->renderer, output, &ctx,
		&buffer_damage, buf->width, buf->height, rotate_damage);
	if (painted && software_cursors && m->server && m->server->cursor &&
		tp_cursor_add_to_render_pass(m->server->cursor, pass, output, &buffer_damage) &&
		rotate_damage)
		tp_native_frame_sample_cursor(m);

	bool submitted = tp_egl_submit_pass(pass);
	if (!submitted || !painted) {
		log_commit_step_fail(painted ? "pass submit" : "prepare paint clips", output);
		if (rotate_damage) {
			tp_damage_ring_add_whole(&st->damage);
			if (!painted)
				tp_monitor_schedule_frame(m);
		}
		tp_region_fini(&buffer_damage);
		return false;
	}

	if (out_damage)
		tp_region_move(out_damage, &buffer_damage);
	tp_region_fini(&buffer_damage);
	return true;
}

/* Fullscreen direct scanout (P6 0.7.59): when the topmost entry is a single
 * fullscreen opaque client buffer matching the output geometry and transform,
 * and no software cursor or gamma change is pending, test and commit the
 * client buffer directly to KMS — zero swapchain acquire, zero EGL/GLES2
 * compositing (~1 GB/s memory bus traffic saved at 1080p60). On rejection
 * (cached in O(1) by KMS's negative FB poison addon), falls through cleanly. */
static bool try_direct_scanout(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct tp_hw_output_state *state,
	bool applying_gamma) {
	struct tp_hw_output *output = m->output;
	struct tp_server *s = m->server;
	if (applying_gamma || output->width <= 0 || output->height <= 0)
		return false;
	if (output->software_cursor_locks > 0 ||
			(s->cursor && tp_cursor_needs_software(s->cursor, output)))
		return false;

	struct tp_scene_paint_ctx ctx;
	fill_paint_ctx(&ctx, m, output->width, output->height);
	struct tp_rect out_box;
	tp_scene_logical_viewport(&out_box, ctx.so_x, ctx.so_y, output->width,
		output->height, ctx.scale, ctx.transform);

	if (!collect_entries(st, m->server, &out_box))
		return false;
	if (st->entry_len == 0)
		return false;

	/* Find topmost non-empty entry. */
	struct tp_scene_entry *top = NULL;
	int tw = 0, th = 0;
	for (size_t rev = st->entry_len; rev > 0; rev--) {
		struct tp_scene_entry *e = &st->entries[rev - 1];
		int w = 0, h = 0;
		tp_scene_node_wh(e->tp, &w, &h);
		if (w > 0 && h > 0) {
			top = e;
			tw = w;
			th = h;
			break;
		}
	}
	if (!top || tp_scene_node_kind(top->tp) != TP_SNODE_BUFFER)
		return false;
	if (tp_scene_node_opacity(top->tp) < 1.0f)
		return false;

	struct tp_rect dst = {.x = top->lx, .y = top->ly, .w = tw, .h = th};
	tp_scene_layout_to_buffer_box(&dst, ctx.so_x, ctx.so_y, ctx.scale,
		ctx.transform, ctx.trans_width, ctx.trans_height);
	if (dst.x != 0 || dst.y != 0 || dst.w != output->width ||
			dst.h != output->height)
		return false;

	enum tp_hw_output_transform tr = tp_transform_compose(
		tp_transform_invert(tp_scene_node_transform(top->tp)), ctx.transform);
	if (tr != WL_OUTPUT_TRANSFORM_NORMAL)
		return false;

	struct tp_hw_buffer *buffer = tp_scene_node_buffer(top->tp);
	if (!buffer)
		return false;
	struct tp_hw_buffer *scan_buf = buffer;
	if (scan_buf->width != output->width || scan_buf->height != output->height)
		return false;

	struct tp_frect src_box;
	tp_scene_buffer_source_box(top->tp, &src_box);
	if (!tp_frect_empty(&src_box) &&
			(src_box.x != 0.0 || src_box.y != 0.0 ||
			 src_box.w != (double)scan_buf->width ||
			 src_box.h != (double)scan_buf->height))
		return false;

	bool opaque = tp_hw_buffer_is_opaque(buffer);
	if (!opaque && (tp_scene_node_surface(top->tp) ||
			tp_scene_node_wire_surface(top->tp))) {
		struct tp_region rem;
		tp_region_init_rect(&rem, 0, 0, (unsigned)output->width,
			(unsigned)output->height);
		opaque = entry_opaque_cull(top, &ctx, &rem, &rem);
		tp_region_fini(&rem);
	}
	if (!opaque)
		return false;

	tp_hw_output_state_set_buffer(state, scan_buf);
	if (!tp_hw_output_test_state(output, state)) {
		state->committed &= ~TP_HW_OUTPUT_STATE_BUFFER;
		tp_hw_buffer_unlock(state->buffer);
		state->buffer = NULL;
		return false;
	}


	tp_native_frame_begin(m);
	tp_native_frame_sample(m, tp_scene_node_wire_surface(top->tp), true);
	if (!tp_gamma_commit_output(s, m, state, NULL)) {
		tp_native_frame_failed(m);
		state->committed &= ~TP_HW_OUTPUT_STATE_BUFFER;
		tp_hw_buffer_unlock(state->buffer);
		state->buffer = NULL;
		return false;
	}
	tp_damage_ring_add_whole(&st->damage);
	return true;
}

bool tp_scene_commit_output(struct tp_monitor *m) {
	if (!m || !m->output || !m->server || !m->server->renderer)
		return false;

	struct tp_hw_output *output = m->output;
	struct tp_scene_output_state *st = state_for(m);
	if (!st)
		return false;

	struct tp_server *s = m->server;
	bool applying_gamma = m->gamma_dirty ||
		(!m->native_client_gamma && m->gamma_serial != s->gamma_serial);

	if (!applying_gamma && !output->needs_frame &&
		!tp_region_not_empty(&st->damage.current))
		return true;

	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	if (try_direct_scanout(m, st, &state, applying_gamma)) {
		tp_hw_output_state_finish(&state);
		return true;
	}
	if (!tp_swapchain_configure_output(&st->swapchain, output,
			s->allocator, &state)) {
		log_commit_step_fail("configure swapchain", output);
		tp_hw_output_state_finish(&state);
		return false;
	}

	struct tp_hw_buffer *buf = tp_swapchain_acquire(&st->swapchain);
	if (!buf) {
		log_commit_step_fail("acquire swapchain buffer", output);
		tp_hw_output_state_finish(&state);
		return false;
	}

	struct tp_region buffer_damage;
	tp_region_init(&buffer_damage);
	tp_native_frame_begin(m);
	if (!paint_to_buffer(m, st, buf, true, true, &buffer_damage)) {
		tp_native_frame_failed(m);
		tp_damage_ring_add_whole(&st->damage);
		tp_hw_buffer_unlock(buf);
		tp_hw_output_state_finish(&state);
		tp_region_fini(&buffer_damage);
		return false;
	}

	tp_hw_output_state_set_buffer(&state, buf);
	bool ok = tp_gamma_commit_output(s, m, &state, &buffer_damage);
	if (!ok) {
		tp_native_frame_failed(m);
		log_commit_step_fail("commit output state", output);
		tp_damage_ring_add_whole(&st->damage);
	}

	tp_region_fini(&buffer_damage);
	tp_hw_buffer_unlock(buf);
	tp_hw_output_state_finish(&state);
	return ok;
}

struct tp_hw_buffer *tp_scene_render_to_swapchain(struct tp_monitor *m,
	struct tp_swapchain *swapchain, bool software_cursors) {
	if (!m || !m->output || !m->server || !m->server->renderer || !swapchain)
		return NULL;

	struct tp_scene_output_state *st = state_for(m);
	if (!st)
		return NULL;

	struct tp_hw_buffer *buf = tp_swapchain_acquire(swapchain);
	if (!buf)
		return NULL;

	if (!paint_to_buffer(m, st, buf, false, software_cursors, NULL)) {
		tp_hw_buffer_unlock(buf);
		return NULL;
	}

	/* Caller owns the lock; acquire already locked once. */
	return buf;
}

struct tree_paint {
	struct tp_egl_render_pass *pass;
	struct tp_hw_renderer *renderer;
	int origin_x, origin_y;
};

static void paint_tree_leaf(struct tp_scene_node *leaf, int lx, int ly, void *user) {
	struct tree_paint *p = user;
	int w = 0, h = 0;
	tp_scene_node_wh(leaf, &w, &h);
	if (w <= 0 || h <= 0)
		return;
	struct tp_hw_buffer *buffer = tp_scene_node_buffer(leaf);
	struct tp_hw_texture *tex = NULL;
	if (buffer) {
			tex = tp_scene_node_cached_texture(leaf, p->renderer);
	}
	if (!tex && tp_scene_node_kind(leaf) == TP_SNODE_RECT) {
		float color[4];
		tp_scene_rect_color(leaf, color);
		struct tp_region clip;
		tp_region_init_rect(&clip, lx - p->origin_x, ly - p->origin_y,
			(unsigned)w, (unsigned)h);
		tp_egl_add_rect(p->pass, &(struct tp_hw_render_rect_options){
			.box = {.x = lx - p->origin_x, .y = ly - p->origin_y,
				.width = w, .height = h},
			.color = {.r = color[0], .g = color[1], .b = color[2], .a = color[3]},
		}, &clip);
		tp_region_fini(&clip);
		return;
	}
	if (!tex)
		return;
	float alpha = tp_scene_node_opacity(leaf);
	struct tp_frect source;
	tp_scene_buffer_source_box(leaf, &source);
	struct tp_region clip;
	tp_region_init_rect(&clip, lx - p->origin_x, ly - p->origin_y,
		(unsigned)w, (unsigned)h);
	tp_egl_add_texture(p->pass, &(struct tp_hw_render_texture_options){
		.texture = tex,
		.src_box = {.x = source.x, .y = source.y, .width = source.w, .height = source.h},
		.dst_box = {.x = lx - p->origin_x, .y = ly - p->origin_y, .width = w, .height = h},
		.alpha = alpha < 1.0f ? &alpha : NULL,
		.transform = tp_transform_invert(tp_scene_node_transform(leaf)),
	}, &clip);
	tp_region_fini(&clip);
}

struct tp_hw_buffer *tp_scene_render_tree_to_swapchain(struct tp_server *server,
	struct tp_scene_node *root, struct tp_swapchain *swapchain) {
	if (!server || !server->renderer || !root || !swapchain)
		return NULL;
	struct tp_hw_buffer *buf = tp_swapchain_acquire(swapchain);
	if (!buf)
		return NULL;
	struct tp_egl_render_pass *pass =
		tp_egl_begin_pass(server->renderer, buf);
	if (!pass) {
		tp_hw_buffer_unlock(buf);
		return NULL;
	}
	struct tp_region full;
	tp_region_init_rect(&full, 0, 0, (unsigned)buf->width, (unsigned)buf->height);
	tp_egl_add_rect(pass, &(struct tp_hw_render_rect_options){
		.box = {.width = buf->width, .height = buf->height},
		.color = {.r = 0, .g = 0, .b = 0, .a = 1},
		.blend_mode = TP_HW_RENDER_BLEND_MODE_NONE,
	}, &full);
	tp_region_fini(&full);
	int ox = 0, oy = 0, px = 0, py = 0;
	tp_scene_node_coords(root, &ox, &oy);
	tp_scene_node_position(root, &px, &py);
	struct tree_paint paint = {
		.pass = pass, .renderer = server->renderer, .origin_x = ox, .origin_y = oy,
	};
	tp_scene_visit_node(root, ox - px, oy - py, paint_tree_leaf, &paint);
	if (!tp_egl_submit_pass(pass)) {
		tp_hw_buffer_unlock(buf);
		return NULL;
	}
	return buf;
}

void tp_scene_damage_cursor_box(struct tp_hw_output *output, const struct tp_rect *box) {
	struct tp_monitor *m = output->data;
	if (!m)
		return;
	struct tp_scene_output_state *st = find_output_state(m);
	if (st && damage_transformed_box(st, *box))
		tp_monitor_schedule_frame(m);
}

void tp_scene_damage_layout_box(struct tp_server *server, int x, int y,
	int w, int h) {
	if (!server || w <= 0 || h <= 0)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &server->monitors, link) {
		if (!m->output || !m->output->enabled || m->disabled)
			continue;
		if (server->output_layout &&
			!tp_output_layout_get(server->output_layout, m->output))
			continue;
		struct tp_rect box = {.x = x, .y = y, .w = w, .h = h};
		float scale = m->output->scale > 0.0f ? m->output->scale : 1.0f;
		int trans_w = 0, trans_h = 0;
		tp_scene_trans_size(m->output->width, m->output->height,
			m->output->transform, &trans_w, &trans_h);
		tp_scene_layout_to_buffer_box(&box, m->area.x, m->area.y, scale,
			m->output->transform, trans_w,
			trans_h);
		if (floorf(scale) != scale) {
			box.x -= 1;
			box.y -= 1;
			box.w += 2;
			box.h += 2;
		}
		struct tp_rect out_bounds = {
			.x = 0, .y = 0,
			.w = m->output->width, .h = m->output->height,
		};
		if (!tp_rect_intersection(&box, &box, &out_bounds))
			continue;
		struct tp_scene_output_state *st = state_for(m);
		if (st)
			tp_damage_ring_add_box(&st->damage, &box);
		tp_monitor_schedule_frame(m);
	}
}

struct tp_damage_ring *tp_scene_output_damage_ring(struct tp_monitor *m) {
	struct tp_scene_output_state *st = state_for(m);
	return st ? &st->damage : NULL;
}

struct tp_swapchain *tp_scene_output_swapchain(struct tp_monitor *m) {
	struct tp_scene_output_state *st = state_for(m);
	return st ? &st->swapchain : NULL;
}

void tp_scene_output_abandon(struct tp_monitor *m) {
	if (!m)
		return;
	if (!states_inited)
		return;
	struct tp_scene_output_state *st, *tmp;
	tp_list_for_each_safe(st, tmp, &scene_states, link) {
		if (st->monitor != m)
			continue;
		free_output_state(st);
		return;
	}
}

void tp_scene_damage_output(struct tp_monitor *m) {
	if (!m || !m->output || !m->output->enabled || m->disabled)
		return;
	struct tp_damage_ring *ring = tp_scene_output_damage_ring(m);
	if (ring)
		tp_damage_ring_add_whole(ring);
	tp_monitor_schedule_frame(m);
}
