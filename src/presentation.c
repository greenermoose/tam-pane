/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/presentation.h"
#include "tam-pane/client.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <math.h>
#include <pixman.h>
#include <stdlib.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/transform.h>

/* The primary scene tree configures the client. Other outputs have a scene
 * tree of their own which reads the same live surfaces, including subsurfaces,
 * decorations and popups. A scene surface retains wlroots' buffer lifecycle
 * and explicit synchronization handling on each output. Under
 * TAM_PANE_NODES=tam the secondary tree is a slotted tp_scene_node that
 * mirrors rects and buffers from the primary (surface-leaf copy). */
struct presentation {
	struct wl_list link, client_link;
	struct tp_client *client;
	struct tp_monitor *monitor;
	struct tp_rect box;
	struct wlr_scene_tree *tree;
	struct tp_scene_node *tp_tree;
	struct wl_list copies;
};

struct scene_copy {
	struct wl_list link;
	struct wlr_scene_node *wlr_source, *wlr_node;
	struct tp_scene_node *tp_source, *tp_node;
	struct wl_listener wlr_destroy;
	struct tp_scene_listener tp_destroy;
	double input_x, input_y, input_w, input_h;
	bool seen;
};

static struct presentation *find(const struct tp_client *c,
                                  const struct tp_monitor *m) {
	struct presentation *p;
	wl_list_for_each(p, &c->presentations, client_link) {
		if (p->monitor == m)
			return p;
	}
	return NULL;
}

static void free_copy(struct scene_copy *copy) {
	wl_list_remove(&copy->link);
	if (copy->wlr_destroy.link.prev)
		wl_list_remove(&copy->wlr_destroy.link);
	if (copy->tp_destroy.link.prev)
		wl_list_remove(&copy->tp_destroy.link);
	if (copy->wlr_node)
		wlr_scene_node_destroy(copy->wlr_node);
	if (copy->tp_node)
		tp_scene_node_destroy(copy->tp_node);
	free(copy);
}

static void wlr_source_destroyed(struct wl_listener *listener, void *data) {
	(void)data;
	struct scene_copy *copy = wl_container_of(listener, copy, wlr_destroy);
	free_copy(copy);
}

static void tp_source_destroyed(struct tp_scene_listener *listener,
	struct tp_scene_node *node) {
	(void)node;
	struct scene_copy *copy = wl_container_of(listener, copy, tp_destroy);
	free_copy(copy);
}

static void free_presentation(struct presentation *p) {
	struct scene_copy *copy, *next;
	wl_list_for_each_safe(copy, next, &p->copies, link)
		free_copy(copy);
	wl_list_remove(&p->client_link);
	wl_list_remove(&p->link);
	if (p->tree)
		wlr_scene_node_destroy(&p->tree->node);
	if (p->tp_tree)
		tp_scene_node_destroy(p->tp_tree);
	free(p);
}

static bool wlr_accepts_input(struct wlr_scene_buffer *buffer, double *x,
	double *y) {
	struct scene_copy *copy = buffer->node.data;
	if (buffer->dst_width < 1 || buffer->dst_height < 1)
		return false;
	struct wlr_scene_buffer *source = wlr_scene_buffer_from_node(copy->wlr_source);
	*x = copy->input_x + *x * copy->input_w / buffer->dst_width;
	*y = copy->input_y + *y * copy->input_h / buffer->dst_height;
	return !source->point_accepts_input || source->point_accepts_input(source, x, y);
}

static bool tp_accepts_input(struct tp_scene_node *node, double *x, double *y) {
	struct scene_copy *copy = tp_scene_node_data(node);
	int dw = 0, dh = 0;
	tp_scene_node_wh(node, &dw, &dh);
	if (!copy || dw < 1 || dh < 1)
		return false;
	*x = copy->input_x + *x * copy->input_w / dw;
	*y = copy->input_y + *y * copy->input_h / dh;
	struct wlr_surface *surf = tp_scene_node_surface(node);
	if (!surf)
		return true;
	return pixman_region32_contains_point(&surf->input_region, (int)*x,
		(int)*y, NULL);
}

static struct scene_copy *ensure_wlr_copy(struct presentation *p,
	struct wlr_scene_node *source) {
	struct scene_copy *copy;
	wl_list_for_each(copy, &p->copies, link) {
		if (copy->wlr_source == source)
			return copy;
	}
	copy = calloc(1, sizeof(*copy));
	if (!copy)
		return NULL;
	if (source->type == WLR_SCENE_NODE_RECT) {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(source);
		struct wlr_scene_rect *new = wlr_scene_rect_create(p->tree, 1, 1,
			rect->color);
		if (new)
			copy->wlr_node = &new->node;
	} else {
		struct wlr_scene_surface *original =
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(source));
		if (original) {
			struct wlr_scene_surface *new =
				wlr_scene_surface_create(p->tree, original->surface);
			if (new) {
				copy->wlr_node = &new->buffer->node;
				copy->wlr_node->data = copy;
				new->buffer->point_accepts_input = wlr_accepts_input;
			}
		}
	}
	if (!copy->wlr_node) {
		free(copy);
		return NULL;
	}
	copy->wlr_source = source;
	copy->wlr_destroy.notify = wlr_source_destroyed;
	wl_signal_add(&source->events.destroy, &copy->wlr_destroy);
	wl_list_insert(&p->copies, &copy->link);
	return copy;
}

static struct scene_copy *ensure_tp_copy(struct presentation *p,
	struct tp_scene_node *source) {
	struct scene_copy *copy;
	wl_list_for_each(copy, &p->copies, link) {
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
	wl_list_insert(&p->copies, &copy->link);
	return copy;
}

static void copy_wlr_node(struct presentation *p, struct wlr_scene_node *node,
	int x, int y, double sx, double sy, struct wlr_scene_node **previous) {
	if (!node->enabled)
		return;
	x += node->x;
	y += node->y;
	if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_node *child;
		wl_list_for_each(child, &wlr_scene_tree_from_node(node)->children, link)
			copy_wlr_node(p, child, x, y, sx, sy, previous);
		return;
	}

	struct wlr_scene_buffer *source = NULL;
	int width, height;
	if (node->type == WLR_SCENE_NODE_RECT) {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
		width = rect->width;
		height = rect->height;
	} else {
		source = wlr_scene_buffer_from_node(node);
		if (!source->buffer)
			return;
		width = source->dst_width;
		height = source->dst_height;
		if (width <= 0 || height <= 0) {
			width = source->buffer->width;
			height = source->buffer->height;
			if (source->transform & 1) {
				width = source->buffer->height;
				height = source->buffer->width;
			}
		}
	}
	int left = p->box.x + lround(x * sx);
	int top = p->box.y + lround(y * sy);
	struct wlr_box full = { left, top, p->box.x + lround((x + width) * sx) - left,
		p->box.y + lround((y + height) * sy) - top };
	struct tp_rect area = p->monitor->area;
	struct wlr_box screen = { area.x, area.y, area.w, area.h };
	struct wlr_box visible;
	if (!wlr_box_intersection(&visible, &full, &screen))
		return;
	struct scene_copy *copy = ensure_wlr_copy(p, node);
	if (!copy)
		return;
	copy->seen = true;
	wlr_scene_node_set_position(copy->wlr_node, visible.x - p->box.x,
		visible.y - p->box.y);
	if (*previous) {
		if (copy->wlr_node->link.prev != &(*previous)->link)
			wlr_scene_node_place_above(copy->wlr_node, *previous);
	} else if (copy->wlr_node->link.prev != &p->tree->children) {
		wlr_scene_node_lower_to_bottom(copy->wlr_node);
	}
	*previous = copy->wlr_node;
	if (!source) {
		struct wlr_scene_rect *dst = wlr_scene_rect_from_node(copy->wlr_node);
		wlr_scene_rect_set_size(dst, visible.width, visible.height);
		wlr_scene_rect_set_color(dst, wlr_scene_rect_from_node(node)->color);
		return;
	}

	double x_fraction = (double)(visible.x - full.x) / full.width;
	double y_fraction = (double)(visible.y - full.y) / full.height;
	double w_fraction = (double)visible.width / full.width;
	double h_fraction = (double)visible.height / full.height;
	copy->input_x = x_fraction * width;
	copy->input_y = y_fraction * height;
	copy->input_w = w_fraction * width;
	copy->input_h = h_fraction * height;

	struct wlr_fbox src = source->src_box;
	if (src.width <= 0 || src.height <= 0)
		src = (struct wlr_fbox){0, 0, source->buffer->width, source->buffer->height};
	struct wlr_fbox fraction = { x_fraction, y_fraction, w_fraction, h_fraction };
	wlr_fbox_transform(&fraction, &fraction,
		wlr_output_transform_invert(source->transform), 1, 1);
	src.x += src.width * fraction.x;
	src.y += src.height * fraction.y;
	src.width *= fraction.width;
	src.height *= fraction.height;
	struct wlr_scene_buffer *dst = wlr_scene_buffer_from_node(copy->wlr_node);
	wlr_scene_buffer_set_source_box(dst, &src);
	wlr_scene_buffer_set_dest_size(dst, visible.width, visible.height);
	wlr_scene_buffer_set_transform(dst, source->transform);
	wlr_scene_buffer_set_opacity(dst, source->opacity);
	if (pixman_region32_not_empty(&dst->opaque_region)) {
		pixman_region32_t empty;
		pixman_region32_init(&empty);
		wlr_scene_buffer_set_opaque_region(dst, &empty);
		pixman_region32_fini(&empty);
	}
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
		struct wlr_buffer *buf = tp_scene_node_buffer(node);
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
	struct wlr_box full = { left, top,
		p->box.x + lround((x + width) * sx) - left,
		p->box.y + lround((y + height) * sy) - top };
	struct tp_rect area = p->monitor->area;
	struct wlr_box screen = { area.x, area.y, area.w, area.h };
	struct wlr_box visible;
	if (!wlr_box_intersection(&visible, &full, &screen))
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
		tp_scene_rect_set_size(copy->tp_node, visible.width, visible.height);
		tp_scene_rect_set_color(copy->tp_node, color);
		return;
	}

	double x_fraction = full.width > 0
		? (double)(visible.x - full.x) / full.width : 0;
	double y_fraction = full.height > 0
		? (double)(visible.y - full.y) / full.height : 0;
	double w_fraction = full.width > 0
		? (double)visible.width / full.width : 1;
	double h_fraction = full.height > 0
		? (double)visible.height / full.height : 1;
	copy->input_x = x_fraction * width;
	copy->input_y = y_fraction * height;
	copy->input_w = w_fraction * width;
	copy->input_h = h_fraction * height;

	struct wlr_buffer *buf = tp_scene_node_buffer(node);
	struct wlr_fbox src;
	tp_scene_buffer_source_box(node, &src);
	if (src.width <= 0 || src.height <= 0)
		src = (struct wlr_fbox){0, 0, buf->width, buf->height};
	struct wlr_fbox fraction = { x_fraction, y_fraction, w_fraction, h_fraction };
	enum wl_output_transform transform = tp_scene_node_transform(node);
	wlr_fbox_transform(&fraction, &fraction,
		wlr_output_transform_invert(transform), 1, 1);
	src.x += src.width * fraction.x;
	src.y += src.height * fraction.y;
	src.width *= fraction.width;
	src.height *= fraction.height;
	tp_scene_buffer_set_buffer(copy->tp_node, buf);
	tp_scene_buffer_set_surface(copy->tp_node, tp_scene_node_surface(node));
	tp_scene_buffer_set_source_box(copy->tp_node, &src);
	tp_scene_buffer_set_dest_size(copy->tp_node, visible.width, visible.height);
	tp_scene_buffer_set_transform(copy->tp_node, transform);
	tp_scene_buffer_set_opacity(copy->tp_node, tp_scene_node_opacity(node));
}

static void sync_wlr_client(struct tp_client *c) {
	if (wl_list_empty(&c->presentations) || c->geom.w <= 0 || c->geom.h <= 0)
		return;
	struct wlr_scene_node *sibling = &c->tree->node;
	struct presentation *p;
	wl_list_for_each(p, &c->presentations, client_link) {
		if (!p->tree || !p->tree->node.enabled)
			continue;
		if (p->tree->node.parent != sibling->parent)
			wlr_scene_node_reparent(&p->tree->node, sibling->parent);
		if (p->tree->node.link.prev != &sibling->link)
			wlr_scene_node_place_above(&p->tree->node, sibling);
		sibling = &p->tree->node;
		if (c->floating && !c->fullscreen) {
			p->box = tp_presentation_float_box(c, p->monitor);
			wlr_scene_node_set_position(&p->tree->node, p->box.x, p->box.y);
		}
		struct scene_copy *copy;
		wl_list_for_each(copy, &p->copies, link)
			copy->seen = false;
		double sx = (double)p->box.w / c->geom.w;
		double sy = (double)p->box.h / c->geom.h;
		struct wlr_scene_node *node, *previous = NULL;
		wl_list_for_each(node, &c->tree->children, link)
			copy_wlr_node(p, node, 0, 0, sx, sy, &previous);
		struct scene_copy *next;
		wl_list_for_each_safe(copy, next, &p->copies, link) {
			if (!copy->seen)
				free_copy(copy);
		}
	}
}

static void sync_tp_client(struct tp_client *c) {
	if (wl_list_empty(&c->presentations) || c->geom.w <= 0 || c->geom.h <= 0)
		return;
	struct tp_scene_node *sibling = c->tp_tree;
	int layer = tp_scene_node_slot_layer(c->tp_tree);
	struct presentation *p;
	wl_list_for_each(p, &c->presentations, client_link) {
		if (!p->tp_tree || !tp_scene_node_enabled(p->tp_tree))
			continue;
		if (layer >= 0 && tp_scene_node_slot_layer(p->tp_tree) != layer)
			tp_scene_node_reanchor(p->tp_tree, c->server,
				c->server->layer[layer], TP_SCENE_ANCHOR_AFTER);
		tp_scene_node_place_above(p->tp_tree, sibling);
		sibling = p->tp_tree;
		if (c->floating && !c->fullscreen) {
			p->box = tp_presentation_float_box(c, p->monitor);
			tp_scene_node_set_position(p->tp_tree, p->box.x, p->box.y, NULL,
				NULL);
		}
		struct scene_copy *copy;
		wl_list_for_each(copy, &p->copies, link)
			copy->seen = false;
		double sx = (double)p->box.w / c->geom.w;
		double sy = (double)p->box.h / c->geom.h;
		struct tp_scene_node *previous = NULL;
		size_t n = tp_scene_node_child_count(c->tp_tree);
		for (size_t i = 0; i < n; i++)
			copy_tp_node(p, tp_scene_node_child_at(c->tp_tree, i), 0, 0, sx,
				sy, &previous);
		struct scene_copy *next;
		wl_list_for_each_safe(copy, next, &p->copies, link) {
			if (!copy->seen)
				free_copy(copy);
		}
	}
}

static void sync_client(struct tp_client *c) {
	if (c->tp_tree)
		sync_tp_client(c);
	else if (c->tree)
		sync_wlr_client(c);
}

void tp_presentations_sync(struct tp_server *s) {
	if (s->presentations_idle) {
		wl_event_source_remove(s->presentations_idle);
		s->presentations_idle = NULL;
	}
	if (wl_list_empty(&s->presentations))
		return;
	struct tp_client *c;
	wl_list_for_each(c, &s->clients, link)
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
	if (!c->tree && !c->tp_tree)
		return;
	struct presentation *p = find(c, m);
	if (!p && visible) {
		p = calloc(1, sizeof(*p));
		if (!p)
			return;
		if (c->tp_tree) {
			int layer = tp_scene_node_slot_layer(c->tp_tree);
			if (layer < 0) {
				free(p);
				return;
			}
			p->tp_tree = tp_scene_tree_anchor(c->server,
				c->server->layer[layer], TP_SCENE_ANCHOR_AFTER);
			if (!p->tp_tree) {
				free(p);
				return;
			}
			tp_scene_node_set_data(p->tp_tree, c);
		} else {
			p->tree = wlr_scene_tree_create(c->tree->node.parent);
			if (!p->tree) {
				free(p);
				return;
			}
			p->tree->node.data = c;
		}
		p->client = c;
		p->monitor = m;
		wl_list_init(&p->copies);
		wl_list_insert(&c->server->presentations, &p->link);
		wl_list_insert(&c->presentations, &p->client_link);
	}
	if (p) {
		p->box = box;
		if (p->tp_tree) {
			tp_scene_node_set_position(p->tp_tree, box.x, box.y, NULL, NULL);
			tp_scene_node_set_enabled(p->tp_tree, visible);
		} else if (p->tree) {
			wlr_scene_node_set_position(&p->tree->node, box.x, box.y);
			wlr_scene_node_set_enabled(&p->tree->node, visible);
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
	wl_list_for_each_safe(p, next, &m->server->presentations, link) {
		if (p->monitor != m)
			continue;
		if (p->client->mon == m || !tp_client_visible_on(p->client, m))
			free_presentation(p);
	}
}

void tp_presentations_client_finish(struct tp_client *c) {
	struct presentation *p, *next;
	wl_list_for_each_safe(p, next, &c->presentations, client_link)
		free_presentation(p);
}

void tp_presentations_monitor_finish(struct tp_monitor *m) {
	struct presentation *p, *next;
	wl_list_for_each_safe(p, next, &m->server->presentations, link) {
		if (p->monitor == m)
			free_presentation(p);
	}
}

struct surface_watch {
	struct tp_server *server;
	struct wl_listener commit, destroy;
};

static void sync_idle(void *data) {
	struct tp_server *s = data;
	s->presentations_idle = NULL;
	tp_presentations_sync(s);
}

void tp_presentations_schedule(struct tp_server *s) {
	if (!s->stopping && !s->presentations_idle && !wl_list_empty(&s->presentations))
		s->presentations_idle = wl_event_loop_add_idle(s->loop, sync_idle, s);
}

static void surface_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct surface_watch *watch = wl_container_of(listener, watch, commit);
	tp_presentations_schedule(watch->server);
}

static void surface_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct surface_watch *watch = wl_container_of(listener, watch, destroy);
	wl_list_remove(&watch->commit.link);
	wl_list_remove(&watch->destroy.link);
	free(watch);
}

static void new_surface(struct wl_listener *listener, void *data) {
	struct tp_server *s = wl_container_of(listener, s, presentation_surface);
	struct wlr_surface *surface = data;
	struct surface_watch *watch = calloc(1, sizeof(*watch));
	if (watch) {
		watch->server = s;
		watch->commit.notify = surface_commit;
		watch->destroy.notify = surface_destroy;
		wl_signal_add(&surface->events.commit, &watch->commit);
		wl_signal_add(&surface->events.destroy, &watch->destroy);
	}
}

void tp_presentations_init(struct tp_server *s) {
	s->presentation_surface.notify = new_surface;
	wl_signal_add(&s->compositor->events.new_surface, &s->presentation_surface);
}

void tp_presentations_finish(struct tp_server *s) {
	if (s->presentation_surface.notify)
		wl_list_remove(&s->presentation_surface.link);
	if (s->presentations_idle)
		wl_event_source_remove(s->presentations_idle);
}
