/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "scene_node_private.h"

void tp_scene_buffer_set_buffer(struct tp_scene_node *node,
	struct tp_hw_buffer *buffer) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	tp_node_own_buffer(node, buffer);
	if (had)
		tp_node_damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		tp_node_damage_box(node, &now);
}

void tp_scene_buffer_set_dest_size(struct tp_scene_node *node, int width,
	int height) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (node->dst_w == width && node->dst_h == height)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	node->dst_w = width;
	node->dst_h = height;
	if (had)
		tp_node_damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		tp_node_damage_box(node, &now);
}

void tp_scene_buffer_set_transform(struct tp_scene_node *node,
	enum tp_hw_output_transform transform) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (node->transform == transform)
		return;
	node->transform = transform;
	struct tp_scene_box bounds;
	if (tp_scene_node_bounds(node, &bounds))
		tp_node_damage_box(node, &bounds);
}

void tp_scene_buffer_set_opacity(struct tp_scene_node *node, float opacity) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (opacity < 0.0f)
		opacity = 0.0f;
	if (opacity > 1.0f)
		opacity = 1.0f;
	if (node->opacity == opacity)
		return;
	node->opacity = opacity;
	struct tp_scene_box box;
	if (tp_scene_node_bounds(node, &box))
		tp_node_damage_box(node, &box);
}

void tp_scene_buffer_set_surface(struct tp_scene_node *node,
	struct tp_hw_surface *surface) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->surface = surface;
	node->wire_surface = NULL;
}

/* Keep the scene's current buffer ABI at this boundary. SHM storage belongs
 * to the compositor after release; DMA-BUF descriptors remain borrowed from
 * a locked native buffer for as long as the scene or backend uses them. */
struct wire_scene_buffer {
	struct tp_hw_buffer base;
	struct tp_wire_buffer *dmabuf;
	size_t stride;
	uint32_t format;
	unsigned char pixels[];
};

static void wire_scene_buffer_destroy(struct tp_hw_buffer *base) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	tp_wire_buffer_unlock(buffer->dmabuf);
	tp_hw_buffer_finish(base);
	free(buffer);
}

static bool wire_scene_buffer_dmabuf(struct tp_hw_buffer *base,
	struct tp_hw_dmabuf_attributes *out) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	const struct tp_wire_dmabuf *dma = tp_wire_buffer_dmabuf(buffer->dmabuf);
	if (!dma)
		return false;
	*out = (struct tp_hw_dmabuf_attributes){
		.width = dma->width, .height = dma->height, .format = dma->format,
		.modifier = dma->modifier, .n_planes = dma->planes,
	};
	for (unsigned i = 0; i < dma->planes; i++) {
		out->fd[i] = dma->fd[i];
		out->offset[i] = dma->offset[i];
		out->stride[i] = dma->stride[i];
	}
	return true;
}

static bool wire_scene_buffer_begin(struct tp_hw_buffer *base, uint32_t flags,
	void **pixels, uint32_t *format, size_t *stride) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	if (buffer->dmabuf || (flags & TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE))
		return false;
	*pixels = buffer->pixels;
	*format = buffer->format;
	*stride = buffer->stride;
	return true;
}

static void wire_scene_buffer_end(struct tp_hw_buffer *base) {
	(void)base;
}

static bool wire_scene_buffer_shm(struct tp_hw_buffer *base,
				  struct tp_hw_shm_attributes *out) {
	struct wire_scene_buffer *buffer = tp_container_of(base, buffer, base);
	if (buffer->dmabuf)
		return false;
	*out = (struct tp_hw_shm_attributes){
		.fd = -1, .width = base->width, .height = base->height,
		.format = buffer->format, .offset = 0, .stride = buffer->stride,
	};
	return true;
}

static const struct tp_hw_buffer_impl wire_scene_buffer_impl = {
	.destroy = wire_scene_buffer_destroy,
	.get_dmabuf = wire_scene_buffer_dmabuf,
	.get_shm = wire_scene_buffer_shm,
	.begin_data_ptr_access = wire_scene_buffer_begin,
	.end_data_ptr_access = wire_scene_buffer_end,
};

static bool exclusive_snapshot(struct tp_hw_buffer *b, int width, int height) {
	if (!b || b->impl != &wire_scene_buffer_impl || b->width != width || b->height != height)
		return false;
	struct wire_scene_buffer *snapshot = tp_container_of(b, snapshot, base);
	if (snapshot->dmabuf)
		return false;
	return b->locks == 1 && !b->mapped;
}

/* A single attachment in identity coordinates can refresh part of
 * the previous snapshot. A second commit before drawing still copies
 * its rows, but needs a full GPU upload to cover both commits. */
static struct tp_box32 changed_pixels(struct tp_scene_node *node,
	const struct tp_wire_surface_state *state, int width, int height) {
	if (state->has_source || state->scale != 1 || state->transform ||
		state->width != width || state->height != height ||
		node->transform || node->dst_w != width || node->dst_h != height ||
		node->src_box.x || node->src_box.y ||
		node->src_box.w != width || node->src_box.h != height)
		return (struct tp_box32){0};
	const struct tp_region *a = state->damage, *b = state->buffer_damage;
	bool da = a && tp_region_not_empty(a), db = b && tp_region_not_empty(b);
	if (da == db)
		return (struct tp_box32){0};
	struct tp_box32 r = *tp_region_extents(da ? a : b);
	if (r.x1 < 0 || r.y1 < 0 || r.x2 > width || r.y2 > height ||
		(r.x1 == 0 && r.y1 == 0 && r.x2 == width && r.y2 == height))
		return (struct tp_box32){0};
	return r;
}

static struct tp_hw_buffer *wire_scene_attach(struct tp_wire_surface *surface,
	struct tp_wire_buffer *source, struct tp_scene_node *node) {
	struct tp_hw_buffer *previous = node->buffer_locked ? node->buffer : NULL;
	int32_t width, height;
	tp_wire_buffer_size(source, &width, &height);
	bool dma = tp_wire_buffer_dmabuf(source) != NULL;
	size_t pitch = (size_t)width * 4;
	if (!pitch || (size_t)height > (SIZE_MAX - sizeof(struct wire_scene_buffer)) / pitch)
		return NULL;
	size_t bytes = dma ? 0 : pitch * height;
	bool reuse = !dma && exclusive_snapshot(previous, width, height);
	struct wire_scene_buffer *buffer = reuse ? tp_container_of(previous, buffer, base) :
		malloc(sizeof(*buffer) + bytes);
	if (!buffer)
		return NULL;
	if (dma) {
		buffer->dmabuf = tp_wire_buffer_lock(source);
	} else {
		struct tp_box32 r = {0};
		uint32_t format = 0;
		if (reuse && node->wire_surface == surface) {
			r = changed_pixels(node, tp_wire_surface_current(surface), width, height);
			format = buffer->format == DRM_FORMAT_ARGB8888 ?
				WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
		}
		if (!tp_wire_surface_snapshot_shm(surface, buffer->pixels, bytes, &format, &r)) {
			if (!reuse)
				free(buffer);
			return NULL;
		}
		node->upload_box = node->cached_tex_dirty ? (struct tp_box32){0} : r;
		buffer->dmabuf = NULL;
		buffer->stride = pitch;
		buffer->format = format == WL_SHM_FORMAT_ARGB8888 ?
			DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
	}
	if (!reuse)
		tp_hw_buffer_init(&buffer->base, &wire_scene_buffer_impl, width, height);
	return &buffer->base;
}

void tp_scene_buffer_set_wire_peer(struct tp_scene_node *node, struct tp_wire_surface *surface) {
	if (node && node->kind == TP_SNODE_BUFFER)
		node->wire_surface = surface;
}

bool tp_scene_buffer_apply_wire(struct tp_scene_node *node,
	struct tp_wire_surface *surface) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return false;
	const struct tp_wire_surface_state *state = surface ?
		tp_wire_surface_current(surface) : NULL;
	bool has_buffer = state && state->buffer;
	bool changed = node->wire_surface != surface ||
		(state && node->wire_attachment != state->attachment);
	struct tp_hw_buffer *new_buffer = NULL;
	if (has_buffer && (changed || !node->buffer)) {
		new_buffer = wire_scene_attach(surface, state->buffer, node);
		if (!new_buffer)
			return false;
	}

	struct tp_scene_box old = {0};
	bool had = tp_scene_node_bounds(node, &old);
	enum tp_hw_output_transform transform = state ? state->transform : WL_OUTPUT_TRANSFORM_NORMAL;
	struct tp_frect source = {0};
	struct tp_hw_buffer *buffer = new_buffer ? new_buffer : node->buffer;
	if (has_buffer) {
		source.w = buffer->width;
		source.h = buffer->height;
	}
	if (has_buffer && state->has_source) {
		struct tp_frect crop = {
			state->source[0] * state->scale, state->source[1] * state->scale,
			state->source[2] * state->scale, state->source[3] * state->scale,
		};
		int width = buffer->width, height = buffer->height;
		tp_transform_coords(transform, &width, &height);
		tp_frect_transform(&source, &crop, tp_transform_invert(transform),
			width, height);
	}
	bool buffer_dirty = state && state->buffer_damage && tp_region_not_empty(state->buffer_damage);
	bool identity = has_buffer && !state->has_source && state->scale == 1 &&
		transform == WL_OUTPUT_TRANSFORM_NORMAL && state->width == buffer->width &&
		state->height == buffer->height;
	bool full_damage = node->wire_surface != surface || !state ||
		(node->buffer != NULL) != has_buffer || node->dst_w != state->width ||
		node->dst_h != state->height || node->transform != transform ||
		memcmp(&node->src_box, &source, sizeof(source)) != 0 ||
		(buffer_dirty && !identity);
	if (new_buffer && new_buffer == node->buffer) {
		node->cached_tex_dirty = true;
		new_buffer = NULL; /* Existing owner and lock are unchanged. */
	} else if (new_buffer && node->cached_tex && node->buffer &&
		!tp_wire_buffer_dmabuf(state->buffer) &&
		node->buffer->width == new_buffer->width && node->buffer->height == new_buffer->height) {
		tp_node_swap_buffer(node, new_buffer);
		node->cached_tex_dirty = true;
	} else if (new_buffer || !has_buffer) {
		tp_node_own_buffer(node, new_buffer);
	}
	if (new_buffer)
		tp_hw_buffer_drop(new_buffer);
	node->surface = NULL;
	node->wire_surface = surface;
	node->wire_attachment = state ? state->attachment : 0;
	node->dst_w = state ? state->width : 0;
	node->dst_h = state ? state->height : 0;
	node->transform = transform;
	node->src_box = source;
	struct tp_scene_box now;
	bool has = tp_scene_node_bounds(node, &now);
	if (full_damage) {
		if (had)
			tp_node_damage_box(node, &old);
		if (has)
			tp_node_damage_box(node, &now);
	} else if (has) {
		const struct tp_region *regions[] = {state->damage,
			identity ? state->buffer_damage : NULL};
		for (size_t pass = 0; pass < sizeof(regions) / sizeof(regions[0]); pass++) {
			if (!regions[pass])
				continue;
			size_t count;
			const struct tp_box32 *rects = tp_region_rectangles(regions[pass], &count);
			for (size_t i = 0; i < count; i++) {
				const struct tp_box32 *r = &rects[i];
				int x1 = r->x1 < 0 ? 0 : r->x1;
				int y1 = r->y1 < 0 ? 0 : r->y1;
				int x2 = r->x2 > now.w ? now.w : r->x2;
				int y2 = r->y2 > now.h ? now.h : r->y2;
				if (x1 < x2 && y1 < y2) {
					struct tp_scene_box box = {
						now.x + x1, now.y + y1, x2 - x1, y2 - y1, true,
					};
					tp_node_damage_box(node, &box);
				}
			}
		}
	}
	return true;
}

void tp_scene_buffer_set_source_box(struct tp_scene_node *node,
	const struct tp_frect *box) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	if (!box || box->w <= 0 || box->h <= 0) {
		bool had_box = node->src_box.w > 0 || node->src_box.h > 0;
		node->src_box = (struct tp_frect){0};
		if (had_box) {
			struct tp_scene_box bounds;
			if (tp_scene_node_bounds(node, &bounds))
				tp_node_damage_box(node, &bounds);
		}
		return;
	}
	if (memcmp(&node->src_box, box, sizeof(*box)) == 0)
		return;
	node->src_box = *box;
	struct tp_scene_box bounds;
	if (tp_scene_node_bounds(node, &bounds))
		tp_node_damage_box(node, &bounds);
}

void tp_scene_buffer_source_box(const struct tp_scene_node *node,
	struct tp_frect *out) {
	if (!out)
		return;
	if (!node || node->kind != TP_SNODE_BUFFER)
		*out = (struct tp_frect){0};
	else
		*out = node->src_box;
}

void tp_scene_buffer_set_point_accepts(struct tp_scene_node *node,
	tp_scene_point_accepts_fn fn) {
	if (!node || node->kind != TP_SNODE_BUFFER)
		return;
	node->point_accepts = fn;
}

void tp_scene_rect_set_size(struct tp_scene_node *node, int width, int height) {
	if (!node || node->kind != TP_SNODE_RECT || width < 0 || height < 0)
		return;
	if (node->w == width && node->h == height)
		return;
	struct tp_scene_box old;
	bool had = tp_scene_node_bounds(node, &old);
	node->w = width;
	node->h = height;
	if (had)
		tp_node_damage_box(node, &old);
	struct tp_scene_box now;
	if (tp_scene_node_bounds(node, &now))
		tp_node_damage_box(node, &now);
}

void tp_scene_rect_set_color(struct tp_scene_node *node, const float color[4]) {
	if (!node || node->kind != TP_SNODE_RECT || !color ||
		memcmp(node->color, color, sizeof(node->color)) == 0)
		return;
	memcpy(node->color, color, sizeof(node->color));
	struct tp_scene_box box;
	if (tp_scene_node_bounds(node, &box))
		tp_node_damage_box(node, &box);
}
