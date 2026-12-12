/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_CURSOR_H
#define TAM_PANE_CURSOR_H

#include "tam-pane/region.h"
#include <stdbool.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

#include "tam-pane/geom.h"

struct tp_hw_buffer;
struct tp_hw_input_device;
struct tp_hw_output;
struct tp_egl_render_pass;
struct tp_hw_texture;
struct tp_output_layout;
struct tp_hw_surface;

/* P6 0.7.18: tam-pane owns the pointer cursor. Call sites speak
 * struct tp_cursor. TAM_PANE_CURSOR=wlr is rejected. The cursor owns
 * layout-constrained position, device signal aggregation, image
 * attach, and (since P6 0.7.49) per-output software-cursor
 * compositing: the scene paint path queries tp_cursor_add_to_render_pass
 * instead of wlroots' wlr_output_cursor. */

struct tp_cursor_state;

struct tp_cursor {
	double x, y;
	struct {
		struct tp_signal motion; /* wlr_pointer_motion_event */
		struct tp_signal motion_absolute; /* wlr_pointer_motion_absolute_event */
		struct tp_signal button; /* wlr_pointer_button_event */
		struct tp_signal axis; /* wlr_pointer_axis_event */
		struct tp_signal frame;
	} events;
	struct tp_cursor_state *state;
};

/* Injectable seams for hardware-free unit tests. A NULL ops pointer
 * selects the production tp layout calls. Per-output cursor state is
 * owned by this module (0.7.49); the seams below only replace the
 * layout queries and the texture materialisation for paint. */
struct tp_cursor_ops {
	void (*layout_closest_point)(void *ctx, struct tp_output_layout *layout,
		struct tp_hw_output *reference, double lx, double ly,
		double *dest_lx, double *dest_ly);
	bool (*layout_contains_point)(void *ctx, struct tp_output_layout *layout,
		struct tp_hw_output *reference, int lx, int ly);
	void (*layout_output_coords)(void *ctx, struct tp_output_layout *layout,
		struct tp_hw_output *reference, double *lx, double *ly);
	void (*layout_get_box)(void *ctx, struct tp_output_layout *layout,
		struct tp_hw_output *reference, struct tp_rect *dest_box);
	/* Materialise the applied image as a texture (owned unless the
	 * buffer already carries one). NULL means nothing to paint. */
	struct tp_hw_texture *(*texture_from_buffer)(void *ctx,
		struct tp_hw_output *output, struct tp_hw_buffer *buffer,
		bool *out_owned);
	void (*texture_destroy)(void *ctx, struct tp_hw_texture *texture);
	bool (*add_texture_to_pass)(void *ctx,
		struct tp_egl_render_pass *pass, struct tp_hw_output *output,
		struct tp_hw_texture *texture, const struct tp_rect *dst_box,
		const struct tp_region *clip);
	/* Damage one cursor box (scaled space) on output. */
	bool (*damage_output)(void *ctx, struct tp_hw_output *output,
		const struct tp_rect *box);
	bool (*schedule_output_frame)(void *ctx, struct tp_hw_output *output);
};

/* Validate TAM_PANE_CURSOR (unset/""/"tam" -> tam). "wlr" is retired
 * and unknown values are rejected. Returns false and logs an error.
 * On success, *out_use_tam is set true when the pointer is non-NULL. */
bool tp_cursor_env_valid(bool *out_use_tam);

/* Output-local transformed pixel damage from the software cursor. */
typedef void (*tp_cursor_damage_fn)(struct tp_hw_output *, const struct tp_rect *);
struct tp_cursor *tp_cursor_create(tp_cursor_damage_fn damage);
struct tp_cursor *tp_cursor_create_with_ops(const struct tp_cursor_ops *ops,
	void *ops_ctx);
void tp_cursor_destroy(struct tp_cursor *cur);

void tp_cursor_attach_output_layout(struct tp_cursor *cur,
	struct tp_output_layout *layout);
void tp_cursor_attach_input_device(struct tp_cursor *cur,
	struct tp_hw_input_device *dev);
void tp_cursor_map_input_to_output(struct tp_cursor *cur,
	struct tp_hw_input_device *dev, struct tp_hw_output *output);

void tp_cursor_move(struct tp_cursor *cur, struct tp_hw_input_device *dev,
	double delta_x, double delta_y);
bool tp_cursor_warp(struct tp_cursor *cur, struct tp_hw_input_device *dev,
	double lx, double ly);
void tp_cursor_warp_absolute(struct tp_cursor *cur,
	struct tp_hw_input_device *dev, double x, double y);

void tp_cursor_set_buffer(struct tp_cursor *cur, struct tp_hw_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, float scale);
void tp_cursor_set_client_buffer(struct tp_cursor *, struct tp_hw_buffer *,
	int32_t hotspot_x, int32_t hotspot_y, int width, int height,
	const struct tp_frect *, enum tp_hw_output_transform);
void tp_cursor_set_surface(struct tp_cursor *cur, struct tp_hw_surface *surface,
	int32_t hotspot_x, int32_t hotspot_y);
/* Frame done for a client cursor surface shown on output (B28); call once
 * per output frame. */
struct timespec;
void tp_cursor_send_frame_done(struct tp_cursor *cur, struct tp_hw_output *output,
	const struct timespec *when);

/* Per-output cursor compositing (0.7.49): add the cursor image for
 * output to pass, topmost, in buffer coordinates. dst_box is the
 * buffer-space target box (origin at the hotspot). The caller gives
 * the frame damage as clip (buffer space); returns true if painted. */
bool tp_cursor_add_to_render_pass(struct tp_cursor *cur,
	struct tp_egl_render_pass *pass, struct tp_hw_output *output,
	const struct tp_region *clip);

/* Damaged buffer-space cursor box for output (move/image/show/hide),
 * for tests and the caller. The cursor damages the output's damage
 * signal itself through the ops seam; this reports the current box. */
bool tp_cursor_output_box(struct tp_cursor *cur, struct tp_hw_output *output,
	struct tp_rect *dst_box);

/* True when output currently needs software cursor compositing (0.7.59);
 * false when hidden or presented on a hardware cursor plane. */
bool tp_cursor_needs_software(struct tp_cursor *cur, struct tp_hw_output *output);

#endif
