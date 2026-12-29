/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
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


bool tp_paint_collect_entries(struct tp_scene_output_state *st,
	struct tp_server *server, const struct tp_rect *box);
bool tp_paint_entry_opaque_cull(const struct tp_scene_entry *e,
	const struct tp_scene_paint_ctx *ctx, const struct tp_region *clip,
	struct tp_region *remaining);
bool tp_paint_paint_to_buffer(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct tp_hw_buffer *buf,
	bool rotate_damage, bool software_cursors, struct tp_region *out_damage);
void tp_paint_fill_paint_ctx(struct tp_scene_paint_ctx *ctx,
	struct tp_monitor *m, int buf_w, int buf_h);
void tp_paint_log_commit_step_fail(const char *step,
		struct tp_hw_output *output);
