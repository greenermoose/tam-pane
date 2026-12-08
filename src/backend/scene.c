/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.20: scene present behind TAM_PANE_SCENE (default tam). */
#include "tam-pane/scene.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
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

static struct wl_list scene_states = {&scene_states, &scene_states};
static bool states_inited;

bool tp_scene_env_valid(bool *out_use_tam) {
	const char *choice = getenv("TAM_PANE_SCENE");
	bool use_tam = !choice || !*choice || strcmp(choice, "tam") == 0;
	if (out_use_tam)
		*out_use_tam = use_tam;
	if (!choice || !*choice || strcmp(choice, "wlr") == 0 ||
		strcmp(choice, "tam") == 0)
		return true;
	tam_log_error("unknown TAM_PANE_SCENE='%s' (expected 'wlr' or 'tam')",
		choice);
	return false;
}

bool tp_scene_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_scene_env_valid(&use_tam))
		return false;
	return use_tam;
}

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

static void collect_nodes(struct tp_scene_output_state *st,
	struct wlr_scene_node *node, int lx, int ly, const struct wlr_box *box) {
	if (!node->enabled)
		return;
	lx += node->x;
	ly += node->y;

	if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link)
			collect_nodes(st, child, lx, ly, box);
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

static void logical_to_buffer_box(struct wlr_box *box, float scale,
	int so_x, int so_y) {
	box->x = (int)round((box->x - so_x) * scale);
	box->y = (int)round((box->y - so_y) * scale);
	box->width = (int)round(box->width * scale);
	box->height = (int)round(box->height * scale);
}

static void paint_entries(struct tp_scene_output_state *st,
	struct wlr_render_pass *pass, struct wlr_renderer *renderer,
	struct wlr_output *output, float scale, const pixman_region32_t *damage) {
	struct wlr_scene_output *so = st->scene_output;
	/* collect_nodes appends bottom-to-top (wlroots rendering order). Paint
	 * forward so overlay layer popups (dock applets) stay on top. Painting
	 * reverse covered them under windows and wallpaper (B18). */
	for (size_t i = 0; i < st->entry_len; i++) {
		struct tp_scene_entry *e = &st->entries[i];
		struct wlr_scene_node *node = e->node;
		if (node->type == WLR_SCENE_NODE_RECT) {
			struct wlr_scene_rect *rect = wlr_scene_rect_from_node(node);
			struct wlr_box dst = {
				.x = e->lx,
				.y = e->ly,
				.width = rect->width,
				.height = rect->height,
			};
			logical_to_buffer_box(&dst, scale, so->x, so->y);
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
			struct wlr_box dmg_box = {
				.x = (int)round((e->lx - so->x) * scale),
				.y = (int)round((e->ly - so->y) * scale),
				.width = (int)round(w * scale),
				.height = (int)round(h * scale),
			};
			tp_damage_ring_add_box(&st->damage, &dmg_box);
			continue;
		}

		struct wlr_box dst = {.x = e->lx, .y = e->ly, .width = w, .height = h};
		logical_to_buffer_box(&dst, scale, so->x, so->y);
		float alpha = sb->opacity;
		enum wl_output_transform transform =
			wlr_output_transform_invert(sb->transform);
		transform = wlr_output_transform_compose(transform, output->transform);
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

bool tp_scene_commit_output(struct tp_monitor *m,
	const struct wlr_scene_output_state_options *opts) {
	if (!m || !m->output || !m->scene_output || !m->server ||
		!m->server->renderer)
		return false;

	if (opts && (opts->timer || opts->color_transform || opts->swapchain))
		return false;

	struct wlr_output *output = m->output;
	if (output->transform != WL_OUTPUT_TRANSFORM_NORMAL)
		return false;

	struct tp_scene_output_state *st = state_for(m->scene_output);
	if (!st)
		return false;

	if (!output->needs_frame &&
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

	float scale = output->scale > 0.0f ? output->scale : 1.0f;
	tp_damage_ring_set_size(&st->damage, buf->width, buf->height);
	tp_damage_ring_add(&st->damage, &m->scene_output->damage_ring.current);

	int logical_w = (int)round(buf->width / scale);
	int logical_h = (int)round(buf->height / scale);
	struct wlr_box out_box = {
		.x = m->scene_output->x,
		.y = m->scene_output->y,
		.width = logical_w,
		.height = logical_h,
	};

	st->entry_len = 0;
	collect_nodes(st, &m->server->scene->tree.node, 0, 0, &out_box);

	pixman_region32_t buffer_damage;
	pixman_region32_init(&buffer_damage);
	tp_damage_ring_rotate(&st->damage, buf, &buffer_damage);
	/* Also advance wlroots' ring so its current does not grow forever. */
	pixman_region32_t wlr_damage;
	pixman_region32_init(&wlr_damage);
	wlr_damage_ring_rotate_buffer(&m->scene_output->damage_ring, buf,
		&wlr_damage);
	pixman_region32_union(&buffer_damage, &buffer_damage, &wlr_damage);
	pixman_region32_fini(&wlr_damage);
	pixman_region32_intersect_rect(&buffer_damage, &buffer_damage, 0, 0,
		(unsigned)buf->width, (unsigned)buf->height);

	struct wlr_buffer_pass_options pass_opts = {0};
	struct wlr_render_pass *pass =
		wlr_renderer_begin_buffer_pass(m->server->renderer, buf, &pass_opts);
	if (!pass) {
		tp_damage_ring_add_whole(&st->damage);
		wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
		pixman_region32_fini(&buffer_damage);
		wlr_buffer_unlock(buf);
		wlr_output_state_finish(&state);
		return false;
	}

	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = {.width = buf->width, .height = buf->height},
		.color = {.r = 0, .g = 0, .b = 0, .a = 1},
		.clip = &buffer_damage,
	});
	paint_entries(st, pass, m->server->renderer, output, scale,
		&buffer_damage);
	wlr_output_add_software_cursors_to_render_pass(output, pass,
		&buffer_damage);

	if (!wlr_render_pass_submit(pass)) {
		tp_damage_ring_add_whole(&st->damage);
		wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
		pixman_region32_fini(&buffer_damage);
		wlr_buffer_unlock(buf);
		wlr_output_state_finish(&state);
		return false;
	}

	wlr_output_state_set_buffer(&state, buf);
	if (pixman_region32_not_empty(&buffer_damage))
		wlr_output_state_set_damage(&state, &buffer_damage);
	bool ok = wlr_output_commit_state(output, &state);
	if (!ok) {
		tp_damage_ring_add_whole(&st->damage);
		wlr_damage_ring_add_whole(&m->scene_output->damage_ring);
	}

	pixman_region32_fini(&buffer_damage);
	wlr_buffer_unlock(buf);
	wlr_output_state_finish(&state);
	return ok;
}
