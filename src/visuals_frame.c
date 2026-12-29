/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "visuals_private.h"

static void render_tp_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *user) {
	struct tp_leaf_paint *paint = user;
	const struct tp_frame_ctx *fc = paint->fc;
	if (paint->skip_borders && tp_fx_leaf_is_border(paint->skip_borders, leaf))
		return;

	int w = 0, h = 0;
	tp_scene_node_wh(leaf, &w, &h);
	if (tp_scene_node_kind(leaf) == TP_SNODE_RECT) {
		if (w <= 0 || h <= 0)
			return;
		double dlx = lx, dly = ly, dlw = w, dlh = h;
		tp_fx_xform_logical_rect(paint->xf, false, lx, ly, w, h, &dlx, &dly, &dlw,
			&dlh);
		float a = (paint->xf && paint->xf->enabled) ? paint->xf->alpha : 1.0f;
		float col[4];
		tp_scene_rect_color(leaf, col);
		col[0] *= a;
		col[1] *= a;
		col[2] *= a;
		col[3] *= a;
		float x0, y0, x1, y1;
		tp_fx_logical_rect_to_fb(fc, dlx, dly, dlw, dlh, &x0, &y0, &x1, &y1);
		tp_fx_draw_solid_rect(fc, x0, y0, x1, y1, col);
		return;
	}
	if (tp_scene_node_kind(leaf) != TP_SNODE_BUFFER)
		return;
	tp_fx_draw_tp_buffer(fc, leaf, lx, ly, paint->clip, paint->xf,
		paint->blur_backdrop, paint->popup_context);
}

static void render_tp_subtree(const struct tp_frame_ctx *fc,
	struct tp_scene_node *node, int parent_x, int parent_y,
	const struct tp_clip_box *clip, const struct tp_node_xform *xf,
	struct tp_client *skip_borders, bool blur_backdrop, bool popup_context) {
	struct tp_leaf_paint paint = {
		.fc = fc,
		.clip = clip,
		.xf = xf,
		.skip_borders = skip_borders,
		.blur_backdrop = blur_backdrop,
		.popup_context = popup_context,
	};
	tp_scene_visit_node(node, parent_x, parent_y, render_tp_leaf, &paint);
}

static void render_tp_client_tree(const struct tp_frame_ctx *fc,
	struct tp_client *c) {
	if (!c || !c->tp_tree || !tp_scene_node_enabled(c->tp_tree))
		return;
	int tree_x = 0, tree_y = 0;
	tp_scene_node_position(c->tp_tree, &tree_x, &tree_y);

	if (c->fullscreen) {
		render_tp_subtree(fc, c->tp_tree, 0, 0, NULL, NULL, NULL, false,
			false);
		return;
	}

	const struct tp_settings *cfg = &fc->s->settings;
	bool active = (fc->s->focused_client == c && !fc->s->locked);

	struct tp_anim_transform tr = {0};
	tp_visuals_anim_client_transform(fc->s, fc->v, c, fc->now_ms, &tr);
	struct tp_rect geom = tr.active ? tr.geom : c->geom;
	float alpha = tr.active ? tr.alpha : 1.0f;
	if (alpha <= 0.001f)
		return;

	float outer_r =
		tp_visuals_clamp_radius(cfg->corner_radius, geom.w, geom.h);
	int32_t border_w = c->content_geom.x - c->geom.x;
	if (border_w < 0)
		border_w = 0;
	struct tp_rect content_geom =
		tr.active ? tp_rect_inset(geom, border_w) : c->content_geom;

	const float *base_scol =
		active ? cfg->shadow_color : cfg->shadow_inactive_color;
	float scol[4] = {
		base_scol[0] * alpha,
		base_scol[1] * alpha,
		base_scol[2] * alpha,
		base_scol[3] * alpha,
	};
	tp_fx_draw_shadow(fc, geom, outer_r, scol);

	struct tp_clip_box clip = {0};
	float inner_r = tp_visuals_inner_radius(outer_r, border_w);
	float cx0 = 0.0f, cy0 = 0.0f, cx1 = 0.0f, cy1 = 0.0f;
	if (content_geom.w > 0 && content_geom.h > 0) {
		tp_fx_logical_rect_to_fb(fc, content_geom.x, content_geom.y, content_geom.w,
			content_geom.h, &cx0, &cy0, &cx1, &cy1);
		if (inner_r > 0.0f) {
			clip.enabled = true;
			clip.cx = 0.5f * (cx0 + cx1);
			clip.cy = 0.5f * (cy0 + cy1);
			clip.hw = 0.5f * (cx1 - cx0);
			clip.hh = 0.5f * (cy1 - cy0);
			clip.radius = inner_r * fc->scale;
		}
	}
	struct tp_node_xform xf = {
		.enabled = tr.active,
		.src = c->content_geom,
		.dst = content_geom,
		.alpha = alpha,
	};
	const struct tp_clip_box *clip_ptr = clip.enabled ? &clip : NULL;
	const struct tp_node_xform *xf_ptr = tr.active ? &xf : NULL;

	if (c->tp_content && tp_visuals_blur_active(cfg) && content_geom.w > 0 &&
		content_geom.h > 0 && tp_fx_fb_rect_visible(fc, cx0, cy0, cx1, cy1) &&
		tp_fx_surface_has_transparent_buffer(c->tp_content)) {
		tp_fx_apply_backdrop_blur(fc, cx0, cy0, cx1, cy1, clip_ptr);
	}

	/* Fill + content (rounded clip); skip the four border rects. Popups are
	 * sibling trees under tp_tree and stay unclipped / translation-only. */
	size_t n = tp_scene_node_child_count(c->tp_tree);
	for (size_t i = 0; i < n; i++) {
		struct tp_scene_node *child = tp_scene_node_child_at(c->tp_tree, i);
		if (!child || !tp_scene_node_enabled(child))
			continue;
		if (tp_fx_leaf_is_border(c, child))
			continue;
		if (child == c->tp_fill) {
			render_tp_subtree(fc, child, tree_x, tree_y, clip_ptr, xf_ptr,
				NULL, false, false);
			continue;
		}
		if (child == c->tp_content) {
			render_tp_subtree(fc, child, tree_x, tree_y, clip_ptr, xf_ptr,
				NULL, false, false);
			continue;
		}
		/* Popup sibling (or other chrome tree): no rounded clip. */
		render_tp_subtree(fc, child, tree_x, tree_y, NULL, xf_ptr, NULL, false,
			true);
	}

	const float *base_bcol =
		active ? cfg->border_color_focused : cfg->border_color_unfocused;
	if (border_w > 0 && base_bcol[3] > 0.0f) {
		float bcol[4] = {
			base_bcol[0] * alpha,
			base_bcol[1] * alpha,
			base_bcol[2] * alpha,
			base_bcol[3] * alpha,
		};
		tp_fx_draw_rounded_border(fc, geom, border_w, outer_r, bcol);
	}
}

struct tp_anchor_paint {
	const struct tp_frame_ctx *fc;
	int layer_idx;
	bool blur_panels;
	bool effects_layer;
};

static void render_anchored_root(struct tp_scene_node *root, int lx, int ly,
	void *user) {
	struct tp_anchor_paint *ctx = user;
	(void)lx;
	(void)ly;
	struct tp_client *client = tp_scene_node_data(root);
	if (ctx->effects_layer && client && root == client->tp_tree) {
		render_tp_client_tree(ctx->fc, client);
		return;
	}
	/* Presentation copies share client data but are not the primary tree;
	 * paint their cropped leaves without re-running window effects. */
	render_tp_subtree(ctx->fc, root, 0, 0, NULL, NULL, NULL, ctx->blur_panels,
		false);
}

static void render_anchored(const struct tp_frame_ctx *fc, int layer,
	enum tp_scene_anchor anchor, bool effects_layer, bool blur_panels) {
	struct tp_anchor_paint ctx = {
		.fc = fc,
		.layer_idx = layer,
		.blur_panels = blur_panels,
		.effects_layer = effects_layer,
	};
	tp_scene_visit_anchored_roots(fc->s, layer, anchor, render_anchored_root,
		&ctx);
}

static void draw_layer_ghosts(const struct tp_frame_ctx *fc, int layer_idx) {
	for (int i = 0; i < TP_CLOSE_GHOST_MAX; i++) {
		const struct tp_close_ghost *g = &fc->v->close_ghosts[i];
		if (g->in_use && g->mon == fc->m && g->layer == layer_idx)
			tp_fx_draw_close_ghost(fc, g);
	}
}

static void render_layer(const struct tp_frame_ctx *fc, int layer_idx) {
	if (!fc->s->layer_enabled[layer_idx])
		return;
	bool effects_layer =
		(layer_idx == TP_LAYER_TILE || layer_idx == TP_LAYER_FLOAT);
	bool blur_panel_layer =
		tp_visuals_blur_active(&fc->s->settings) &&
		fc->s->settings.blur_panels &&
		(layer_idx == TP_LAYER_BOTTOM || layer_idx == TP_LAYER_TOP ||
		 layer_idx == TP_LAYER_OVERLAY);

	render_anchored(fc, layer_idx, TP_SCENE_ANCHOR_BEFORE, false, false);
	render_anchored(fc, layer_idx, TP_SCENE_ANCHOR_AFTER, effects_layer,
		blur_panel_layer);
	draw_layer_ghosts(fc, layer_idx);
}

/* ---- Public API ---- */

bool tp_visuals_init(struct tp_server *s) {
	if (!s)
		return false;
	struct tp_visuals *v = calloc(1, sizeof(*v));
	if (!v)
		return false;
	v->battery_override = -1;
	s->visuals = v;
	return true;
}

void tp_visuals_reset_renderer(struct tp_server *s) {
	if (!s || !s->visuals)
		return;
	struct tp_visuals *v = s->visuals;
	if (v->gl_ready && s->renderer && tp_renderer_is_gl2(s->renderer)) {
		struct tp_egl_saved saved;
		if (tp_visuals_egl_enter(s, &saved)) {
			tp_fx_destroy_gl_programs(v);
			tp_visuals_egl_leave(s, &saved);
		}
	}
	memset(v->client_anims, 0, sizeof(v->client_anims));
	memset(v->close_ghosts, 0, sizeof(v->close_ghosts));
	memset(v->tag_anims, 0, sizeof(v->tag_anims));
	v->tex_2d.id = 0;
	v->tex_ext.id = 0;
	v->rect.id = 0;
	v->shadow.id = 0;
	v->blur_down.id = 0;
	v->blur_up.id = 0;
	memset(v->blur_fbo, 0, sizeof(v->blur_fbo));
	memset(v->blur_tex, 0, sizeof(v->blur_tex));
	memset(v->blur_w, 0, sizeof(v->blur_w));
	memset(v->blur_h, 0, sizeof(v->blur_h));
	v->blur_levels = 0;
	v->blur_fb_w = 0;
	v->blur_fb_h = 0;
	v->gl_ready = false;
	v->gl_failed = false;
	v->fallback_warned = false;
}

void tp_visuals_finish(struct tp_server *s) {
	if (!s || !s->visuals)
		return;
	tp_visuals_reset_renderer(s);
	free(s->visuals);
	s->visuals = NULL;
}

void tp_visuals_damage_all(struct tp_server *s) {
	if (!s)
		return;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link)
		tp_scene_damage_output(m);
}

bool tp_visuals_needs_render(const struct tp_server *s) {
	if (!s)
		return false;
	if (tp_visuals_enabled(&s->settings))
		return true;
	if (s->visuals && tp_visuals_anim_count(s->visuals) > 0)
		return true;
	return false;
}

void tp_visuals_note_plain_frame(struct tp_server *s) {
	if (s && s->visuals)
		s->visuals->frames_plain++;
}

void tp_visuals_get_stats(const struct tp_server *s,
						  struct tp_visuals_stats *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!s)
		return;
	out->gles2 = s->renderer && tp_renderer_is_gl2(s->renderer);
	if (s->visuals) {
		uint64_t now_ms = tp_visuals_now_ms();
		out->on_battery = tp_visuals_is_on_battery(s->visuals, now_ms, false);
		out->animations_active =
			tp_visuals_anim_allowed(&s->settings, out->on_battery);
		out->active_animations = tp_visuals_anim_count(s->visuals);
		out->blur_ops = s->visuals->blur_ops;
		out->frames_visual = s->visuals->frames_visual;
		out->frames_plain = s->visuals->frames_plain;
	} else {
		out->animations_active = tp_visuals_anim_allowed(&s->settings, false);
	}
	out->active =
		tp_visuals_enabled(&s->settings) || out->active_animations > 0;
}

bool tp_visuals_commit_output(struct tp_server *s, struct tp_monitor *m) {
	if (!s || !m || !m->output || !s->visuals || !s->renderer)
		return false;
	struct tp_visuals *v = s->visuals;

	if (!tp_renderer_is_gl2(s->renderer)) {
		if (!v->fallback_warned) {
			tam_log_info("visuals: renderer is not GLES2; using plain scene path");
			v->fallback_warned = true;
		}
		return false;
	}
	if (m->output->transform != WL_OUTPUT_TRANSFORM_NORMAL)
		return false;

	uint64_t now_ms = tp_visuals_now_ms();
	bool anim_on_m = tp_visuals_anim_has_active_on_monitor(v, m);
	struct tp_damage_ring *ring = tp_scene_output_damage_ring(m);
	if (!ring)
		return false;

	/* Idle desktop: draw no frames when the output has no pending damage. */
	if (!m->output->needs_frame && !anim_on_m)
		return true;

	if (anim_on_m)
		tp_damage_ring_add_whole(ring);

	struct tp_swapchain *swapchain = tp_scene_output_swapchain(m);
	if (!swapchain)
		return false;
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	if (!tp_swapchain_configure_output(swapchain, m->output,
			s->allocator, &state)) {
		tp_hw_output_state_finish(&state);
		return false;
	}

	struct tp_hw_buffer *buf = tp_swapchain_acquire(swapchain);
	if (!buf) {
		tp_hw_output_state_finish(&state);
		return false;
	}

	float scale = m->output->scale > 0.0f ? m->output->scale : 1.0f;
	struct tp_rect fb_bounds = {0, 0, buf->width, buf->height};
	int32_t pad_px =
		(int32_t)ceilf((float)tp_visuals_effect_pad(&s->settings) * scale);

	struct tp_region buffer_damage;
	struct tp_region output_damage;
	tp_region_init(&buffer_damage);
	tp_region_init(&output_damage);

	struct tp_rect render_damage = fb_bounds;
	bool need_draw = true;

	{
		tp_damage_ring_set_size(ring, buf->width, buf->height);
		if (!tp_region_intersect_rect(&output_damage, &ring->current, 0, 0,
				buf->width, buf->height))
			tp_region_reset(&output_damage, &(struct tp_box32){0, 0, buf->width, buf->height});
		tp_damage_ring_rotate(ring, buf, &buffer_damage);
		if (!tp_region_not_empty(&buffer_damage)) {
			need_draw = false;
			render_damage = (struct tp_rect){0, 0, 0, 0};
		} else {
			const struct tp_box32 *ext = tp_region_extents(&buffer_damage);
			struct tp_rect raw = {
				.x = ext->x1,
				.y = ext->y1,
				.w = ext->x2 - ext->x1,
				.h = ext->y2 - ext->y1,
			};
			render_damage = tp_visuals_damage_expand(raw, pad_px, fb_bounds);
			if (render_damage.w <= 0 || render_damage.h <= 0)
				need_draw = false;
		}
		if (tp_region_not_empty(&output_damage) && pad_px > 0) {
			const struct tp_box32 *oext = tp_region_extents(&output_damage);
			struct tp_rect oexp = tp_visuals_damage_expand(
				(struct tp_rect){oext->x1, oext->y1, oext->x2 - oext->x1,
								 oext->y2 - oext->y1},
				pad_px, fb_bounds);
			tp_region_reset(&output_damage,
								  &(struct tp_box32){oexp.x, oexp.y,
													oexp.x + oexp.w,
													oexp.y + oexp.h});
		}
	}

	tp_native_frame_begin(m);
	if (need_draw) {
		struct tp_egl_saved saved;
		if (!tp_visuals_egl_enter(s, &saved)) {
			tp_damage_ring_add_whole(ring);
			tp_region_fini(&buffer_damage);
			tp_region_fini(&output_damage);
			tp_hw_buffer_unlock(buf);
			tp_hw_output_state_finish(&state);
			tp_native_frame_failed(m);
			return false;
		}

		if (!tp_visuals_ensure_gl_ready(s, v)) {
			tp_visuals_egl_leave(s, &saved);
			tp_damage_ring_add_whole(ring);
			tp_region_fini(&buffer_damage);
			tp_region_fini(&output_damage);
			tp_hw_buffer_unlock(buf);
			tp_hw_output_state_finish(&state);
			tp_native_frame_failed(m);
			return false;
		}

		if (!tp_visuals_blur_active(&s->settings) && v->blur_levels > 0)
			tp_fx_destroy_blur_fbos(v);

		GLuint fbo = tp_renderer_get_buffer_fbo(s->renderer, buf);
		if (!fbo) {
			tp_visuals_egl_leave(s, &saved);
			tp_damage_ring_add_whole(ring);
			tp_region_fini(&buffer_damage);
			tp_region_fini(&output_damage);
			tp_hw_buffer_unlock(buf);
			tp_hw_output_state_finish(&state);
			tp_native_frame_failed(m);
			return false;
		}

		struct tp_frame_ctx fc = {
			.s = s,
			.m = m,
			.v = v,
			.fbo = fbo,
			.fb_w = buf->width,
			.fb_h = buf->height,
			.scale = scale,
			.damage = render_damage,
			.has_damage = true,
			.now_ms = now_ms,
		};

		tp_fx_restore_frame_state(&fc);
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);

		for (int i = 0; i < TP_LAYER_COUNT; i++)
			render_layer(&fc, i);

		glDisable(GL_SCISSOR_TEST);
		glUseProgram(0);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glFlush();

		tp_visuals_egl_leave(s, &saved);
	}

	/* Direct-GL draws bypass pass submit, so on the tam renderer a
	 * data-pointer (SHM) target would present stale pixels: flush
	 * its GL texture back to the buffer now. DMABUF is unaffected. */
	if (need_draw && !tp_renderer_readback_buffer(s->renderer, buf)) {
		tam_log_error("visuals: SHM target readback failed");
		tp_native_frame_failed(m);
		tp_damage_ring_add_whole(ring);
	}

	/* Draw software cursors (if any) on top using wlroots' buffer pass. */
	if (tp_region_not_empty(&buffer_damage) && s->cursor) {
		struct tp_egl_render_pass *pass =
			tp_egl_begin_pass(s->renderer, buf);
		if (pass) {
			bool cursor = tp_cursor_add_to_render_pass(s->cursor, pass,
				m->output, &buffer_damage);
			if (!tp_egl_submit_pass(pass))
				tp_damage_ring_add_whole(ring);
			else if (cursor)
				tp_native_frame_sample_cursor(m);
		}
	}

	tp_hw_output_state_set_buffer(&state, buf);
	bool ok = tp_gamma_commit_output(s, m, &state, &output_damage);
	if (!ok) {
		tp_native_frame_failed(m);
		tp_damage_ring_add_whole(ring);
	}

	tp_region_fini(&buffer_damage);
	tp_region_fini(&output_damage);
	tp_hw_buffer_unlock(buf);
	tp_hw_output_state_finish(&state);

	if (ok) {
		v->frames_visual++;
		if (anim_on_m && tp_visuals_anim_prune_monitor(s, v, m, now_ms))
			tp_monitor_schedule_frame(m);
	}
	return ok;
}
