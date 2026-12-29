/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "visuals_private.h"

void tp_fx_logical_rect_to_fb(const struct tp_frame_ctx *fc, double lx,
							   double ly, double lw, double lh, float *x0,
							   float *y0, float *x1, float *y1) {
	*x0 = (float)((lx - (double)fc->m->area.x) * (double)fc->scale);
	*y0 = (float)((ly - (double)fc->m->area.y) * (double)fc->scale);
	*x1 = (float)((lx + lw - (double)fc->m->area.x) * (double)fc->scale);
	*y1 = (float)((ly + lh - (double)fc->m->area.y) * (double)fc->scale);
}

static void quad_ndc(const struct tp_frame_ctx *fc, float x0, float y0,
					 float x1, float y1, GLfloat out[8]) {
	float nx0 = (2.0f * x0 / (float)fc->fb_w) - 1.0f;
	float ny0 = (2.0f * y0 / (float)fc->fb_h) - 1.0f;
	float nx1 = (2.0f * x1 / (float)fc->fb_w) - 1.0f;
	float ny1 = (2.0f * y1 / (float)fc->fb_h) - 1.0f;
	out[0] = nx0;
	out[1] = ny0;
	out[2] = nx1;
	out[3] = ny0;
	out[4] = nx0;
	out[5] = ny1;
	out[6] = nx1;
	out[7] = ny1;
}

/* ---- Primitive draw calls ---- */

bool tp_fx_fb_rect_visible(const struct tp_frame_ctx *fc, float x0, float y0,
							float x1, float y1) {
	if (x1 <= x0 || y1 <= y0)
		return false;
	if (x1 <= 0.0f || y1 <= 0.0f || x0 >= (float)fc->fb_w ||
		y0 >= (float)fc->fb_h)
		return false;
	if (fc->has_damage) {
		float dx0 = (float)fc->damage.x;
		float dy0 = (float)fc->damage.y;
		float dx1 = (float)(fc->damage.x + fc->damage.w);
		float dy1 = (float)(fc->damage.y + fc->damage.h);
		if (x1 <= dx0 || y1 <= dy0 || x0 >= dx1 || y0 >= dy1)
			return false;
	}
	return true;
}

void tp_fx_restore_frame_state(const struct tp_frame_ctx *fc) {
	glBindFramebuffer(GL_FRAMEBUFFER, fc->fbo);
	glViewport(0, 0, fc->fb_w, fc->fb_h);
	if (fc->has_damage) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(fc->damage.x, fc->damage.y, fc->damage.w, fc->damage.h);
	} else {
		glDisable(GL_SCISSOR_TEST);
	}
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

static bool tp_buffer_is_transparent(struct tp_scene_node *leaf, int dw,
	int dh) {
	if (!leaf || dw <= 0 || dh <= 0)
		return false;
	if (tp_scene_node_opacity(leaf) < 0.999f)
		return true;
	if (tp_scene_node_buffer(leaf) && tp_hw_buffer_is_opaque(tp_scene_node_buffer(leaf)))
		return false;
	struct tp_wire_surface *wire = tp_scene_node_wire_surface(leaf);
	const struct tp_wire_surface_state *state =
		wire ? tp_wire_surface_current(wire) : NULL;
	struct tp_box32 bounds = {0, 0, dw, dh};
	if (state)
		return !state->opaque ||
			tp_region_contains_rectangle(state->opaque, &bounds) != TP_REGION_IN;
	/* Legacy fixture leaves without a wire surface: treat as transparent. */
	return tp_scene_node_surface(leaf) != NULL;
}

bool tp_fx_surface_has_transparent_buffer(struct tp_scene_node *surface) {
	if (!surface || !tp_scene_node_enabled(surface))
		return false;
	if (tp_scene_node_kind(surface) == TP_SNODE_TREE) {
		for (size_t i = 0; i < tp_scene_node_child_count(surface); i++)
			if (tp_fx_surface_has_transparent_buffer(tp_scene_node_child_at(surface, i)))
				return true;
		return false;
	}
	if (tp_scene_node_kind(surface) == TP_SNODE_BUFFER) {
		int w = 0, h = 0;
		tp_scene_node_wh(surface, &w, &h);
		return tp_scene_node_buffer(surface) && tp_buffer_is_transparent(surface, w, h);
	}
	size_t n = tp_scene_surface_interior_count(surface);
	for (size_t i = 0; i < n; i++) {
		struct tp_scene_node *leaf = tp_scene_surface_interior_at(surface, i);
		if (!leaf || !tp_scene_node_enabled(leaf))
			continue;
		if (tp_scene_node_kind(leaf) != TP_SNODE_BUFFER)
			continue;
		int dw = 0, dh = 0;
		tp_scene_node_wh(leaf, &dw, &dh);
		if (dw <= 0 || dh <= 0) {
			struct tp_hw_buffer *buf = tp_scene_node_buffer(leaf);
			if (buf) {
				dw = buf->width;
				dh = buf->height;
			}
		}
		if (tp_buffer_is_transparent(leaf, dw, dh))
			return true;
	}
	return false;
}

bool tp_fx_leaf_is_border(struct tp_client *c, struct tp_scene_node *leaf) {
	if (!c || !leaf)
		return false;
	for (size_t i = 0; i < 4; i++) {
		if (c->tp_border[i] == leaf)
			return true;
	}
	return false;
}


static void run_blur_pass(const struct tp_blur_prog *prog, GLuint dst_fbo,
						  int dst_w, int dst_h, GLuint src_tex, int src_w,
						  int src_h, int src_cap_w, int src_cap_h,
						  float offset) {
	static const GLfloat full_pos[8] = {
		-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f,
	};
	float u1 = (float)src_w / (float)src_cap_w;
	float v1 = (float)src_h / (float)src_cap_h;
	GLfloat uv[8] = {0.0f, 0.0f, u1, 0.0f, 0.0f, v1, u1, v1};
	float uv_max_x = ((float)src_w - 0.5f) / (float)src_cap_w;
	float uv_max_y = ((float)src_h - 0.5f) / (float)src_cap_h;
	if (uv_max_x < 0.0f)
		uv_max_x = 0.0f;
	if (uv_max_y < 0.0f)
		uv_max_y = 0.0f;

	glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
	glViewport(0, 0, dst_w, dst_h);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, src_tex);

	glUseProgram(prog->id);
	glUniform1i(prog->u_tex, 0);
	glUniform2f(prog->u_halfpixel, 0.5f / (float)src_cap_w,
				0.5f / (float)src_cap_h);
	glUniform1f(prog->u_offset, offset);
	glUniform2f(prog->u_uv_max, uv_max_x, uv_max_y);

	glVertexAttribPointer((GLuint)prog->a_pos, 2, GL_FLOAT, GL_FALSE, 0,
						  full_pos);
	glEnableVertexAttribArray((GLuint)prog->a_pos);
	glVertexAttribPointer((GLuint)prog->a_uv, 2, GL_FLOAT, GL_FALSE, 0, uv);
	glEnableVertexAttribArray((GLuint)prog->a_uv);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray((GLuint)prog->a_uv);
	glDisableVertexAttribArray((GLuint)prog->a_pos);
}

void tp_fx_apply_backdrop_blur(const struct tp_frame_ctx *fc, float x0,
								float y0, float x1, float y1,
								const struct tp_clip_box *clip) {
	const struct tp_settings *cfg = &fc->s->settings;
	struct tp_visuals *v = fc->v;
	if (!tp_visuals_blur_active(cfg) || !v->blur_down.id || !v->blur_up.id)
		return;

	struct tp_rect bounds = {0, 0, fc->fb_w, fc->fb_h};
	int32_t rx0 = (int32_t)floorf(x0);
	int32_t ry0 = (int32_t)floorf(y0);
	int32_t rx1 = (int32_t)ceilf(x1);
	int32_t ry1 = (int32_t)ceilf(y1);
	struct tp_rect dst_rect = tp_visuals_rect_intersect(
		(struct tp_rect){rx0, ry0, rx1 - rx0, ry1 - ry0}, bounds);
	if (fc->has_damage)
		dst_rect = tp_visuals_rect_intersect(dst_rect, fc->damage);
	if (dst_rect.w <= 0 || dst_rect.h <= 0)
		return;

	int32_t pad_px = (int32_t)ceilf(
		(float)tp_visuals_blur_expand(cfg->blur_radius, cfg->blur_passes) *
		fc->scale);
	struct tp_rect src_rect =
		tp_visuals_damage_expand(dst_rect, pad_px, bounds);
	if (src_rect.w <= 0 || src_rect.h <= 0)
		return;

	int passes = cfg->blur_passes;
	if (passes < 1)
		passes = 1;
	if (passes >= TP_BLUR_MAX_LEVELS)
		passes = TP_BLUR_MAX_LEVELS - 1;

	if (!tp_fx_ensure_blur_fbos(v, fc->fb_w, fc->fb_h, passes)) {
		tp_fx_restore_frame_state(fc);
		return;
	}

	/* Copy the current backdrop region from fc->fbo into level 0. */
	glBindFramebuffer(GL_FRAMEBUFFER, fc->fbo);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, v->blur_tex[0]);
	glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, src_rect.x, src_rect.y,
						src_rect.w, src_rect.h);

	int rw[TP_BLUR_MAX_LEVELS];
	int rh[TP_BLUR_MAX_LEVELS];
	rw[0] = src_rect.w;
	rh[0] = src_rect.h;
	for (int i = 1; i <= passes; i++) {
		rw[i] = rw[i - 1] > 1 ? (rw[i - 1] + 1) / 2 : 1;
		rh[i] = rh[i - 1] > 1 ? (rh[i - 1] + 1) / 2 : 1;
	}

	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_BLEND);

	float offset =
		tp_visuals_blur_offset(cfg->blur_radius, passes, fc->scale);

	/* Dual-Kawase downsample passes: 0 -> 1 -> ... -> passes. */
	for (int i = 0; i < passes; i++) {
		run_blur_pass(&v->blur_down, v->blur_fbo[i + 1], rw[i + 1], rh[i + 1],
					  v->blur_tex[i], rw[i], rh[i], v->blur_w[i], v->blur_h[i],
					  offset);
	}
	/* Dual-Kawase upsample passes: passes -> ... -> 1 -> 0. */
	for (int i = passes; i > 0; i--) {
		run_blur_pass(&v->blur_up, v->blur_fbo[i - 1], rw[i - 1], rh[i - 1],
					  v->blur_tex[i], rw[i], rh[i], v->blur_w[i], v->blur_h[i],
					  offset);
	}

	/* Composite blurred backdrop back onto fc->fbo over dst_rect. */
	tp_fx_restore_frame_state(fc);
	bool apply_clip = clip && clip->enabled && clip->radius > 0.0f;
	if (!apply_clip)
		glDisable(GL_BLEND);

	float bx0 = (float)dst_rect.x;
	float by0 = (float)dst_rect.y;
	float bx1 = (float)(dst_rect.x + dst_rect.w);
	float by1 = (float)(dst_rect.y + dst_rect.h);
	float u0 = (float)(dst_rect.x - src_rect.x) / (float)v->blur_w[0];
	float v0 = (float)(dst_rect.y - src_rect.y) / (float)v->blur_h[0];
	float u1 =
		(float)(dst_rect.x + dst_rect.w - src_rect.x) / (float)v->blur_w[0];
	float v1 =
		(float)(dst_rect.y + dst_rect.h - src_rect.y) / (float)v->blur_h[0];

	GLfloat pos[8];
	quad_ndc(fc, bx0, by0, bx1, by1, pos);
	GLfloat uv[8] = {u0, v0, u1, v0, u0, v1, u1, v1};

	const struct tp_tex_prog *p = &v->tex_2d;
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, v->blur_tex[0]);
	glUseProgram(p->id);
	glUniform1i(p->u_tex, 0);
	glUniform1f(p->u_alpha, 1.0f);
	if (apply_clip) {
		glUniform1f(p->u_clip_enabled, 1.0f);
		glUniform2f(p->u_clip_center, clip->cx, clip->cy);
		glUniform2f(p->u_clip_half, clip->hw, clip->hh);
		glUniform1f(p->u_clip_radius, clip->radius);
	} else {
		glUniform1f(p->u_clip_enabled, 0.0f);
	}
	glVertexAttribPointer((GLuint)p->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray((GLuint)p->a_pos);
	glVertexAttribPointer((GLuint)p->a_uv, 2, GL_FLOAT, GL_FALSE, 0, uv);
	glEnableVertexAttribArray((GLuint)p->a_uv);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray((GLuint)p->a_uv);
	glDisableVertexAttribArray((GLuint)p->a_pos);
	glBindTexture(GL_TEXTURE_2D, 0);

	if (!apply_clip) {
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	}
	v->blur_ops++;
}

void tp_fx_draw_solid_rect(const struct tp_frame_ctx *fc, float x0, float y0,
							float x1, float y1, const float col[4]) {
	if (!tp_fx_fb_rect_visible(fc, x0, y0, x1, y1) || col[3] <= 0.0f)
		return;
	const struct tp_rect_prog *p = &fc->v->rect;
	GLfloat pos[8];
	quad_ndc(fc, x0, y0, x1, y1, pos);

	glUseProgram(p->id);
	glUniform4fv(p->u_color, 1, col);
	glUniform1f(p->u_ring_enabled, 0.0f);
	glVertexAttribPointer((GLuint)p->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray((GLuint)p->a_pos);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray((GLuint)p->a_pos);
}

void tp_fx_draw_rounded_border(const struct tp_frame_ctx *fc,
								struct tp_rect geom, int32_t border_w,
								float outer_r_logical, const float col[4]) {
	if (border_w <= 0 || col[3] <= 0.0f || geom.w <= 0 || geom.h <= 0)
		return;
	float x0, y0, x1, y1;
	tp_fx_logical_rect_to_fb(fc, geom.x, geom.y, geom.w, geom.h, &x0, &y0, &x1, &y1);
	if (!tp_fx_fb_rect_visible(fc, x0, y0, x1, y1))
		return;

	float cx = 0.5f * (x0 + x1);
	float cy = 0.5f * (y0 + y1);
	float ohw = 0.5f * (x1 - x0);
	float ohh = 0.5f * (y1 - y0);
	float bw_px = (float)border_w * fc->scale;
	float ihw = ohw - bw_px;
	float ihh = ohh - bw_px;
	if (ihw < 0.0f)
		ihw = 0.0f;
	if (ihh < 0.0f)
		ihh = 0.0f;
	float or_px = outer_r_logical * fc->scale;
	float ir_px = tp_visuals_inner_radius(outer_r_logical, border_w) * fc->scale;

	const struct tp_rect_prog *p = &fc->v->rect;
	GLfloat pos[8];
	quad_ndc(fc, x0, y0, x1, y1, pos);

	glUseProgram(p->id);
	glUniform4fv(p->u_color, 1, col);
	glUniform1f(p->u_ring_enabled, 1.0f);
	glUniform2f(p->u_center, cx, cy);
	glUniform2f(p->u_outer_half, ohw, ohh);
	glUniform1f(p->u_outer_radius, or_px);
	glUniform2f(p->u_inner_half, ihw, ihh);
	glUniform1f(p->u_inner_radius, ir_px);
	glVertexAttribPointer((GLuint)p->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray((GLuint)p->a_pos);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray((GLuint)p->a_pos);
}

void tp_fx_draw_shadow(const struct tp_frame_ctx *fc, struct tp_rect win,
						float radius_logical, const float col[4]) {
	const struct tp_settings *cfg = &fc->s->settings;
	if (!cfg->shadow_enabled || cfg->shadow_radius <= 0 || col[3] <= 0.0f)
		return;
	struct tp_rect sbox = tp_visuals_shadow_box(
		win, cfg->shadow_radius, cfg->shadow_offset_x, cfg->shadow_offset_y);
	float x0, y0, x1, y1;
	tp_fx_logical_rect_to_fb(fc, sbox.x, sbox.y, sbox.w, sbox.h, &x0, &y0, &x1, &y1);
	if (!tp_fx_fb_rect_visible(fc, x0, y0, x1, y1))
		return;

	float wx0, wy0, wx1, wy1;
	tp_fx_logical_rect_to_fb(fc, (double)win.x + cfg->shadow_offset_x,
					   (double)win.y + cfg->shadow_offset_y, win.w, win.h,
					   &wx0, &wy0, &wx1, &wy1);

	const struct tp_shadow_prog *p = &fc->v->shadow;
	GLfloat pos[8];
	quad_ndc(fc, x0, y0, x1, y1, pos);

	glUseProgram(p->id);
	glUniform4fv(p->u_color, 1, col);
	glUniform2f(p->u_center, 0.5f * (wx0 + wx1), 0.5f * (wy0 + wy1));
	glUniform2f(p->u_half, 0.5f * (wx1 - wx0), 0.5f * (wy1 - wy0));
	glUniform1f(p->u_radius, radius_logical * fc->scale);
	glUniform1f(p->u_blur, (float)cfg->shadow_radius * fc->scale);
	glVertexAttribPointer((GLuint)p->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray((GLuint)p->a_pos);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	glDisableVertexAttribArray((GLuint)p->a_pos);
}

void tp_fx_xform_logical_rect(const struct tp_node_xform *xf, bool is_popup,
							   double lx, double ly, double lw, double lh,
							   double *ox, double *oy, double *ow, double *oh) {
	if (!xf || !xf->enabled || xf->src.w <= 0 || xf->src.h <= 0) {
		*ox = lx;
		*oy = ly;
		*ow = lw;
		*oh = lh;
		return;
	}
	if (is_popup) {
		*ox = lx + (double)(xf->dst.x - xf->src.x);
		*oy = ly + (double)(xf->dst.y - xf->src.y);
		*ow = lw;
		*oh = lh;
		return;
	}
	double sx = (double)xf->dst.w / (double)xf->src.w;
	double sy = (double)xf->dst.h / (double)xf->src.h;
	*ox = (double)xf->dst.x + (lx - (double)xf->src.x) * sx;
	*oy = (double)xf->dst.y + (ly - (double)xf->src.y) * sy;
	*ow = lw * sx;
	*oh = lh * sy;
}

/* ---- Scene traversal ---- */

void tp_fx_draw_close_ghost(const struct tp_frame_ctx *fc,
							 const struct tp_close_ghost *g) {
	if (!g || !g->in_use || !g->tex || g->mon != fc->m)
		return;
	const struct tp_settings *cfg = &fc->s->settings;
	float p = tp_visuals_anim_progress(g->start_ms, fc->now_ms, g->duration_ms);
	float e = tp_visuals_anim_ease(cfg->animation_curve, p);
	float alpha = 1.0f - e;
	if (alpha <= 0.001f)
		return;
	float scale = 1.0f - 0.10f * e;
	struct tp_rect geom = tp_visuals_rect_scale_center(g->geom, scale);
	struct tp_rect content = tp_rect_inset(geom, g->border_w);
	if (content.w <= 0 || content.h <= 0)
		return;

	float outer_r = tp_visuals_clamp_radius(cfg->corner_radius, geom.w, geom.h);
	float scol[4] = {
		g->shadow_color[0] * alpha,
		g->shadow_color[1] * alpha,
		g->shadow_color[2] * alpha,
		g->shadow_color[3] * alpha,
	};
	tp_fx_draw_shadow(fc, geom, outer_r, scol);

	float cx0, cy0, cx1, cy1;
	tp_fx_logical_rect_to_fb(fc, content.x, content.y, content.w, content.h, &cx0,
					   &cy0, &cx1, &cy1);
	if (tp_fx_fb_rect_visible(fc, cx0, cy0, cx1, cy1)) {
		float inner_r = tp_visuals_inner_radius(outer_r, g->border_w);
		const struct tp_tex_prog *prog = &fc->v->tex_2d;
		GLfloat pos[8];
		quad_ndc(fc, cx0, cy0, cx1, cy1, pos);
		static const GLfloat uv[8] = {
			0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f,
		};
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, g->tex);
		glUseProgram(prog->id);
		glUniform1i(prog->u_tex, 0);
		glUniform1f(prog->u_alpha, alpha);
		if (inner_r > 0.0f) {
			glUniform1f(prog->u_clip_enabled, 1.0f);
			glUniform2f(prog->u_clip_center, 0.5f * (cx0 + cx1),
						0.5f * (cy0 + cy1));
			glUniform2f(prog->u_clip_half, 0.5f * (cx1 - cx0),
						0.5f * (cy1 - cy0));
			glUniform1f(prog->u_clip_radius, inner_r * fc->scale);
		} else {
			glUniform1f(prog->u_clip_enabled, 0.0f);
		}
		glVertexAttribPointer((GLuint)prog->a_pos, 2, GL_FLOAT, GL_FALSE, 0,
							  pos);
		glEnableVertexAttribArray((GLuint)prog->a_pos);
		glVertexAttribPointer((GLuint)prog->a_uv, 2, GL_FLOAT, GL_FALSE, 0, uv);
		glEnableVertexAttribArray((GLuint)prog->a_uv);
		glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		glDisableVertexAttribArray((GLuint)prog->a_uv);
		glDisableVertexAttribArray((GLuint)prog->a_pos);
		glBindTexture(GL_TEXTURE_2D, 0);
	}

	if (g->border_w > 0 && g->border_color[3] > 0.0f) {
		float bcol[4] = {
			g->border_color[0] * alpha,
			g->border_color[1] * alpha,
			g->border_color[2] * alpha,
			g->border_color[3] * alpha,
		};
		tp_fx_draw_rounded_border(fc, geom, g->border_w, outer_r, bcol);
	}
}



void tp_fx_draw_tp_buffer(const struct tp_frame_ctx *fc,
	struct tp_scene_node *leaf, int lx, int ly, const struct tp_clip_box *clip,
	const struct tp_node_xform *xf, bool blur_backdrop, bool popup_context) {
	if (!leaf || tp_scene_node_kind(leaf) != TP_SNODE_BUFFER)
		return;
	struct tp_hw_buffer *buffer = tp_scene_node_buffer(leaf);
	bool is_popup = popup_context;

	int dw = 0, dh = 0;
	tp_scene_node_wh(leaf, &dw, &dh);
	if (dw <= 0 || dh <= 0) {
		if (buffer) {
			dw = buffer->width;
			dh = buffer->height;
		}
	}
	if (dw <= 0 || dh <= 0)
		return;

	double dlx = lx, dly = ly, dlw = dw, dlh = dh;
	tp_fx_xform_logical_rect(xf, is_popup, lx, ly, dw, dh, &dlx, &dly, &dlw, &dlh);
	float alpha = tp_scene_node_opacity(leaf) *
		((xf && xf->enabled) ? xf->alpha : 1.0f);
	if (alpha <= 0.001f)
		return;

	float x0, y0, x1, y1;
	tp_fx_logical_rect_to_fb(fc, dlx, dly, dlw, dlh, &x0, &y0, &x1, &y1);
	if (!tp_fx_fb_rect_visible(fc, x0, y0, x1, y1))
		return;

	if (blur_backdrop && !is_popup && tp_buffer_is_transparent(leaf, dw, dh))
		tp_fx_apply_backdrop_blur(fc, x0, y0, x1, y1, clip);

	struct tp_hw_texture *tex = NULL;
	bool owned_tex = false;
	if (buffer) {
		{
			tex = tp_hw_texture_from_buffer(fc->s->renderer, buffer);
			owned_tex = tex != NULL;
			if (owned_tex)
				tp_fx_restore_frame_state(fc);
		}
	}
	if (!tex || !tp_texture_is_gl2(tex)) {
		if (owned_tex && tex)
			tp_hw_texture_destroy(tex);
		return;
	}

	GLenum tex_target = 0;
	GLuint tex_id = 0;
	tp_texture_get_attribs(tex, &tex_target, &tex_id, NULL);
	const struct tp_tex_prog *p = NULL;
	if (tex_target == GL_TEXTURE_2D)
		p = &fc->v->tex_2d;
	else if (tex_target == GL_TEXTURE_EXTERNAL_OES &&
			 fc->v->ext_oes_supported)
		p = &fc->v->tex_ext;
	if (!p || !p->id) {
		if (owned_tex)
			tp_hw_texture_destroy(tex);
		return;
	}

	float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
	struct tp_frect src_box;
	tp_scene_buffer_source_box(leaf, &src_box);
	if (src_box.w > 0.0 && src_box.h > 0.0 && tex->width > 0 &&
		tex->height > 0) {
		u0 = (float)(src_box.x / (double)tex->width);
		v0 = (float)(src_box.y / (double)tex->height);
		u1 = (float)((src_box.x + src_box.w) / (double)tex->width);
		v1 = (float)((src_box.y + src_box.h) / (double)tex->height);
	}

	GLfloat pos[8];
	quad_ndc(fc, x0, y0, x1, y1, pos);
	GLfloat uv[8] = {u0, v0, u1, v0, u0, v1, u1, v1};

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(tex_target, tex_id);
	glTexParameteri(tex_target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(tex_target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	glUseProgram(p->id);
	glUniform1i(p->u_tex, 0);
	glUniform1f(p->u_alpha, alpha);
	bool apply_clip = clip && clip->enabled && clip->radius > 0.0f && !is_popup;
	if (apply_clip) {
		glUniform1f(p->u_clip_enabled, 1.0f);
		glUniform2f(p->u_clip_center, clip->cx, clip->cy);
		glUniform2f(p->u_clip_half, clip->hw, clip->hh);
		glUniform1f(p->u_clip_radius, clip->radius);
	} else {
		glUniform1f(p->u_clip_enabled, 0.0f);
	}

	glVertexAttribPointer((GLuint)p->a_pos, 2, GL_FLOAT, GL_FALSE, 0, pos);
	glEnableVertexAttribArray((GLuint)p->a_pos);
	glVertexAttribPointer((GLuint)p->a_uv, 2, GL_FLOAT, GL_FALSE, 0, uv);
	glEnableVertexAttribArray((GLuint)p->a_uv);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	tp_native_frame_sample(fc->m, tp_scene_node_wire_surface(leaf), false);
	glDisableVertexAttribArray((GLuint)p->a_uv);
	glDisableVertexAttribArray((GLuint)p->a_pos);
	glBindTexture(tex_target, 0);

	if (owned_tex)
		tp_hw_texture_destroy(tex);
}
