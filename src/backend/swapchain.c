/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own output swapchain (P6 0.7.54). Slot lifecycle mirrors wlroots
 * render/swapchain.c (MIT); the output configure step mirrors
 * types/output/swapchain.c including its test and implicit-modifier
 * retry. Format copy/intersect helpers are local reimplementations
 * of wlroots' private drm_format_set helpers. See UPSTREAM.md. */
#include "tam-pane/buffer.h"
#include "tam-pane/swapchain.h"

#include <drm/drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* Exported by libwlroots but declared only in its internal headers
 * (same situation as wlr_shm_allocator_create in gbm_allocator.c). */
const struct tp_hw_drm_format_set *tp_hw_renderer_get_render_formats(
	struct tp_hw_renderer *renderer);
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>
#endif

void tp_swapchain_init(struct tp_swapchain *sc) {
	if (sc)
		memset(sc, 0, sizeof(*sc));
}

static void slot_reset(struct tp_swapchain_slot *slot) {
	if (slot->acquired)
		tp_list_remove(&slot->release.link);
	tp_buffer_drop(slot->buffer);
	*slot = (struct tp_swapchain_slot){0};
}

static void slots_reset(struct tp_swapchain *sc) {
	for (size_t i = 0; i < TP_SWAPCHAIN_CAP; i++)
		slot_reset(&sc->slots[i]);
	sc->cursor = 0;
}

void tp_swapchain_finish(struct tp_swapchain *sc) {
	if (!sc)
		return;
	slots_reset(sc);
	tp_hw_drm_format_finish(&sc->format);
	memset(sc, 0, sizeof(*sc));
}

static bool format_copy(struct tp_hw_drm_format *dst,
		const struct tp_hw_drm_format *src) {
	struct tp_hw_drm_format tmp = {0};
	tmp.format = src->format;
	tmp.len = src->len;
	tmp.capacity = src->len;
	if (src->len > 0) {
		tmp.modifiers = malloc(src->len * sizeof(uint64_t));
		if (!tmp.modifiers)
			return false;
		memcpy(tmp.modifiers, src->modifiers,
			src->len * sizeof(uint64_t));
	}
	tp_hw_drm_format_finish(dst);
	*dst = tmp;
	return true;
}

static bool format_has(const struct tp_hw_drm_format *fmt, uint64_t modifier) {
	for (size_t i = 0; i < fmt->len; i++) {
		if (fmt->modifiers[i] == modifier)
			return true;
	}
	return false;
}

static bool format_intersect(struct tp_hw_drm_format *dst,
		const struct tp_hw_drm_format *a, const struct tp_hw_drm_format *b) {
	struct tp_hw_drm_format tmp = {0};
	tmp.format = a->format;
	size_t cap = a->len < b->len ? a->len : b->len;
	if (cap > 0) {
		tmp.modifiers = malloc(cap * sizeof(uint64_t));
		if (!tmp.modifiers)
			return false;
		tmp.capacity = cap;
	}
	for (size_t i = 0; i < a->len; i++) {
		if (!format_has(b, a->modifiers[i]))
			continue;
		tmp.modifiers[tmp.len++] = a->modifiers[i];
	}
	if (tmp.len == 0) {
		tp_hw_drm_format_finish(&tmp);
		return false;
	}
	tp_hw_drm_format_finish(dst);
	*dst = tmp;
	return true;
}

static bool format_equals(const struct tp_hw_drm_format *a,
		const struct tp_hw_drm_format *b) {
	if (a->format != b->format || a->len != b->len)
		return false;
	if (a->len == 0)
		return true;
	return memcmp(a->modifiers, b->modifiers,
		a->len * sizeof(uint64_t)) == 0;
}

bool tp_swapchain_matches(const struct tp_swapchain *sc, int width,
		int height, uint32_t format) {
	return sc && sc->inited && sc->width == width && sc->height == height &&
		sc->format.format == format;
}

bool tp_swapchain_configure(struct tp_swapchain *sc,
		struct tp_hw_allocator *allocator, int width, int height,
		const struct tp_hw_drm_format *format) {
	if (!sc || !allocator || !format || width <= 0 || height <= 0)
		return false;
	if (sc->inited && sc->allocator == allocator && sc->width == width &&
			sc->height == height && format_equals(&sc->format, format))
		return true;
	struct tp_hw_drm_format copy = {0};
	if (!format_copy(&copy, format))
		return false;
	slots_reset(sc);
	tp_hw_drm_format_finish(&sc->format);
	sc->format = copy;
	sc->allocator = allocator;
	sc->width = width;
	sc->height = height;
	sc->inited = true;
	return true;
}

static void slot_handle_release(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_swapchain_slot *slot =
		tp_container_of(listener, slot, release);
	tp_list_remove(&slot->release.link);
	slot->acquired = false;
}

static struct tp_hw_buffer *slot_acquire(struct tp_swapchain *sc,
		struct tp_swapchain_slot *slot, size_t index) {
	slot->acquired = true;
	slot->release.notify = slot_handle_release;
	tp_signal_add(&slot->buffer->events.release, &slot->release);
	sc->cursor = (uint8_t)((index + 1) % TP_SWAPCHAIN_CAP);
	return tp_buffer_lock(slot->buffer);
}

struct tp_hw_buffer *tp_swapchain_acquire(struct tp_swapchain *sc) {
	if (!sc || !sc->inited || !sc->allocator)
		return NULL;
	struct tp_swapchain_slot *empty_slot = NULL;
	size_t empty_index = 0;
	/* Prefer an existing free buffer (starting at the cursor, so
	 * steady rotation is O(1)); allocate only when none is free. */
	for (size_t k = 0; k < TP_SWAPCHAIN_CAP; k++) {
		size_t i = (sc->cursor + k) % TP_SWAPCHAIN_CAP;
		struct tp_swapchain_slot *slot = &sc->slots[i];
		if (slot->acquired)
			continue;
		if (slot->buffer)
			return slot_acquire(sc, slot, i);
		if (!empty_slot) {
			empty_slot = slot;
			empty_index = i;
		}
	}
	if (!empty_slot) {
		tam_log_error("tp swapchain: no free buffer slot");
		return NULL;
	}
	empty_slot->buffer = tp_hw_allocator_create_buffer(sc->allocator,
		sc->width, sc->height, &sc->format);
	if (!empty_slot->buffer) {
		tam_log_error("tp swapchain: failed to allocate %dx%d buffer",
			sc->width, sc->height);
		return NULL;
	}
	return slot_acquire(sc, empty_slot, empty_index);
}

/* ---- Output configure (mirrors wlr_output_configure_primary_swapchain) ---- */

static void pending_resolution(struct tp_hw_output *output,
		const struct tp_hw_output_state *state, int *width, int *height) {
	if (state && (state->committed & TP_HW_OUTPUT_STATE_MODE)) {
		switch (state->mode_type) {
		case TP_HW_OUTPUT_STATE_MODE_FIXED:
			*width = state->mode->width;
			*height = state->mode->height;
			return;
		case TP_HW_OUTPUT_STATE_MODE_CUSTOM:
			*width = state->custom_mode.width;
			*height = state->custom_mode.height;
			return;
		}
	}
	*width = output->width;
	*height = output->height;
}

static bool pick_format(struct tp_hw_output *output,
		struct tp_hw_allocator *allocator, uint32_t fmt,
		struct tp_hw_drm_format *out) {
	struct tp_hw_renderer *renderer = output->renderer;
	if (!renderer) {
		tam_log_error("tp swapchain: output %s has no renderer",
			output->name ? output->name : "?");
		return false;
	}
	const struct tp_hw_drm_format_set *render_formats =
		tp_hw_renderer_get_render_formats(renderer);
	if (!render_formats) {
		tam_log_error("tp swapchain: failed to get render formats");
		return false;
	}
	const struct tp_hw_drm_format *render_format =
		tp_hw_drm_format_set_get(render_formats, fmt);
	if (!render_format) {
		tam_log_error("tp swapchain: renderer doesn't support format 0x%08x",
			fmt);
		return false;
	}
	const struct tp_hw_drm_format_set *display_formats =
		tp_hw_output_get_primary_formats(output, allocator->buffer_caps);
	if (display_formats) {
		const struct tp_hw_drm_format *display_format =
			tp_hw_drm_format_set_get(display_formats, fmt);
		if (!display_format) {
			tam_log_error("tp swapchain: output %s doesn't support format 0x%08x",
				output->name ? output->name : "?", fmt);
			return false;
		}
		return format_intersect(out, display_format, render_format);
	}
	return format_copy(out, render_format);
}

static bool test_candidate(struct tp_swapchain *cand,
		struct tp_hw_output *output, const struct tp_hw_output_state *state) {
	struct tp_hw_buffer *buffer = tp_swapchain_acquire(cand);
	if (!buffer)
		return false;
	struct tp_hw_output_state copy;
	struct tp_hw_output_state empty;
	if (!state) {
		tp_hw_output_state_init(&empty);
		state = &empty;
	}
	copy = *state;
	copy.committed |= TP_HW_OUTPUT_STATE_BUFFER;
	copy.buffer = buffer;
	bool ok = tp_hw_output_test_state(output, &copy);
	tp_buffer_unlock(buffer);
	if (!state || state == &empty)
		tp_hw_output_state_finish(&empty);
	return ok;
}

static bool build_candidate(struct tp_swapchain *cand,
		struct tp_hw_output *output, struct tp_hw_allocator *allocator,
		int width, int height, uint32_t fmt, bool allow_modifiers,
		struct tp_hw_drm_format *picked) {
	if (!pick_format(output, allocator, fmt, picked))
		return false;
	if (!allow_modifiers &&
			(picked->len != 1 ||
			 picked->modifiers[0] != DRM_FORMAT_MOD_LINEAR)) {
		if (!format_has(picked, DRM_FORMAT_MOD_INVALID)) {
			tam_log_error("tp swapchain: implicit modifiers not supported");
			return false;
		}
		struct tp_hw_drm_format implicit = {.format = picked->format};
		implicit.capacity = 1;
		implicit.len = 1;
		implicit.modifiers = malloc(sizeof(uint64_t));
		if (!implicit.modifiers)
			return false;
		implicit.modifiers[0] = DRM_FORMAT_MOD_INVALID;
		tp_hw_drm_format_finish(picked);
		*picked = implicit;
	}
	return tp_swapchain_configure(cand, allocator, width, height, picked);
}

bool tp_swapchain_configure_output(struct tp_swapchain *sc,
		struct tp_hw_output *output, struct tp_hw_allocator *allocator,
		const struct tp_hw_output_state *state) {
	if (!sc || !output)
		return false;
	if (!allocator)
		allocator = output->allocator;
	if (!allocator) {
		tam_log_error("tp swapchain: no allocator for output %s",
			output->name ? output->name : "?");
		return false;
	}
	int width = 0, height = 0;
	pending_resolution(output, state, &width, &height);
	if (width <= 0 || height <= 0) {
		tam_log_error("tp swapchain: output %s has zero resolution",
			output->name ? output->name : "?");
		return false;
	}
	uint32_t fmt = output->render_format;
	if (state && (state->committed & TP_HW_OUTPUT_STATE_RENDER_FORMAT))
		fmt = state->render_format;
	if (tp_swapchain_matches(sc, width, height, fmt) &&
			sc->allocator == allocator)
		return true;

	struct tp_swapchain cand;
	tp_swapchain_init(&cand);
	struct tp_hw_drm_format picked = {0};
	bool have_candidate = build_candidate(&cand, output, allocator,
		width, height, fmt, true, &picked);
	tp_hw_drm_format_finish(&picked);
	/* wlr_drm_format_finish leaves a dangling modifiers pointer. */
	memset(&picked, 0, sizeof(picked));
	if (have_candidate && !test_candidate(&cand, output, state)) {
		tam_log_warn("tp swapchain: output %s test failed, retrying "
			"without modifiers", output->name ? output->name : "?");
		tp_swapchain_finish(&cand);
		have_candidate = build_candidate(&cand, output, allocator,
			width, height, fmt, false, &picked);
		tp_hw_drm_format_finish(&picked);
		if (have_candidate && !test_candidate(&cand, output, state))
			have_candidate = false;
	}
	if (!have_candidate) {
		tp_swapchain_finish(&cand);
		tam_log_error("tp swapchain: failed to configure output %s",
			output->name ? output->name : "?");
		return false;
	}
	tp_swapchain_finish(sc);
	*sc = cand;
	/* Re-link any acquired slot's release listener to its new address
	 * inside *sc so no wl_signal points at the stack-local cand. */
	for (size_t i = 0; i < TP_SWAPCHAIN_CAP; i++) {
		if (cand.slots[i].acquired) {
			tp_list_remove(&cand.slots[i].release.link);
			if (sc->slots[i].buffer) {
				tp_signal_add(&sc->slots[i].buffer->events.release,
					&sc->slots[i].release);
			} else {
				sc->slots[i].acquired = false;
			}
		}
	}
	return true;
}
