/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.22: scene present with gamma, freeze snapshot, and transforms. */
#include "tam-pane/scene.h"
#include "tam-pane/gamma.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/render/color.h>
#include <wlr/render/pass.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_damage_ring.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/box.h>
#include <wlr/util/transform.h>

struct tp_scene_entry {
	struct wlr_scene_node *node;
	struct tp_scene_node *tp;
	int lx, ly;
};

struct tp_scene_output_state {
	struct wl_list link;
	struct wlr_scene_output *scene_output;
	struct tp_damage_ring damage;
	struct tp_scene_entry *entries;
	size_t entry_len;
	size_t entry_cap;
	struct wl_listener destroy;
};

struct tp_scene_paint_ctx {
	float scale;
	enum wl_output_transform transform;
	int so_x, so_y;
	int trans_width, trans_height;
};

static struct wl_list scene_states = {&scene_states, &scene_states};
static bool states_inited;

static void free_output_state(struct tp_scene_output_state *st) {
	wl_list_remove(&st->link);
	if (st->destroy.notify) {
		wl_list_remove(&st->destroy.link);
		st->destroy.notify = NULL;
	}
	tp_damage_ring_finish(&st->damage);
	free(st->entries);
	free(st);
}

static void on_scene_output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_scene_output_state *st =
		wl_container_of(listener, st, destroy);
	free_output_state(st);
}

static struct tp_scene_output_state *state_for(
	struct wlr_scene_output *scene_output) {
	if (!states_inited) {
		wl_list_init(&scene_states);
		states_inited = true;
	}
	struct tp_scene_output_state *st;
	wl_list_for_each(st, &scene_states, link) {
		if (st->scene_output == scene_output)
			return st;
	}
	st = calloc(1, sizeof(*st));
	if (!st)
		return NULL;
	st->scene_output = scene_output;
	tp_damage_ring_init(&st->damage);
	st->destroy.notify = on_scene_output_destroy;
	wl_signal_add(&scene_output->events.destroy, &st->destroy);
	wl_list_insert(&scene_states, &st->link);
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
	struct tp_scene_entry *e = realloc(st->entries, cap * sizeof(*e));
	if (!e)
		return false;
	st->entries = e;
	st->entry_cap = cap;
	return true;
}

struct tp_scene_collect_tp {
	struct tp_scene_output_state *st;
	const struct wlr_box *box;
	int base_x, base_y;
};

static int layer_index_of(struct tp_server *server, struct wlr_scene_node *node) {
	if (!server || !node)
		return -1;
	for (int i = 0; i < TP_LAYER_COUNT; i++) {
		if (server->layer[i] && &server->layer[i]->node == node)
			return i;
	}
	return -1;
}

static void collect_tp_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *user) {
	struct tp_scene_collect_tp *c = user;
	lx += c->base_x;
	ly += c->base_y;
	int w = 0, h = 0;
	tp_scene_node_wh(leaf, &w, &h);
	if (w <= 0 || h <= 0)
		return;
	struct wlr_box node_box = {.x = lx, .y = ly, .width = w, .height = h};
	struct wlr_box hit;
	if (!wlr_box_intersection(&hit, &node_box, c->box))
		return;
	if (!ensure_entries(c->st, c->st->entry_len + 1))
		return;
	c->st->entries[c->st->entry_len++] = (struct tp_scene_entry){
		.tp = leaf,
		.lx = lx,
		.ly = ly,
	};
}

static void collect_anchored(struct tp_scene_output_state *st,
	struct tp_server *server, int layer, enum tp_scene_anchor anchor,
	int lx, int ly, const struct wlr_box *box) {
	struct tp_scene_collect_tp ctx = {
		.st = st,
		.box = box,
		.base_x = lx,
		.base_y = ly,
	};
	tp_scene_visit_anchored(server, layer, anchor, collect_tp_leaf, &ctx);
}

static void collect_nodes(struct tp_scene_output_state *st,
	struct tp_server *server, struct wlr_scene_node *node, int lx, int ly,
	const struct wlr_box *box) {
	if (!node->enabled)
		return;
	lx += node->x;
	ly += node->y;

	if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		int layer = layer_index_of(server, node);
		if (layer >= 0)
			collect_anchored(st, server, layer, TP_SCENE_ANCHOR_BEFORE,
				lx, ly, box);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link)
			collect_nodes(st, server, child, lx, ly, box);
		if (layer >= 0)
			collect_anchored(st, server, layer, TP_SCENE_ANCHOR_AFTER,
				lx, ly, box);
		return;
	}

	int w = 0, h = 0;
	if (node->type == WLR_SCENE_NODE_RECT) {
		struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
		w = rect->width;
		h = rect->height;
	} else if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(node);
		if (sb->dst_width > 0 && sb->dst_height > 0) {
			w = sb->dst_width;
			h = sb->dst_height;
		} else if (sb->buffer) {
			w = sb->buffer->width;
			h = sb->buffer->height;
		}
	}
	if (w <= 0 || h <= 0)
		return;

	struct wlr_box node_box = {.x = lx, .y = ly, .width = w, .height = h};
	struct wlr_box hit;
	if (!wlr_box_intersection(&hit, &node_box, box))
		return;
	if (!ensure_entries(st, st->entry_len + 1))
		return;
	st->entries[st->entry_len++] = (struct tp_scene_entry){
		.node = node,
		.lx = lx,
		.ly = ly,
	};
}

static struct wlr_texture *texture_for_buffer(struct wlr_renderer *renderer,
	struct wlr_scene_buffer *sb, bool *owned) {
	*owned = false;
	if (!sb->buffer)
		return NULL;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
	if (ss) {
		struct wlr_texture *tex = wlr_surface_get_texture(ss->surface);
		if (tex)
			return tex;
	}
	struct wlr_client_buffer *client = wlr_client_buffer_get(sb->buffer);
	if (client && client->texture)
		return client->texture;
	struct wlr_texture *tex = wlr_texture_from_buffer(renderer, sb->buffer);
	if (tex)
		*owned = true;
	return tex;
}

static void paint_entries(struct tp_scene_output_state *st,
	struct wlr_render_pass *pass, struct wlr_renderer *renderer,
	struct wlr_output *output, const struct tp_scene_paint_ctx *ctx,
	const pixman_region32_t *damage, bool track_own_damage) {
	struct wlr_scene_output *so = st->scene_output;
	/* collect_nodes appends bottom-to-top (wlroots rendering order). Paint
	 * forward so overlay layer popups (dock applets) stay on top. Painting
	 * reverse covered them under windows and wallpaper (B18). */
	for (size_t i = 0; i < st->entry_len; i++) {
		struct tp_scene_entry *e = &st->entries[i];
		if (e->tp) {
			int w = 0, h = 0;
			tp_scene_node_wh(e->tp, &w, &h);
			if (w <= 0 || h <= 0)
				continue;
			struct wlr_box dst = {
				.x = e->lx, .y = e->ly, .width = w, .height = h,
			};
			tp_scene_layout_to_buffer_box(&dst, ctx->so_x, ctx->so_y,
				ctx->scale, ctx->transform, ctx->trans_width,
				ctx->trans_height);
			if (tp_scene_node_kind(e->tp) == TP_SNODE_RECT) {
				float color[4];
				tp_scene_rect_color(e->tp, color);
				wlr_render_pass_add_rect(pass,
					&(struct wlr_render_rect_options){
						.box = dst,
						.color = {
							.r = color[0],
							.g = color[1],
							.b = color[2],
							.a = color[3],
						},
						.clip = damage,
					});
				continue;
			}
			struct wlr_buffer *buffer = tp_scene_node_buffer(e->tp);
			struct wlr_surface *surf = tp_scene_node_surface(e->tp);
			struct wlr_texture *tex = NULL;
			bool owned = false;
			if (surf)
				tex = wlr_surface_get_texture(surf);
			if (!tex && buffer) {
				struct wlr_client_buffer *client =
					wlr_client_buffer_get(buffer);
				if (client && client->texture)
					tex = client->texture;
				else {
					tex = wlr_texture_from_buffer(renderer, buffer);
					owned = tex != NULL;
				}
			}
			if (!tex) {
				if (track_own_damage)
					tp_damage_ring_add_box(&st->damage, &dst);
				continue;
			}
			float alpha = tp_scene_node_opacity(e->tp);
			enum wl_output_transform transform = wlr_output_transform_invert(
				tp_scene_node_transform(e->tp));
			transform = wlr_output_transform_compose(transform, ctx->transform);
			struct wlr_fbox src_box;
			tp_scene_buffer_source_box(e->tp, &src_box);
			wlr_render_pass_add_texture(pass,
				&(struct wlr_render_texture_options){
					.texture = tex,
					.src_box = src_box,
					.dst_box = dst,
					.alpha = alpha < 1.0f ? &alpha : NULL,
					.clip = damage,
					.transform = transform,
				});
			if (surf)
				wlr_presentation_surface_textured_on_output(surf, output);
			if (owned)
				wlr_texture_destroy(tex);
			continue;
		}
		struct wlr_scene_node *node = e->node;
		if (!node)
			continue;
		if (node->type == WLR_SCENE_NODE_RECT) {
			struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
			struct wlr_box dst = {
				.x = e->lx,
				.y = e->ly,
				.width = rect->width,
				.height = rect->height,
			};
			tp_scene_layout_to_buffer_box(&dst, ctx->so_x, ctx->so_y,
				ctx->scale, ctx->transform, ctx->trans_width,
				ctx->trans_height);
			wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
				.box = dst,
				.color = {
					.r = rect->color[0],
					.g = rect->color[1],
					.b = rect->color[2],
					.a = rect->color[3],
				},
				.clip = damage,
			});
			continue;
		}
		if (node->type != WLR_SCENE_NODE_BUFFER)
			continue;
		struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(node);
		int w = sb->dst_width > 0 ? sb->dst_width
			: (sb->buffer ? sb->buffer->width : 0);
		int h = sb->dst_height > 0 ? sb->dst_height
			: (sb->buffer ? sb->buffer->height : 0);
		if (w <= 0 || h <= 0)
			continue;

		bool owned = false;
		struct wlr_texture *tex = texture_for_buffer(renderer, sb, &owned);
		if (!tex) {
			if (track_own_damage) {
				struct wlr_box dmg_box = {
					.x = e->lx,
					.y = e->ly,
					.width = w,
					.height = h,
				};
				tp_scene_layout_to_buffer_box(&dmg_box, ctx->so_x, ctx->so_y,
					ctx->scale, ctx->transform, ctx->trans_width,
					ctx->trans_height);
				tp_damage_ring_add_box(&st->damage, &dmg_box);
			}
			continue;
		}

		struct wlr_box dst = {.x = e->lx, .y = e->ly, .width = w, .height = h};
		tp_scene_layout_to_buffer_box(&dst, ctx->so_x, ctx->so_y, ctx->scale,
			ctx->transform, ctx->trans_width, ctx->trans_height);
		float alpha = sb->opacity;
		enum wl_output_transform transform =
			wlr_output_transform_invert(sb->transform);
		transform = wlr_output_transform_compose(transform, ctx->transform);
		wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
			.texture = tex,
			.src_box = sb->src_box,
			.dst_box = dst,
			.alpha = alpha < 1.0f ? &alpha : NULL,
			.clip = damage,
			.transform = transform,
			.filter_mode = sb->filter_mode,
		});
		if (owned)
			wlr_texture_destroy(tex);

		sb->primary_output = so;
		struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
		if (ss)
			wlr_presentation_surface_textured_on_output(ss->surface, output);
	}
}

static void fill_paint_ctx(struct tp_scene_paint_ctx *ctx,
	struct wlr_scene_output *so, struct wlr_output *output, int buf_w,
	int buf_h) {
	ctx->scale = output->scale > 0.0f ? output->scale : 1.0f;
	ctx->transform = output->transform;
	ctx->so_x = so->x;
	ctx->so_y = so->y;
	tp_scene_trans_size(buf_w, buf_h, ctx->transform, &ctx->trans_width,
		&ctx->trans_height);
}

/* Paint scene into buf. rotate_damage: advance own + wlr rings (on-screen).
 * Snapshot path passes false and paints the whole buffer. */
static bool paint_to_buffer(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct wlr_buffer *buf,
	bool rotate_damage, bool software_cursors, pixman_region32_t *out_damage) {
	struct wlr_output *output = m->output;
	struct tp_scene_paint_ctx ctx;
	fill_paint_ctx(&ctx, m->scene_output, output, buf->width, buf->height);

	struct wlr_box out_box;
	tp_scene_logical_viewport(&out_box, ctx.so_x, ctx.so_y, buf->width,
		buf->height, ctx.scale, ctx.transform);

	st->entry_len = 0;
	collect_nodes(st, m->server, &m->server->scene->tree.node, 0, 0, &out_box);

	/* On-screen frames update tam surface enter/leave and preferred scale.
	 * Freeze snapshots skip this so they do not change membership. */
	if (rotate_damage && tp_scene_nodes_use_tam()) {
		struct wlr_surface **visible = NULL;
		size_t n_visible = 0;
		size_t cap = 0;
		for (size_t i = 0; i < st->entry_len; i++) {
			struct tp_scene_node *leaf = st->entries[i].tp;
			if (!leaf)
				continue;
			struct wlr_surface *surf = tp_scene_node_surface(leaf);
			if (!surf)
				continue;
			bool dup = false;
			for (size_t j = 0; j < n_visible; j++) {
				if (visible[j] == surf) {
					dup = true;
					break;
				}
			}
			if (dup)
				continue;
			if (n_visible == cap) {
				size_t ncap = cap ? cap * 2 : 8;
				struct wlr_surface **nvis =
					realloc(visible, ncap * sizeof(*nvis));
				if (!nvis)
					break;
				visible = nvis;
				cap = ncap;
			}
			visible[n_visible++] = surf;
		}
		tp_scene_surface_outputs_sync(output, visible, n_visible);
		free(visible);
	}

	pixman_region32_t buffer_damage;
	pixman_region32_init(&buffer_damage);
	if (rotate_damage) {
		tp_damage_ring_set_size(&st->damage, buf->width, buf->height);
		tp_damage_ring_add(&st->damage, &m->scene_output->damage_ring.current);
		tp_damage_ring_rotate(&st->damage, buf, &buffer_damage);
		pixman_region32_t wlr_damage;
		pixman_region32_init(&wlr_damage);
		wlr_damage_ring_rotate_buffer(&m->scene_output->damage_ring, buf,
			&wlr_damage);
		pixman_region32_union(&buffer_damage, &buffer_damage, &wlr_damage);
		pixman_region32_fini(&wlr_damage);
		pixman_region32_intersect_rect(&buffer_damage, &buffer_damage, 0, 0,
			(unsigned)buf->width, (unsigned)buf->height);
	} else {
		/* Freeze snapshot: whole buffer, do not advance on-screen rings. */
		pixman_region32_union_rect(&buffer_damage, &buffer_damage, 0, 0,
			(unsigned)buf->width, (unsigned)buf->height);
	}

	struct wlr_buffer_pass_options pass_opts = {0};
	struct wlr_render_pass *pass =
		wlr_renderer_begin_buffer_pass(m->server->renderer, buf, &pass_opts);
	if (!pass) {
		if (rotate_damage) {
			tp_damage_ring_add_whole(&st->damage);
			wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
		}
		pixman_region32_fini(&buffer_damage);
		return false;
	}

	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = {.width = buf->width, .height = buf->height},
		.color = {.r = 0, .g = 0, .b = 0, .a = 1},
		.clip = &buffer_damage,
	});
	paint_entries(st, pass, m->server->renderer, output, &ctx, &buffer_damage,
		rotate_damage);
	if (software_cursors)
		wlr_output_add_software_cursors_to_render_pass(output, pass,
			&buffer_damage);

	if (!wlr_render_pass_submit(pass)) {
		if (rotate_damage) {
			tp_damage_ring_add_whole(&st->damage);
			wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
		}
		pixman_region32_fini(&buffer_damage);
		return false;
	}

	if (out_damage)
		pixman_region32_copy(out_damage, &buffer_damage);
	pixman_region32_fini(&buffer_damage);
	return true;
}

bool tp_scene_commit_output(struct tp_monitor *m,
	const struct wlr_scene_output_state_options *opts) {
	if (!m || !m->output || !m->scene_output || !m->server ||
		!m->server->renderer)
		return false;

	/* Refuse unused scene opts: timer profiling and render-pass
	 * opts->color_transform (not night-light output-state gamma). */
	if (opts && (opts->timer || opts->color_transform || opts->swapchain))
		return false;

	struct wlr_output *output = m->output;
	struct tp_scene_output_state *st = state_for(m->scene_output);
	if (!st)
		return false;

	struct tp_server *s = m->server;
	bool applying_gamma = s && m->gamma_serial != s->gamma_serial;

	if (!applying_gamma && !output->needs_frame &&
		!pixman_region32_not_empty(&m->scene_output->damage_ring.current) &&
		!pixman_region32_not_empty(&st->damage.current))
		return true;

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	if (!wlr_output_configure_primary_swapchain(output, &state,
			&output->swapchain)) {
		wlr_output_state_finish(&state);
		return false;
	}

	struct wlr_buffer *buf = wlr_swapchain_acquire(output->swapchain);
	if (!buf) {
		wlr_output_state_finish(&state);
		return false;
	}

	pixman_region32_t buffer_damage;
	pixman_region32_init(&buffer_damage);
	if (!paint_to_buffer(m, st, buf, true, true, &buffer_damage)) {
		wlr_buffer_unlock(buf);
		wlr_output_state_finish(&state);
		pixman_region32_fini(&buffer_damage);
		return false;
	}

	struct wlr_color_transform *gamma_tr = NULL;
	if (applying_gamma) {
		gamma_tr = tp_gamma_transform_for_output(s, output);
		wlr_output_state_set_color_transform(&state, gamma_tr);
	}

	wlr_output_state_set_buffer(&state, buf);
	if (pixman_region32_not_empty(&buffer_damage))
		wlr_output_state_set_damage(&state, &buffer_damage);
	bool ok = wlr_output_commit_state(output, &state);
	if (!ok && applying_gamma) {
		state.committed &= ~WLR_OUTPUT_STATE_COLOR_TRANSFORM;
		state.color_transform = NULL;
		ok = wlr_output_commit_state(output, &state);
		if (!s->gamma_fallback_warned) {
			tam_log_warn("gamma: output %s rejected color transform; "
				"committed without night-light LUT",
				output->name ? output->name : "(unnamed)");
			s->gamma_fallback_warned = true;
		}
	}
	if (applying_gamma)
		m->gamma_serial = s->gamma_serial;
	if (gamma_tr)
		wlr_color_transform_unref(gamma_tr);
	if (!ok) {
		tp_damage_ring_add_whole(&st->damage);
		wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
	}

	pixman_region32_fini(&buffer_damage);
	wlr_buffer_unlock(buf);
	wlr_output_state_finish(&state);
	return ok;
}

struct wlr_buffer *tp_scene_render_to_swapchain(struct tp_monitor *m,
	struct wlr_swapchain *swapchain) {
	if (!m || !m->output || !m->scene_output || !m->server ||
		!m->server->renderer || !swapchain)
		return NULL;

	struct tp_scene_output_state *st = state_for(m->scene_output);
	if (!st)
		return NULL;

	struct wlr_buffer *buf = wlr_swapchain_acquire(swapchain);
	if (!buf)
		return NULL;

	if (!paint_to_buffer(m, st, buf, false, true, NULL)) {
		wlr_buffer_unlock(buf);
		return NULL;
	}

	/* Caller owns the lock; acquire already locked once. */
	return buf;
}

void tp_scene_damage_layout_box(struct tp_server *server, int x, int y,
	int w, int h) {
	if (!server || w <= 0 || h <= 0)
		return;
	struct tp_monitor *m;
	wl_list_for_each(m, &server->monitors, link) {
		if (!m->output || !m->output->enabled || !m->scene_output)
			continue;
		struct wlr_box box = {.x = x, .y = y, .width = w, .height = h};
		float scale = m->output->scale > 0.0f ? m->output->scale : 1.0f;
		int trans_w = 0, trans_h = 0;
		tp_scene_trans_size(m->output->width, m->output->height,
			m->output->transform, &trans_w, &trans_h);
		tp_scene_layout_to_buffer_box(&box, m->scene_output->x,
			m->scene_output->y, scale, m->output->transform, trans_w,
			trans_h);
		if (box.width <= 0 || box.height <= 0)
			continue;
		struct tp_scene_output_state *st = state_for(m->scene_output);
		if (st)
			tp_damage_ring_add_box(&st->damage, &box);
		wlr_damage_ring_add_box(&m->scene_output->damage_ring, &box);
		wlr_output_schedule_frame(m->output);
	}
}
