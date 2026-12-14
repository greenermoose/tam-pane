/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Capture reads the current scene. Only the scene owner mutates membership. */
#include "native_scene_internal.h"
#include "tam-pane/client.h"
#include "tam-pane/cursor.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/swapchain.h"
#include "tam-pane/wire/capture_egl.h"
#include "tam-pane/wire/surface.h"
#include <drm/drm_fourcc.h>
#include <time.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#endif

static bool capture_dma(const struct tp_native_scene *scene) {
	return scene->format_count > 0 && scene->device != 0;
}

static const struct tp_hw_drm_format *capture_format(struct tp_server *server) {
	const struct tp_hw_drm_format_set *fmts = tp_hw_renderer_get_texture_formats(
		server->renderer, server->renderer->render_buffer_caps);
	const struct tp_hw_drm_format *fmt = NULL;
	if (fmts) {
		fmt = tp_hw_drm_format_set_get(fmts, DRM_FORMAT_XRGB8888);
		if (!fmt)
			fmt = tp_hw_drm_format_set_get(fmts, DRM_FORMAT_ARGB8888);
		if (!fmt)
			fmt = tp_hw_drm_format_set_get(fmts, DRM_FORMAT_XBGR8888);
		if (!fmt)
			fmt = tp_hw_drm_format_set_get(fmts, DRM_FORMAT_ABGR8888);
	}
	static struct tp_hw_drm_format fallback = {.format = DRM_FORMAT_XRGB8888};
	return fmt ? fmt : &fallback;
}

static struct tp_hw_buffer *snapshot_output(struct tp_native_scene *scene,
	struct native_output *entry, bool paint_cursor) {
	struct tp_monitor *m = entry->monitor;
	int w = m->output->width, h = m->output->height;
	if (w <= 0 || h <= 0 || !scene->server->allocator)
		return NULL;
	const struct tp_hw_drm_format *fmt = capture_format(scene->server);
	struct tp_swapchain sc;
	tp_swapchain_init(&sc);
	if (!tp_swapchain_configure(&sc, scene->server->allocator, w, h, fmt))
		return NULL;
	struct tp_hw_buffer *buf = tp_scene_render_to_swapchain(m, &sc, paint_cursor);
	tp_swapchain_finish(&sc);
	return buf;
}

static struct tp_hw_buffer *snapshot_window(struct tp_native_scene *scene,
	struct surface_tree *tree, int width, int height) {
	if (width <= 0 || height <= 0 || !scene->server->allocator || !tree->outer)
		return NULL;
	const struct tp_hw_drm_format *fmt = capture_format(scene->server);
	struct tp_swapchain sc;
	tp_swapchain_init(&sc);
	if (!tp_swapchain_configure(&sc, scene->server->allocator, width, height, fmt))
		return NULL;
	struct tp_hw_buffer *buf =
		tp_scene_render_tree_to_swapchain(scene->server, tree->outer, &sc);
	tp_swapchain_finish(&sc);
	return buf;
}

static void submit_capture_sample(struct tp_native_scene *scene,
	struct tp_wire_capture *target, enum tp_wire_capture_mode mode,
	struct tp_hw_buffer *source) {
	if (!source) {
		tp_wire_capture_sample(target, mode, NULL);
		return;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	struct tp_capture_egl_sample sample;
	struct tp_wire_capture_sample wire = tp_capture_egl_sample_init(&sample,
		scene->server->renderer, source, mode, now);
	tp_wire_capture_sample(target, mode, &wire);
	tp_capture_egl_sample_finish(&sample);
	tp_hw_buffer_unlock(source);
}

void tp_native_capture_request(struct tp_wire_capture *target,
	enum tp_wire_capture_mode mode, void *data) {
	struct tp_native_scene *scene = data;
	if (scene->finishing || scene->server->stopping || scene->server->locked) {
		tp_wire_capture_sample(target, mode, NULL);
		return;
	}
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
		if (entry->capture != target)
			continue;
		if (mode == TP_WIRE_CAPTURE_CURSOR) {
			struct tp_hw_buffer *cursor = NULL;
			if (scene->cursor_surface) {
				struct surface_tree *tree = tp_wire_surface_data(scene->cursor_surface);
				if (tree)
					cursor = tp_scene_node_buffer(tree->buffer);
			}
			if (cursor)
				cursor = tp_hw_buffer_lock(cursor);
			submit_capture_sample(scene, target, mode, cursor);
			return;
		}
		submit_capture_sample(scene, target, mode,
			snapshot_output(scene, entry, mode == TP_WIRE_CAPTURE_PAINT_CURSOR));
		return;
	}
	struct surface_tree *tree;
	tp_list_for_each(tree, &scene->surfaces, link) {
		if (tree->capture != target)
			continue;
		int width = 0, height = 0;
		tp_scene_node_wh(tree->buffer, &width, &height);
		submit_capture_sample(scene, target, mode,
			snapshot_window(scene, tree, width, height));
		return;
	}
	tp_wire_capture_sample(target, mode, NULL);
}

void tp_native_publish_output_capture(struct tp_native_scene *scene,
	struct native_output *entry) {
	if (!entry->wire)
		return;
	entry->capture = tp_wire_capture_output(entry->wire);
	if (!entry->capture)
		return;
	struct tp_hw_output *o = entry->monitor->output;
	int w = o->width, h = o->height;
	bool dma = capture_dma(scene) && o->enabled && w > 0 && h > 0;
	if (w <= 0 || h <= 0 || !o->enabled) {
		tp_wire_capture_configure(entry->capture, TP_WIRE_CAPTURE_CONTENT, 0, 0, 0, false);
		tp_wire_capture_configure(entry->capture, TP_WIRE_CAPTURE_PAINT_CURSOR, 0, 0, 0, false);
		return;
	}
	tp_wire_capture_configure(entry->capture, TP_WIRE_CAPTURE_CONTENT, w, h,
		o->transform, dma);
	tp_wire_capture_configure(entry->capture, TP_WIRE_CAPTURE_PAINT_CURSOR, w, h,
		o->transform, dma);
	tp_wire_capture_damage(entry->capture, TP_WIRE_CAPTURE_CONTENT, NULL);
	tp_wire_capture_damage(entry->capture, TP_WIRE_CAPTURE_PAINT_CURSOR, NULL);
}

void tp_native_publish_window_capture(struct tp_native_scene *scene,
	struct surface_tree *tree) {
	if (!tree->window)
		return;
	const struct tp_wire_window_state *state = tp_wire_window_current(tree->window);
	if (!state || state->role != TP_WIRE_TOPLEVEL || !state->mapped) {
		tree->capture = NULL;
		return;
	}
	tree->capture = tp_wire_capture_window(tree->window);
	if (!tree->capture)
		return;
	int width = 0, height = 0;
	tp_scene_node_wh(tree->buffer, &width, &height);
	bool dma = capture_dma(scene) && width > 0 && height > 0;
	uint32_t transform = tp_wire_surface_current(tree->surface)->transform;
	if (width <= 0 || height <= 0) {
		tp_wire_capture_configure(tree->capture, TP_WIRE_CAPTURE_CONTENT, 0, 0, 0, false);
		return;
	}
	tp_wire_capture_configure(tree->capture, TP_WIRE_CAPTURE_CONTENT, width, height,
		transform, dma);
	tp_wire_capture_damage(tree->capture, TP_WIRE_CAPTURE_CONTENT, NULL);
}

void tp_native_publish_capture_cursors(struct tp_native_scene *scene) {
	struct tp_cursor *cursor = scene->server->cursor;
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
		if (!entry->capture)
			continue;
		struct tp_rect box = {0};
		bool visible = cursor &&
			tp_cursor_output_box(cursor, entry->monitor->output, &box);
		tp_wire_capture_cursor(entry->capture, visible, box.x, box.y, 0, 0);
		int cw = 0, ch = 0;
		if (visible && scene->cursor_surface) {
			struct surface_tree *tree = tp_wire_surface_data(scene->cursor_surface);
			if (tree)
				tp_scene_node_wh(tree->buffer, &cw, &ch);
		}
		bool dma = capture_dma(scene) && cw > 0 && ch > 0;
		tp_wire_capture_configure(entry->capture, TP_WIRE_CAPTURE_CURSOR,
			cw, ch, 0, dma);
		if (cw > 0 && ch > 0)
			tp_wire_capture_damage(entry->capture, TP_WIRE_CAPTURE_CURSOR, NULL);
	}
}
