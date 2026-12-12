/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/presentation.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/client.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <tam_loop.h>
#include <math.h>
#include <stdlib.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* Secondary outputs use slotted trees that mirror the primary tree's rects
 * and buffers (surface-leaf copies). */
struct presentation {
	struct tp_list link, client_link;
	struct tp_client *client;
	struct tp_monitor *monitor;
	struct tp_rect box;
	struct tp_scene_node *tp_tree;
	struct tp_list copies;
};

struct scene_copy {
	struct tp_list link;
	struct tp_scene_node *tp_source, *tp_node;
	struct tp_scene_listener tp_destroy;
	double input_x, input_y, input_w, input_h;
	bool seen;
};

static struct presentation *find(const struct tp_client *c,
                                  const struct tp_monitor *m) {
	struct presentation *p;
	tp_list_for_each(p, &c->presentations, client_link) {
		if (p->monitor == m)
			return p;
	}
	return NULL;
}

static void free_copy(struct scene_copy *copy) {
	tp_list_remove(&copy->link);
	if (copy->tp_destroy.link.prev)
		tp_list_remove(&copy->tp_destroy.link);
	if (copy->tp_node)
		tp_scene_node_destroy(copy->tp_node);
	free(copy);
}

static void tp_source_destroyed(struct tp_scene_listener *listener,
	struct tp_scene_node *node) {
	(void)node;
	struct scene_copy *copy = tp_container_of(listener, copy, tp_destroy);
	free_copy(copy);
}

static void free_presentation(struct presentation *p) {
	struct scene_copy *copy, *next;
	tp_list_for_each_safe(copy, next, &p->copies, link)
		free_copy(copy);
	tp_list_remove(&p->client_link);
	tp_list_remove(&p->link);
	if (p->tp_tree)
		tp_scene_node_destroy(p->tp_tree);
	free(p);
}

static bool tp_accepts_input(struct tp_scene_node *node, double *x, double *y) {
	struct scene_copy *copy = tp_scene_node_data(node);
	int dw = 0, dh = 0;
	tp_scene_node_wh(node, &dw, &dh);
	if (!copy || dw < 1 || dh < 1)
		return false;
	*x = copy->input_x + *x * copy->input_w / dw;
	*y = copy->input_y + *y * copy->input_h / dh;
	struct tp_wire_surface *wire = tp_scene_node_wire_surface(node);
	if (wire) {
		const struct tp_region *input = tp_wire_surface_current(wire)->input;
		return !input || tp_region_contains_point(input, (int32_t)*x, (int32_t)*y);
	}
	/* Legacy fixture copies without wire surfaces accept the whole buffer. */
	return true;
}

static struct scene_copy *ensure_tp_copy(struct presentation *p,
	struct tp_scene_node *source) {
	struct scene_copy *copy;
	tp_list_for_each(copy, &p->copies, link) {
		if (copy->tp_source == source)
			return copy;
	}
	copy = calloc(1, sizeof(*copy));
	if (!copy)
		return NULL;
	enum tp_snode_kind kind = tp_scene_node_kind(source);
	if (kind == TP_SNODE_RECT) {
		float color[4];
		tp_scene_rect_color(source, color);
		copy->tp_node = tp_scene_rect_create(p->tp_tree, 1, 1, color);
	} else if (kind == TP_SNODE_BUFFER) {
		copy->tp_node = tp_scene_buffer_create(p->tp_tree,
			tp_scene_node_buffer(source));
		if (copy->tp_node) {
			tp_scene_node_set_data(copy->tp_node, copy);
			tp_scene_buffer_set_point_accepts(copy->tp_node, tp_accepts_input);
			tp_scene_buffer_set_surface(copy->tp_node,
				tp_scene_node_surface(source));
		}
	}
	if (!copy->tp_node) {
		free(copy);
		return NULL;
	}
	copy->tp_source = source;
	copy->tp_destroy.notify = tp_source_destroyed;
	tp_scene_node_add_destroy_listener(source, &copy->tp_destroy);
	tp_list_insert(&p->copies, &copy->link);
	return copy;
}

static void copy_tp_node(struct presentation *p, struct tp_scene_node *node,
	int x, int y, double sx, double sy, struct tp_scene_node **previous) {
	if (!node || !tp_scene_node_enabled(node))
		return;
	int nx = 0, ny = 0;
	tp_scene_node_position(node, &nx, &ny);
	x += nx;
	y += ny;

	enum tp_snode_kind kind = tp_scene_node_kind(node);
	if (kind == TP_SNODE_TREE) {
		size_t n = tp_scene_node_child_count(node);
		for (size_t i = 0; i < n; i++)
			copy_tp_node(p, tp_scene_node_child_at(node, i), x, y, sx, sy,
				previous);
		return;
	}
	if (kind == TP_SNODE_SURFACE) {
		size_t n = tp_scene_surface_interior_count(node);
		for (size_t i = 0; i < n; i++)
			copy_tp_node(p, tp_scene_surface_interior_at(node, i), x, y, sx,
				sy, previous);
		return;
	}

	int width = 0, height = 0;
	tp_scene_node_wh(node, &width, &height);
	if (kind == TP_SNODE_BUFFER) {
		struct tp_hw_buffer *buf = tp_scene_node_buffer(node);
		if (!buf)
			return;
		if (width <= 0 || height <= 0) {
			width = buf->width;
			height = buf->height;
			if (tp_scene_node_transform(node) & 1) {
				width = buf->height;
				height = buf->width;
			}
		}
	}
	if (width <= 0 || height <= 0)
		return;

	int left = p->box.x + lround(x * sx);
	int top = p->box.y + lround(y * sy);
	struct tp_rect full = { left, top,
		p->box.x + lround((x + width) * sx) - left,
		p->box.y + lround((y + height) * sy) - top };
	struct tp_rect area = p->monitor->area;
	struct tp_rect screen = { area.x, area.y, area.w, area.h };
	struct tp_rect visible;
	if (!tp_rect_intersection(&visible, &full, &screen))
		return;
	struct scene_copy *copy = ensure_tp_copy(p, node);
	if (!copy)
		return;
	copy->seen = true;
	tp_scene_node_set_position(copy->tp_node, visible.x - p->box.x,
		visible.y - p->box.y, NULL, NULL);
	if (*previous)
		tp_scene_node_place_above(copy->tp_node, *previous);
	else
		tp_scene_node_lower_to_bottom(copy->tp_node);
	*previous = copy->tp_node;

	if (kind == TP_SNODE_RECT) {
		float color[4];
		tp_scene_rect_color(node, color);
		tp_scene_rect_set_size(copy->tp_node, visible.w, visible.h);
		tp_scene_rect_set_color(copy->tp_node, color);
		return;
	}

	double x_fraction = full.w > 0
		? (double)(visible.x - full.x) / full.w : 0;
	double y_fraction = full.h > 0
		? (double)(visible.y - full.y) / full.h : 0;
	double w_fraction = full.w > 0
		? (double)visible.w / full.w : 1;
	double h_fraction = full.h > 0
		? (double)visible.h / full.h : 1;
	copy->input_x = x_fraction * width;
	copy->input_y = y_fraction * height;
	copy->input_w = w_fraction * width;
	copy->input_h = h_fraction * height;

	struct tp_hw_buffer *buf = tp_scene_node_buffer(node);
	struct tp_frect src;
	tp_scene_buffer_source_box(node, &src);
	if (src.w <= 0 || src.h <= 0)
		src = (struct tp_frect){0, 0, buf->width, buf->height};
	struct tp_frect fraction = { x_fraction, y_fraction, w_fraction, h_fraction };
	enum tp_hw_output_transform transform = tp_scene_node_transform(node);
	tp_frect_transform(&fraction, &fraction,
		tp_transform_invert(transform), 1, 1);
	src.x += src.w * fraction.x;
	src.y += src.h * fraction.y;
	src.w *= fraction.w;
	src.h *= fraction.h;
	tp_scene_buffer_set_buffer(copy->tp_node, buf);
	tp_scene_buffer_set_surface(copy->tp_node, tp_scene_node_surface(node));
	tp_scene_buffer_set_wire_peer(copy->tp_node, tp_scene_node_wire_surface(node));
	tp_scene_buffer_set_source_box(copy->tp_node, &src);
	tp_scene_buffer_set_dest_size(copy->tp_node, visible.w, visible.h);
	tp_scene_buffer_set_transform(copy->tp_node, transform);
	tp_scene_buffer_set_opacity(copy->tp_node, tp_scene_node_opacity(node));
}

static void sync_client(struct tp_client *c) {
	if (tp_list_empty(&c->presentations) || c->geom.w <= 0 || c->geom.h <= 0)
		return;
	struct tp_scene_node *sibling = c->tp_tree;
	int layer = tp_scene_node_slot_layer(c->tp_tree);
	struct presentation *p;
	tp_list_for_each(p, &c->presentations, client_link) {
		if (!p->tp_tree || !tp_scene_node_enabled(p->tp_tree))
			continue;
		if (layer >= 0 && tp_scene_node_slot_layer(p->tp_tree) != layer)
			tp_scene_node_reanchor(p->tp_tree, c->server, layer,
				TP_SCENE_ANCHOR_AFTER);
		tp_scene_node_place_above(p->tp_tree, sibling);
		sibling = p->tp_tree;
		if (c->floating && !c->fullscreen) {
			p->box = tp_presentation_float_box(c, p->monitor);
			tp_scene_node_set_position(p->tp_tree, p->box.x, p->box.y, NULL,
				NULL);
		}
		struct scene_copy *copy;
		tp_list_for_each(copy, &p->copies, link)
			copy->seen = false;
		double sx = (double)p->box.w / c->geom.w;
		double sy = (double)p->box.h / c->geom.h;
		struct tp_scene_node *previous = NULL;
		size_t n = tp_scene_node_child_count(c->tp_tree);
		for (size_t i = 0; i < n; i++)
			copy_tp_node(p, tp_scene_node_child_at(c->tp_tree, i), 0, 0, sx,
				sy, &previous);
		struct scene_copy *next;
		tp_list_for_each_safe(copy, next, &p->copies, link) {
			if (!copy->seen)
				free_copy(copy);
		}
	}
}

static void sync_idle(void *data);

void tp_presentations_sync(struct tp_server *s) {
	if (s->presentations_idle) {
		tam_loop_defer_cancel(s->event_loop, sync_idle, s);
		s->presentations_idle = false;
	}
	if (tp_list_empty(&s->presentations))
		return;
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link)
		sync_client(c);
}

void tp_presentation_place(struct tp_client *c, struct tp_monitor *m,
                           struct tp_rect box, bool visible) {
	if (c->mon == m) {
		/* Place (and size-configure) before enable so enter/scale and the
		 * await-configure gate see the real geometry. */
		tp_client_place(c, box);
		tp_client_set_scene_enabled(c, visible);
		return;
	}
	if (!c->tp_tree)
		return;
	struct presentation *p = find(c, m);
	if (!p && visible) {
		p = calloc(1, sizeof(*p));
		if (!p)
			return;
		int layer = tp_scene_node_slot_layer(c->tp_tree);
		if (layer < 0) {
			free(p);
			return;
		}
		p->tp_tree = tp_scene_tree_anchor(c->server, layer,
			TP_SCENE_ANCHOR_AFTER);
		if (!p->tp_tree) {
			free(p);
			return;
		}
		tp_scene_node_set_data(p->tp_tree, c);
		p->client = c;
		p->monitor = m;
		tp_list_init(&p->copies);
		tp_list_insert(&c->server->presentations, &p->link);
		tp_list_insert(&c->presentations, &p->client_link);
	}
	if (p) {
		p->box = box;
		if (p->tp_tree) {
			tp_scene_node_set_position(p->tp_tree, box.x, box.y, NULL, NULL);
			tp_scene_node_set_enabled(p->tp_tree, visible);
		}
	}
}

struct tp_rect tp_presentation_geometry(const struct tp_client *c,
                                         const struct tp_monitor *m) {
	if (c->mon == m)
		return c->geom;
	struct presentation *p = find(c, m);
	return p ? p->box : (struct tp_rect){0};
}

bool tp_presentation_copy_bounds(const struct tp_client *c, const struct tp_monitor *m,
	const struct tp_scene_node *source, struct tp_rect *bounds) {
	const struct presentation *p = find(c, m);
	if (!p)
		return false;
	struct scene_copy *copy;
	tp_list_for_each(copy, &p->copies, link) {
		if (copy->tp_source != source)
			continue;
		int x, y, w, h;
		if (!tp_scene_node_coords(copy->tp_node, &x, &y))
			return false;
		tp_scene_node_wh(copy->tp_node, &w, &h);
		*bounds = (struct tp_rect){x, y, w, h};
		return true;
	}
	return false;
}

struct tp_rect tp_presentation_float_box(const struct tp_client *c,
                                          const struct tp_monitor *m) {
	struct tp_rect box = c->float_geom;
	if (!c->mon || c->mon == m)
		return box;
	struct tp_rect src = c->mon->usable, dst = m->usable;
	if (src.w <= 0 || src.h <= 0 || dst.w <= 0 || dst.h <= 0)
		return box;
	double sx = (double)dst.w / src.w, sy = (double)dst.h / src.h;
	box.x = dst.x + lround((box.x - src.x) * sx);
	box.y = dst.y + lround((box.y - src.y) * sy);
	box.w = lround(box.w * sx);
	box.h = lround(box.h * sy);
	return box;
}

void tp_presentations_clear_hidden(struct tp_monitor *m) {
	struct presentation *p, *next;
	tp_list_for_each_safe(p, next, &m->server->presentations, link) {
		if (p->monitor != m)
			continue;
		if (p->client->mon == m || !tp_client_visible_on(p->client, m))
			free_presentation(p);
	}
}

void tp_presentations_client_finish(struct tp_client *c) {
	struct presentation *p, *next;
	tp_list_for_each_safe(p, next, &c->presentations, client_link)
		free_presentation(p);
}

void tp_presentations_monitor_finish(struct tp_monitor *m) {
	struct presentation *p, *next;
	tp_list_for_each_safe(p, next, &m->server->presentations, link) {
		if (p->monitor == m)
			free_presentation(p);
	}
}

struct surface_watch {
	struct tp_server *server;
	struct tp_listener commit, destroy;
};

static void sync_idle(void *data) {
	struct tp_server *s = data;
	s->presentations_idle = false;
	tp_presentations_sync(s);
}

void tp_presentations_schedule(struct tp_server *s) {
	if (!s->stopping && !s->presentations_idle && !tp_list_empty(&s->presentations))
		s->presentations_idle = tam_loop_defer(s->event_loop, sync_idle, s) == 0;
}

#ifndef TP_NATIVE_PRODUCTION
static void surface_commit(struct tp_listener *listener, void *data) {
	(void)data;
	struct surface_watch *watch = tp_container_of(listener, watch, commit);
	tp_presentations_schedule(watch->server);
}

static void surface_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct surface_watch *watch = tp_container_of(listener, watch, destroy);
	tp_list_remove(&watch->commit.link);
	tp_list_remove(&watch->destroy.link);
	free(watch);
}

static void new_surface(struct tp_listener *listener, void *data) {
	struct tp_server *s = tp_container_of(listener, s, presentation_surface);
	struct tp_hw_surface *surface = data;
	struct surface_watch *watch = calloc(1, sizeof(*watch));
	if (watch) {
		watch->server = s;
		watch->commit.notify = surface_commit;
		watch->destroy.notify = surface_destroy;
		tp_signal_add(&surface->events.commit, &watch->commit);
		tp_signal_add(&surface->events.destroy, &watch->destroy);
	}
}

void tp_presentations_init(struct tp_server *s) {
	s->presentation_surface.notify = new_surface;
	tp_signal_add(&s->compositor->events.new_surface, &s->presentation_surface);
}
#endif

void tp_presentations_finish(struct tp_server *s) {
	if (s->presentation_surface.notify)
		tp_list_remove(&s->presentation_surface.link);
	if (s->presentations_idle) {
		tam_loop_defer_cancel(s->event_loop, sync_idle, s);
		s->presentations_idle = false;
	}
}
