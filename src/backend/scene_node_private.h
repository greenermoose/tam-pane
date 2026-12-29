/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* P6 0.7.44 scene nodes. List order matches wlroots: append is top. */
#include "tam-pane/scene_node.h"
#include "tam-pane/renderer.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include "tam-pane/wire/surface.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include "tam-pane/platform/native.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include "tam-pane/output_layout.h"

struct tp_surface_bind;

struct tp_scene_node {
	enum tp_snode_kind kind;
	struct tp_scene_node *parent;
	struct tp_server *server;
	struct tp_list link;
	struct tp_list slot_link;
	struct tp_list children;
	struct tp_list interior;
	struct tp_list destroy_listeners;
	struct tp_scene_node *main;
	bool enabled;
	bool slotted;
	bool above_part;
	int slot_layer;
	enum tp_scene_anchor anchor;
	int x, y;
	int w, h;
	int dst_w, dst_h;
	float color[4];
	float opacity;
	enum tp_hw_output_transform transform;
	struct tp_frect src_box;
	tp_scene_point_accepts_fn point_accepts;
	bool ignore_input;
	struct tp_hw_buffer *buffer;
	bool buffer_locked;
	struct tp_hw_texture *cached_tex;
	bool cached_tex_dirty;
	struct tp_box32 upload_box; /* empty means upload the complete texture */
	struct tp_hw_renderer *cached_tex_renderer;
	struct tp_hw_surface *surface;
	struct tp_wire_surface *wire_surface;
	uint64_t wire_attachment;
	struct tp_surface_bind *bind;
	void *data;
};

struct tp_surface_watch {
	struct tp_surface_bind *bind;
	struct tp_hw_surface *surface;
	struct tp_listener commit;
	struct tp_listener destroy;
	struct tp_listener new_subsurface;
	struct tp_listener map;
	struct tp_listener unmap;
	struct tp_list link;
};

struct tp_surface_bind {
	struct tp_scene_node *leaf;
	struct tp_hw_surface *surface;
	struct tp_hw_xdg_surface *xdg;
	int geom_x, geom_y;
	struct tp_list watches;
	struct tp_listener destroy;
};


void tp_node_damage_box(struct tp_scene_node *node, const struct tp_scene_box *box);
void tp_node_own_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer);
void tp_node_swap_buffer(struct tp_scene_node *node, struct tp_hw_buffer *buffer);
