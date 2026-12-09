/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_CURSOR_H
#define TAM_PANE_CURSOR_H

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>

struct wlr_buffer;
struct wlr_box;
struct wlr_input_device;
struct wlr_output;
struct wlr_output_cursor;
struct wlr_output_layout;
struct wlr_surface;

/* P6 0.7.18: tam-pane owns the pointer cursor. Call sites speak
 * struct tp_cursor. TAM_PANE_CURSOR=wlr is rejected. The cursor owns
 * layout-constrained position, device signal aggregation, and image
 * attach, and presents through per-output wlr_output_cursor so the
 * existing software-cursor render pass keeps working. */

struct tp_cursor_state;

struct tp_cursor {
	double x, y;
	struct {
		struct wl_signal motion; /* wlr_pointer_motion_event */
		struct wl_signal motion_absolute; /* wlr_pointer_motion_absolute_event */
		struct wl_signal button; /* wlr_pointer_button_event */
		struct wl_signal axis; /* wlr_pointer_axis_event */
		struct wl_signal frame;
	} events;
	struct tp_cursor_state *state;
};

/* Injectable seams for hardware-free unit tests. A NULL ops pointer
 * selects production wlroots layout and output-cursor calls. */
struct tp_cursor_ops {
	void (*layout_closest_point)(void *ctx, struct wlr_output_layout *layout,
		struct wlr_output *reference, double lx, double ly,
		double *dest_lx, double *dest_ly);
	bool (*layout_contains_point)(void *ctx, struct wlr_output_layout *layout,
		struct wlr_output *reference, int lx, int ly);
	void (*layout_output_coords)(void *ctx, struct wlr_output_layout *layout,
		struct wlr_output *reference, double *lx, double *ly);
	void (*layout_get_box)(void *ctx, struct wlr_output_layout *layout,
		struct wlr_output *reference, struct wlr_box *dest_box);
	struct wlr_output_cursor *(*output_cursor_create)(void *ctx,
		struct wlr_output *output);
	bool (*output_cursor_set_buffer)(void *ctx,
		struct wlr_output_cursor *cursor, struct wlr_buffer *buffer,
		int32_t hotspot_x, int32_t hotspot_y);
	bool (*output_cursor_move)(void *ctx, struct wlr_output_cursor *cursor,
		double x, double y);
	void (*output_cursor_destroy)(void *ctx, struct wlr_output_cursor *cursor);
};

/* Validate TAM_PANE_CURSOR (unset/""/"tam" -> tam). "wlr" is retired
 * and unknown values are rejected. Returns false and logs an error.
 * On success, *out_use_tam is set true when the pointer is non-NULL. */
bool tp_cursor_env_valid(bool *out_use_tam);

struct tp_cursor *tp_cursor_create(void);
struct tp_cursor *tp_cursor_create_with_ops(const struct tp_cursor_ops *ops,
	void *ops_ctx);
void tp_cursor_destroy(struct tp_cursor *cur);

void tp_cursor_attach_output_layout(struct tp_cursor *cur,
	struct wlr_output_layout *layout);
void tp_cursor_attach_input_device(struct tp_cursor *cur,
	struct wlr_input_device *dev);
void tp_cursor_map_input_to_output(struct tp_cursor *cur,
	struct wlr_input_device *dev, struct wlr_output *output);

void tp_cursor_move(struct tp_cursor *cur, struct wlr_input_device *dev,
	double delta_x, double delta_y);
bool tp_cursor_warp(struct tp_cursor *cur, struct wlr_input_device *dev,
	double lx, double ly);
void tp_cursor_warp_absolute(struct tp_cursor *cur,
	struct wlr_input_device *dev, double x, double y);

void tp_cursor_set_buffer(struct tp_cursor *cur, struct wlr_buffer *buffer,
	int32_t hotspot_x, int32_t hotspot_y, float scale);
void tp_cursor_set_surface(struct tp_cursor *cur, struct wlr_surface *surface,
	int32_t hotspot_x, int32_t hotspot_y);
/* Frame done for a client cursor surface shown on output (B28); call once
 * per output frame. */
struct timespec;
void tp_cursor_send_frame_done(struct tp_cursor *cur, struct wlr_output *output,
	const struct timespec *when);

#endif
