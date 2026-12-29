/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "scene_private.h"

static void *grow_array(void *items, size_t *capacity, size_t need, size_t size) {
	size_t cap = *capacity ? *capacity : 16;
	while (cap < need) {
		if (cap > SIZE_MAX / 2)
			return NULL;
		cap *= 2;
	}
	if (cap > SIZE_MAX / size)
		return NULL;
	void *grown = realloc(items, cap * size);
	if (grown)
		*capacity = cap;
	return grown;
}

static bool ensure_entries(struct tp_scene_output_state *st, size_t need) {
	if (need <= st->entry_cap)
		return true;
	struct tp_scene_entry *e = grow_array(st->entries, &st->entry_cap, need, sizeof(*e));
	if (!e)
		return false;
	st->entries = e;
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
bool tp_paint_collect_entries(struct tp_scene_output_state *st,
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
	struct tp_scene_paint_item *p = grow_array(st->items, &st->items_cap, need, sizeof(*p));
	if (!p)
		return false;
	st->items = p;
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

bool tp_paint_entry_opaque_cull(const struct tp_scene_entry *e,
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
				it->blend_none = tp_paint_entry_opaque_cull(e, ctx, &it->clip, remaining);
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

void tp_paint_fill_paint_ctx(struct tp_scene_paint_ctx *ctx,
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
bool tp_paint_paint_to_buffer(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct tp_hw_buffer *buf,
	bool rotate_damage, bool software_cursors, struct tp_region *out_damage) {
	struct tp_hw_output *output = m->output;
	struct tp_scene_paint_ctx ctx;
	tp_paint_fill_paint_ctx(&ctx, m, buf->width, buf->height);

	struct tp_rect out_box;
	tp_scene_logical_viewport(&out_box, ctx.so_x, ctx.so_y, buf->width,
		buf->height, ctx.scale, ctx.transform);

	if (!tp_paint_collect_entries(st, m->server, &out_box))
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
		tp_paint_log_commit_step_fail("begin buffer pass", output);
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
		tp_paint_log_commit_step_fail(painted ? "pass submit" : "prepare paint clips", output);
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
