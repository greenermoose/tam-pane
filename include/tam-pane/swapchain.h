/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SWAPCHAIN_H
#define TAM_PANE_SWAPCHAIN_H

#include <stdbool.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wlr/render/drm_format_set.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_hw_allocator;
struct tp_hw_buffer;
struct tp_hw_output;
struct tp_hw_output_state;

/* Own output swapchain (P6 0.7.54), replacing wlr_swapchain and the
 * wlroots output swapchain manager's per-output configure step.
 *
 * Differences from wlroots (arch/renderer.md): the chain is embedded
 * by value (no heap object, no allocator-destroy listener; the server
 * owns the allocator and finishes chains first), and acquire starts
 * at a rotating cursor instead of rescanning from slot 0. Slot count,
 * lazy allocation, and release signalling match wlroots. */
#define TP_SWAPCHAIN_CAP 4

struct tp_swapchain_slot {
	struct tp_hw_buffer *buffer;
	bool acquired; /* waiting for release */
	struct tp_listener release;
};

struct tp_swapchain {
	struct tp_hw_allocator *allocator; /* NULL until configured */
	int width, height;
	struct tp_hw_drm_format format;
	struct tp_swapchain_slot slots[TP_SWAPCHAIN_CAP];
	uint8_t cursor; /* next slot to try first on acquire */
	bool inited;
};

/* Zero the chain. A zeroed chain is also a valid empty chain. */
void tp_swapchain_init(struct tp_swapchain *sc);
/* Drop all slot buffers and format storage; chain becomes empty. */
void tp_swapchain_finish(struct tp_swapchain *sc);

/* Point the chain at allocator/size/format. Existing slots survive
 * when allocator, size, and modifiers all match; otherwise they are
 * dropped and refill lazily. Copies format. False on bad arguments. */
bool tp_swapchain_configure(struct tp_swapchain *sc,
	struct tp_hw_allocator *allocator, int width, int height,
	const struct tp_hw_drm_format *format);

/* True when the chain already targets this size and fourcc (the reuse
 * check wlroots' configure step makes; modifiers may differ). */
bool tp_swapchain_matches(const struct tp_swapchain *sc, int width,
	int height, uint32_t format);

/* Acquire a locked buffer, allocating a slot on first use. The caller
 * unlocks with wlr_buffer_unlock. NULL when exhausted or unconfigured. */
struct tp_hw_buffer *tp_swapchain_acquire(struct tp_swapchain *sc);

/* Configure for an output, mirroring wlr_output_configure_primary_swapchain:
 * reuse on size+fourcc match; otherwise pick the render format
 * intersected with the output's primary formats, test-allocate one
 * buffer with wlr_output_test_state, and retry implicit-modifier-only
 * on test failure. The existing chain is untouched on failure.
 * allocator may be NULL to use output->allocator. state may be NULL. */
bool tp_swapchain_configure_output(struct tp_swapchain *sc,
	struct tp_hw_output *output, struct tp_hw_allocator *allocator,
	const struct tp_hw_output_state *state);

#endif
