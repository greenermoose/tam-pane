/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own output layout (P6 0.7.48): 2D arrangement of outputs in layout
 * coordinates, mirroring wlroots 0.20 wlr_output_layout semantics so
 * callers move over unchanged. Effective resolution comes from
 * wlr_output_effective_resolution; auto outputs pack right of the
 * rightmost manual output; globals are exposed on add and withdrawn on
 * remove. The 0.8.x wire cutover replaces this with libtam-wire.a. */
#ifndef TAM_PANE_OUTPUT_LAYOUT_H
#define TAM_PANE_OUTPUT_LAYOUT_H

#include <stdbool.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

#include "tam-pane/geom.h"

struct tp_hw_output;

struct tp_output_layout {
	struct tp_list outputs; /* tp_output_layout_output.link */
	struct tp_hw_display *display;

	struct {
		struct tp_signal add; /* struct tp_output_layout_output */
		struct tp_signal change;
		struct tp_signal destroy;
	} events;

	struct tp_listener display_destroy;
};

struct tp_output_layout_output {
	struct tp_output_layout *layout;
	struct tp_hw_output *output;

	int x, y;
	bool auto_configured;
	struct tp_list link;

	struct {
		struct tp_signal destroy;
	} events;
};

/* Without a legacy display, the caller owns the layout lifetime. */
struct tp_output_layout *tp_output_layout_create(struct tp_hw_display *display);
void tp_output_layout_destroy(struct tp_output_layout *layout);

/* NULL when the output is not in the layout. */
struct tp_output_layout_output *tp_output_layout_get(
	struct tp_output_layout *layout, struct tp_hw_output *reference);

/* NULL when no output contains the point (first match wins). */
struct tp_hw_output *tp_output_layout_output_at(
	struct tp_output_layout *layout, double lx, double ly);

/* Re-adds (moves) an output that is already present. */
struct tp_output_layout_output *tp_output_layout_add(
	struct tp_output_layout *layout, struct tp_hw_output *output,
	int lx, int ly);
struct tp_output_layout_output *tp_output_layout_add_auto(
	struct tp_output_layout *layout, struct tp_hw_output *output);

/* No-op when the output is not in the layout. */
void tp_output_layout_remove(struct tp_output_layout *layout,
	struct tp_hw_output *output);

void tp_output_layout_output_coords(struct tp_output_layout *layout,
	struct tp_hw_output *reference, double *lx, double *ly);
bool tp_output_layout_contains_point(struct tp_output_layout *layout,
	struct tp_hw_output *reference, int lx, int ly);
bool tp_output_layout_intersects(struct tp_output_layout *layout,
	struct tp_hw_output *reference, const struct tp_rect *target_lbox);

/* Closest point on the (reference-filtered) layout; the input point
 * itself when the layout is empty. Either dest may be NULL. */
void tp_output_layout_closest_point(struct tp_output_layout *layout,
	struct tp_hw_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly);

/* Reference box, or whole-layout extents for NULL (zeros when empty or
 * when the output is not in the layout). */
void tp_output_layout_get_box(struct tp_output_layout *layout,
	struct tp_hw_output *reference, struct tp_rect *dest_box);

/* Nearest output strictly in dir from the reference point, else NULL. */
struct tp_hw_output *tp_output_layout_adjacent_output(
	struct tp_output_layout *layout, enum tp_dir dir,
	struct tp_hw_output *reference, double ref_lx, double ref_ly);

#endif
