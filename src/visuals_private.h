/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/*
 * Mesa GLES2 visuals module (plans/P5-visuals.md).
 *
 * Renders rounded window corners, rounded window borders, and analytical SDF
 * drop shadows directly into wlroots' output swapchain FBO when any visual
 * effect is enabled and the active renderer is GLES2. When all effects are
 * disabled (the default), this module is bypassed completely.
 */
#include "tam-pane/cursor.h"
#include "tam-pane/renderer.h"
#include "tam-pane/visuals.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/gamma.h"
#include "tam-pane/platform/native.h"
#include "tam-pane/client.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/scene.h"
#include "tam-pane/server.h"
#include "tam-pane/visuals_math.h"
#include "visuals_internal.h"
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>

struct tp_clip_box {
	bool enabled;
	float cx, cy;
	float hw, hh;
	float radius;
};

struct tp_node_xform {
	bool enabled;
	struct tp_rect src;
	struct tp_rect dst;
	float alpha;
};

struct tp_frame_ctx {
	struct tp_server *s;
	struct tp_monitor *m;
	struct tp_visuals *v;
	GLuint fbo;
	int fb_w, fb_h;
	float scale;
	struct tp_rect damage; /* framebuffer-space scissor box */
	bool has_damage;
	uint64_t now_ms;
};

/* ---- GLES2 Shaders ---- */

struct tp_leaf_paint {
	const struct tp_frame_ctx *fc;
	const struct tp_clip_box *clip;
	const struct tp_node_xform *xf;
	struct tp_client *skip_borders;
	bool blur_backdrop;
	bool popup_context;
};

bool tp_fx_ensure_blur_fbos(struct tp_visuals *v, int fb_w, int fb_h,
							 int passes);
bool tp_fx_fb_rect_visible(const struct tp_frame_ctx *fc, float x0, float y0,
							float x1, float y1);
bool tp_fx_leaf_is_border(struct tp_client *c, struct tp_scene_node *leaf);
bool tp_fx_surface_has_transparent_buffer(struct tp_scene_node *surface);
void tp_fx_apply_backdrop_blur(const struct tp_frame_ctx *fc, float x0,
								float y0, float x1, float y1,
								const struct tp_clip_box *clip);
void tp_fx_destroy_blur_fbos(struct tp_visuals *v);
void tp_fx_destroy_gl_programs(struct tp_visuals *v);
void tp_fx_draw_close_ghost(const struct tp_frame_ctx *fc,
							 const struct tp_close_ghost *g);
void tp_fx_draw_rounded_border(const struct tp_frame_ctx *fc,
								struct tp_rect geom, int32_t border_w,
								float outer_r_logical, const float col[4]);
void tp_fx_draw_shadow(const struct tp_frame_ctx *fc, struct tp_rect win,
						float radius_logical, const float col[4]);
void tp_fx_draw_solid_rect(const struct tp_frame_ctx *fc, float x0, float y0,
							float x1, float y1, const float col[4]);
void tp_fx_draw_tp_buffer(const struct tp_frame_ctx *fc,
	struct tp_scene_node *leaf, int lx, int ly, const struct tp_clip_box *clip,
	const struct tp_node_xform *xf, bool blur_backdrop, bool popup_context);
void tp_fx_logical_rect_to_fb(const struct tp_frame_ctx *fc, double lx,
							   double ly, double lw, double lh, float *x0,
							   float *y0, float *x1, float *y1);
void tp_fx_restore_frame_state(const struct tp_frame_ctx *fc);
void tp_fx_xform_logical_rect(const struct tp_node_xform *xf, bool is_popup,
							   double lx, double ly, double lw, double lh,
							   double *ox, double *oy, double *ow, double *oh);
