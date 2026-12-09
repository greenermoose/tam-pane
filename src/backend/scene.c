/* SPDX-License-Identifier: GPL-3.0-or-later */
/* P6 0.7.44: sole scene present with gamma, freeze snapshots, and transforms. */
#include "tam-pane/cursor.h"
#include "tam-pane/scene.h"
#include "tam-pane/gamma.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include <math.h>
#include <stdint.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/render/pass.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_output.h>
#include "tam-pane/output_layout.h"
#include <wlr/types/wlr_presentation_time.h>

struct tp_scene_entry {
	struct tp_scene_node *tp;
	int lx, ly;
};

struct tp_scene_output_state {
	struct wl_list link;
	struct tp_monitor *monitor;
	struct tp_damage_ring damage;
	struct tp_swapchain swapchain;
	struct tp_scene_entry *entries;
	size_t entry_len;
	size_t entry_cap;
	struct wl_listener damage_listener;
	struct wl_listener needs_frame;
	struct wl_listener commit;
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

/* Step-tagged commit failure evidence (B41): the aggregate
 * "frame commit failed" line in monitor.c carries no cause, and
 * most steps fail silently. Log which step failed, rate-limited
 * globally to one line per 10 s so a failure burst stays readable. */
static void log_commit_step_fail(const char *step,
		struct wlr_output *output) {
	static double last_logged_ms;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	double now = (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
	if (last_logged_ms != 0.0 && now - last_logged_ms < 10000.0)
		return;
	last_logged_ms = now;
	tam_log_warn("output %s: scene commit step failed: %s",
		output && output->name ? output->name : "(unnamed)", step);
}

static void free_output_state(struct tp_scene_output_state *st) {
	wl_list_remove(&st->link);
	struct wl_listener *ls[] = {
		&st->damage_listener, &st->needs_frame, &st->commit, &st->destroy,
	};
	for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++) {
		if (ls[i]->notify) {
			wl_list_remove(&ls[i]->link);
			ls[i]->notify = NULL;
		}
	}
	tp_swapchain_finish(&st->swapchain);
	tp_damage_ring_finish(&st->damage);
	free(st->entries);
	free(st);
}

static void on_output_damage(struct wl_listener *listener, void *data) {
	struct tp_scene_output_state *st =
		wl_container_of(listener, st, damage_listener);
	struct wlr_output *output = st->monitor ? st->monitor->output : NULL;
	struct wlr_output_event_damage *ev = data;
	if (!output || !ev || !ev->damage)
		return;
	int width = 0, height = 0;
	tp_transformed_size(output->width, output->height,
			output->transform, &width, &height);
	enum wl_output_transform inv =
		tp_transform_invert(output->transform);
	struct tp_rect out_bounds = {
		.x = 0, .y = 0, .w = output->width, .h = output->height
	};
	int nrects = 0;
	pixman_box32_t *rects =
		pixman_region32_rectangles((pixman_region32_t *)ev->damage, &nrects);
	bool any = false;
	for (int i = 0; i < nrects; i++) {
		struct tp_rect box = {
			.x = rects[i].x1,
			.y = rects[i].y1,
			.w = rects[i].x2 - rects[i].x1,
			.h = rects[i].y2 - rects[i].y1,
		};
		tp_rect_transform(&box, &box, inv, width, height);
		if (!tp_rect_intersection(&box, &box, &out_bounds))
			continue;
		tp_damage_ring_add_box(&st->damage, &box);
		any = true;
	}
	if (any)
		wlr_output_schedule_frame(output);
}

static void on_output_needs_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_scene_output_state *st =
		wl_container_of(listener, st, needs_frame);
	if (st->monitor && st->monitor->output)
		wlr_output_schedule_frame(st->monitor->output);
}

static void on_output_commit(struct wl_listener *listener, void *data) {
	struct tp_scene_output_state *st =
		wl_container_of(listener, st, commit);
	struct wlr_output_event_commit *ev = data;
	if (!ev || !ev->state)
		return;
	uint32_t geom_mask = WLR_OUTPUT_STATE_TRANSFORM | WLR_OUTPUT_STATE_SCALE |
		WLR_OUTPUT_STATE_SUBPIXEL | WLR_OUTPUT_STATE_MODE |
		WLR_OUTPUT_STATE_ENABLED;
	if (ev->state->committed & geom_mask)
		tp_damage_ring_add_whole(&st->damage);
}

static void on_output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_scene_output_state *st =
		wl_container_of(listener, st, destroy);
	free_output_state(st);
}

static struct tp_scene_output_state *state_for(struct tp_monitor *monitor) {
	if (!monitor || !monitor->output)
		return NULL;
	if (!states_inited) {
		wl_list_init(&scene_states);
		states_inited = true;
	}
	struct tp_scene_output_state *st;
	wl_list_for_each(st, &scene_states, link) {
		if (st->monitor == monitor)
			return st;
	}
	/* After abandon + layout_remove, node destroy damage must not reattach a
	 * destroy listener onto the dying output (B12 / wlr_output_finish). */
	if (monitor->server && monitor->server->output_layout &&
		!tp_output_layout_get(monitor->server->output_layout,
			monitor->output))
		return NULL;
	st = calloc(1, sizeof(*st));
	if (!st)
		return NULL;
	st->monitor = monitor;
	tp_damage_ring_init(&st->damage);
	tp_damage_ring_add_whole(&st->damage);
	st->damage_listener.notify = on_output_damage;
	wl_signal_add(&monitor->output->events.damage, &st->damage_listener);
	st->needs_frame.notify = on_output_needs_frame;
	wl_signal_add(&monitor->output->events.needs_frame, &st->needs_frame);
	st->commit.notify = on_output_commit;
	wl_signal_add(&monitor->output->events.commit, &st->commit);
	st->destroy.notify = on_output_destroy;
	wl_signal_add(&monitor->output->events.destroy, &st->destroy);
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
	const struct tp_rect *box;
	int base_x, base_y;
};

static void collect_tp_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *user) {
	struct tp_scene_collect_tp *c = user;
	lx += c->base_x;
	ly += c->base_y;
	int w = 0, h = 0;
	tp_scene_node_wh(leaf, &w, &h);
	if (w <= 0 || h <= 0)
		return;
	struct tp_rect node_box = {.x = lx, .y = ly, .w = w, .h = h};
	struct tp_rect hit;
	if (!tp_rect_intersection(&hit, &node_box, c->box))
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
	const struct tp_rect *box) {
	struct tp_scene_collect_tp ctx = {
		.st = st,
		.box = box,
		.base_x = 0,
		.base_y = 0,
	};
	tp_scene_visit_anchored(server, layer, anchor, collect_tp_leaf, &ctx);
}

/* Owned textures acquired during paint, destroyed only after the
 * pass submits. Immediate-draw GLES2 passes would tolerate an
 * earlier destroy, but the accumulative pass contract keeps ops
 * alive until submit; holding to submit is correct for both. */
struct deferred_texture {
	struct wlr_texture *tex;
	struct wl_list link;
};

static void destroy_deferred_textures(struct wl_list *deferred) {
	struct deferred_texture *dt, *tmp;
	wl_list_for_each_safe(dt, tmp, deferred, link) {
		wl_list_remove(&dt->link);
		wlr_texture_destroy(dt->tex);
		free(dt);
	}
}

static void paint_entries(struct tp_scene_output_state *st,
	struct wlr_render_pass *pass, struct wlr_renderer *renderer,
	struct wlr_output *output, const struct tp_scene_paint_ctx *ctx,
	const pixman_region32_t *damage, bool track_own_damage,
	struct wl_list *deferred) {
	/* Entries are bottom-to-top. Paint forward so overlay popups stay above. */
	for (size_t i = 0; i < st->entry_len; i++) {
		struct tp_scene_entry *e = &st->entries[i];
		int w = 0, h = 0;
		tp_scene_node_wh(e->tp, &w, &h);
		if (w <= 0 || h <= 0)
			continue;
		struct tp_rect dst = {
			.x = e->lx, .y = e->ly, .w = w, .h = h,
		};
		tp_scene_layout_to_buffer_box(&dst, ctx->so_x, ctx->so_y, ctx->scale,
			ctx->transform, ctx->trans_width, ctx->trans_height);
		if (tp_scene_node_kind(e->tp) == TP_SNODE_RECT) {
			float color[4];
			tp_scene_rect_color(e->tp, color);
			wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
				.box = {.x = dst.x, .y = dst.y,
					.width = dst.w, .height = dst.h},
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
			struct wlr_client_buffer *client = wlr_client_buffer_get(buffer);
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
		enum wl_output_transform transform = tp_transform_invert(
			tp_scene_node_transform(e->tp));
		transform = tp_transform_compose(transform, ctx->transform);
		struct tp_frect src_box;
		tp_scene_buffer_source_box(e->tp, &src_box);
		wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
			.texture = tex,
			.src_box = {.x = src_box.x, .y = src_box.y,
				.width = src_box.w, .height = src_box.h},
			.dst_box = {.x = dst.x, .y = dst.y,
				.width = dst.w, .height = dst.h},
			.alpha = alpha < 1.0f ? &alpha : NULL,
			.clip = damage,
			.transform = transform,
		});
		if (surf)
			wlr_presentation_surface_textured_on_output(surf, output);
		if (owned) {
			struct deferred_texture *dt = malloc(sizeof(*dt));
			if (dt) {
				dt->tex = tex;
				wl_list_insert(deferred, &dt->link);
			} else {
				wlr_texture_destroy(tex);
			}
		}
	}
}

static void fill_paint_ctx(struct tp_scene_paint_ctx *ctx,
	struct tp_monitor *m, int buf_w, int buf_h) {
	struct wlr_output *output = m->output;
	ctx->scale = output->scale > 0.0f ? output->scale : 1.0f;
	ctx->transform = output->transform;
	ctx->so_x = m->area.x;
	ctx->so_y = m->area.y;
	tp_scene_trans_size(buf_w, buf_h, ctx->transform, &ctx->trans_width,
		&ctx->trans_height);
}

/* Paint scene into buf. rotate_damage advances the on-screen ring.
 * Snapshot path passes false and paints the whole buffer. */
static bool paint_to_buffer(struct tp_monitor *m,
	struct tp_scene_output_state *st, struct wlr_buffer *buf,
	bool rotate_damage, bool software_cursors, pixman_region32_t *out_damage) {
	struct wlr_output *output = m->output;
	struct tp_scene_paint_ctx ctx;
	fill_paint_ctx(&ctx, m, buf->width, buf->height);

	struct tp_rect out_box;
	tp_scene_logical_viewport(&out_box, ctx.so_x, ctx.so_y, buf->width,
		buf->height, ctx.scale, ctx.transform);

	st->entry_len = 0;
	for (int layer = 0; layer < TP_LAYER_COUNT; layer++) {
		if (!m->server->layer_enabled[layer])
			continue;
		collect_anchored(st, m->server, layer, TP_SCENE_ANCHOR_BEFORE,
			&out_box);
		collect_anchored(st, m->server, layer, TP_SCENE_ANCHOR_AFTER,
			&out_box);
	}

	/* On-screen frames update surface enter/leave and preferred scale.
	 * Freeze snapshots skip this so they do not change membership. */
	if (rotate_damage) {
		tp_scene_surface_outputs_begin(output);
		for (size_t i = 0; i < st->entry_len; i++)
			tp_scene_surface_outputs_mark(output,
				tp_scene_node_surface(st->entries[i].tp));
		tp_scene_surface_outputs_end(output);
	}

	pixman_region32_t buffer_damage;
	pixman_region32_init(&buffer_damage);
	if (rotate_damage) {
		tp_damage_ring_set_size(&st->damage, buf->width, buf->height);
		tp_damage_ring_rotate(&st->damage, buf, &buffer_damage);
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
		log_commit_step_fail("begin buffer pass", output);
		if (rotate_damage)
			tp_damage_ring_add_whole(&st->damage);
		pixman_region32_fini(&buffer_damage);
		return false;
	}

	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = {.width = buf->width, .height = buf->height},
		.color = {.r = 0, .g = 0, .b = 0, .a = 1},
		.clip = &buffer_damage,
	});
	struct wl_list deferred;
	wl_list_init(&deferred);
	paint_entries(st, pass, m->server->renderer, output, &ctx, &buffer_damage,
		rotate_damage, &deferred);
	if (software_cursors && m->server && m->server->cursor)
		tp_cursor_add_to_render_pass(m->server->cursor, pass, output,
			&buffer_damage);

	bool submitted = wlr_render_pass_submit(pass);
	destroy_deferred_textures(&deferred);
	if (!submitted) {
		log_commit_step_fail("pass submit", output);
		if (rotate_damage)
			tp_damage_ring_add_whole(&st->damage);
		pixman_region32_fini(&buffer_damage);
		return false;
	}

	if (out_damage)
		pixman_region32_copy(out_damage, &buffer_damage);
	pixman_region32_fini(&buffer_damage);
	return true;
}

bool tp_scene_commit_output(struct tp_monitor *m) {
	if (!m || !m->output || !m->server || !m->server->renderer)
		return false;

	struct wlr_output *output = m->output;
	struct tp_scene_output_state *st = state_for(m);
	if (!st)
		return false;

	struct tp_server *s = m->server;
	struct wlr_gamma_control_v1 *client_gamma =
		s->gamma_mgr ? wlr_gamma_control_manager_v1_get_control(s->gamma_mgr,
			output) : NULL;
	bool applying_gamma =
		!client_gamma && m->gamma_serial != s->gamma_serial;

	if (!applying_gamma && !output->needs_frame &&
		!pixman_region32_not_empty(&st->damage.current))
		return true;

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	if (!tp_swapchain_configure_output(&st->swapchain, output,
			s->allocator, &state)) {
		log_commit_step_fail("configure swapchain", output);
		wlr_output_state_finish(&state);
		return false;
	}

	struct wlr_buffer *buf = tp_swapchain_acquire(&st->swapchain);
	if (!buf) {
		log_commit_step_fail("acquire swapchain buffer", output);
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

	wlr_output_state_set_buffer(&state, buf);
	if (pixman_region32_not_empty(&buffer_damage))
		wlr_output_state_set_damage(&state, &buffer_damage);
	bool ok = tp_gamma_commit_output(s, m, &state);
	if (!ok) {
		log_commit_step_fail("commit output state", output);
		tp_damage_ring_add_whole(&st->damage);
	}

	pixman_region32_fini(&buffer_damage);
	wlr_buffer_unlock(buf);
	wlr_output_state_finish(&state);
	return ok;
}

struct wlr_buffer *tp_scene_render_to_swapchain(struct tp_monitor *m,
	struct tp_swapchain *swapchain) {
	if (!m || !m->output || !m->server || !m->server->renderer || !swapchain)
		return NULL;

	struct tp_scene_output_state *st = state_for(m);
	if (!st)
		return NULL;

	struct wlr_buffer *buf = tp_swapchain_acquire(swapchain);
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
		if (!m->output || !m->output->enabled || m->disabled)
			continue;
		if (server->output_layout &&
			!tp_output_layout_get(server->output_layout, m->output))
			continue;
		struct tp_rect box = {.x = x, .y = y, .w = w, .h = h};
		float scale = m->output->scale > 0.0f ? m->output->scale : 1.0f;
		int trans_w = 0, trans_h = 0;
		tp_scene_trans_size(m->output->width, m->output->height,
			m->output->transform, &trans_w, &trans_h);
		tp_scene_layout_to_buffer_box(&box, m->area.x, m->area.y, scale,
			m->output->transform, trans_w,
			trans_h);
		if (floorf(scale) != scale) {
			box.x -= 1;
			box.y -= 1;
			box.w += 2;
			box.h += 2;
		}
		struct tp_rect out_bounds = {
			.x = 0, .y = 0,
			.w = m->output->width, .h = m->output->height,
		};
		if (!tp_rect_intersection(&box, &box, &out_bounds))
			continue;
		struct tp_scene_output_state *st = state_for(m);
		if (st)
			tp_damage_ring_add_box(&st->damage, &box);
		wlr_output_schedule_frame(m->output);
	}
}

struct tp_damage_ring *tp_scene_output_damage_ring(struct tp_monitor *m) {
	struct tp_scene_output_state *st = state_for(m);
	return st ? &st->damage : NULL;
}

struct tp_swapchain *tp_scene_output_swapchain(struct tp_monitor *m) {
	struct tp_scene_output_state *st = state_for(m);
	return st ? &st->swapchain : NULL;
}

void tp_scene_output_abandon(struct tp_monitor *m) {
	if (!m)
		return;
	if (m->output)
		tp_scene_surface_outputs_abandon(m->output);
	if (!states_inited)
		return;
	struct tp_scene_output_state *st, *tmp;
	wl_list_for_each_safe(st, tmp, &scene_states, link) {
		if (st->monitor != m)
			continue;
		free_output_state(st);
		return;
	}
}

void tp_scene_damage_output(struct tp_monitor *m) {
	if (!m || !m->output || !m->output->enabled || m->disabled)
		return;
	struct tp_damage_ring *ring = tp_scene_output_damage_ring(m);
	if (ring)
		tp_damage_ring_add_whole(ring);
	wlr_output_schedule_frame(m->output);
}
