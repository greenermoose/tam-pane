/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Outputs, modes, pending output state and backend transactions (0.8.29).
 * prepare() validates a state and supplies a cleared frame for modesets;
 * the backend tests or commits; committed state is applied to the output
 * only after the backend succeeds. See arch/platform.md. */
#pragma once
#include "tam-pane/platform/render.h"
struct tp_hw_output_mode {
	struct tp_list link;
	int width, height, refresh;
	bool preferred;
};
enum {
	TP_HW_OUTPUT_STATE_BUFFER = 1, TP_HW_OUTPUT_STATE_ENABLED = 2,
	TP_HW_OUTPUT_STATE_MODE = 4, TP_HW_OUTPUT_STATE_SCALE = 8,
	TP_HW_OUTPUT_STATE_TRANSFORM = 16, TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED = 32,
	TP_HW_OUTPUT_STATE_RENDER_FORMAT = 64, TP_HW_OUTPUT_STATE_LAYERS = 128,
	TP_HW_OUTPUT_STATE_COLOR_TRANSFORM = 256, TP_HW_OUTPUT_STATE_SUBPIXEL = 512,
	TP_HW_OUTPUT_STATE_IMAGE_DESCRIPTION = 1024, TP_HW_OUTPUT_STATE_WAIT_TIMELINE = 2048,
	TP_HW_OUTPUT_STATE_SIGNAL_TIMELINE = 4096,
	TP_HW_OUTPUT_STATE_BACKEND_OPTIONAL = TP_HW_OUTPUT_STATE_SCALE | TP_HW_OUTPUT_STATE_TRANSFORM |
		TP_HW_OUTPUT_STATE_SUBPIXEL | TP_HW_OUTPUT_STATE_RENDER_FORMAT
};
enum { TP_HW_OUTPUT_STATE_MODE_FIXED, TP_HW_OUTPUT_STATE_MODE_CUSTOM };
enum { TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED = 1 };
enum { TP_HW_OUTPUT_PRESENT_VSYNC = 1, TP_HW_OUTPUT_PRESENT_HW_CLOCK = 2,
	TP_HW_OUTPUT_PRESENT_HW_COMPLETION = 4, TP_HW_OUTPUT_PRESENT_ZERO_COPY = 8 };
struct tp_hw_output_state {
	uint32_t committed, render_format;
	bool enabled, adaptive_sync_enabled, tearing_page_flip;
	float scale;
	enum tp_hw_output_transform transform;
	int mode_type;
	struct tp_hw_output_mode *mode;
	struct { int width, height, refresh; } custom_mode;
	struct { bool accepted; } *layers;
	size_t layers_len;
	struct tp_hw_buffer *buffer;
};
struct tp_hw_output_event_present {
	struct tp_hw_output *output;
	uint32_t commit_seq, flags;
	uint64_t seq;
	bool presented;
	struct timespec when;
	int refresh;
};
struct tp_hw_output_event_commit { struct tp_hw_output *output; const struct tp_hw_output_state *state; };
struct tp_hw_output_event_request_state { struct tp_hw_output *output; const struct tp_hw_output_state *state; };
struct tp_hw_backend_output_state { struct tp_hw_output *output; struct tp_hw_output_state base; };
struct tp_hw_backend {
	const struct tp_hw_backend_impl *impl;
	struct { struct tp_signal new_input, new_output, destroy; } events;
	uint32_t buffer_caps;
};
struct tp_hw_backend_impl {
	bool (*start)(struct tp_hw_backend *);
	void (*destroy)(struct tp_hw_backend *);
	int (*get_drm_fd)(struct tp_hw_backend *);
	bool (*test)(struct tp_hw_backend *, const struct tp_hw_backend_output_state *, size_t);
	bool (*commit)(struct tp_hw_backend *, const struct tp_hw_backend_output_state *, size_t);
};
struct tp_hw_output {
	struct tp_hw_backend *backend;
	const struct tp_hw_output_impl *impl;
	struct tp_hw_renderer *renderer;
	struct tp_hw_allocator *allocator;
	struct { struct tp_signal commit, present, request_state, frame, destroy; } events;
	struct tp_list modes, addons;
	struct tp_hw_output_mode *current_mode;
	char *name, *description, *model, *make;
	int subpixel;
	int width, height, refresh, phys_width, phys_height;
	float scale;
	enum tp_hw_output_transform transform;
	uint32_t render_format, commit_seq;
	bool enabled, non_desktop, needs_frame, frame_pending;
	bool adaptive_sync_supported, adaptive_sync_status;
	int software_cursor_locks;
	void *data;
};
struct tp_hw_output_impl {
	bool (*test)(struct tp_hw_output *, const struct tp_hw_output_state *);
	bool (*commit)(struct tp_hw_output *, const struct tp_hw_output_state *);
	void (*destroy)(struct tp_hw_output *);
	bool (*set_cursor)(struct tp_hw_output *, struct tp_hw_buffer *, int, int);
	bool (*move_cursor)(struct tp_hw_output *, int, int);
	size_t (*get_gamma_size)(struct tp_hw_output *);
	const struct tp_hw_drm_format_set *(*get_primary_formats)(struct tp_hw_output *, uint32_t);
	const struct tp_hw_drm_format_set *(*get_cursor_formats)(struct tp_hw_output *, uint32_t);
};
void tp_hw_backend_init(struct tp_hw_backend *, const struct tp_hw_backend_impl *);
void tp_hw_backend_finish(struct tp_hw_backend *);
void tp_hw_backend_destroy(struct tp_hw_backend *);
int tp_hw_backend_get_drm_fd(struct tp_hw_backend *);
bool tp_hw_backend_start(struct tp_hw_backend *);
bool tp_hw_backend_test(struct tp_hw_backend *, const struct tp_hw_backend_output_state *, size_t);
bool tp_hw_backend_commit(struct tp_hw_backend *, const struct tp_hw_backend_output_state *, size_t);
void tp_hw_output_init(struct tp_hw_output *, struct tp_hw_backend *, const struct tp_hw_output_impl *, const struct tp_hw_output_state *);
bool tp_hw_output_init_render(struct tp_hw_output *, struct tp_hw_allocator *, struct tp_hw_renderer *);
void tp_hw_output_finish(struct tp_hw_output *);
void tp_hw_output_destroy(struct tp_hw_output *);
void tp_hw_output_set_name(struct tp_hw_output *, const char *);
void tp_hw_output_set_description(struct tp_hw_output *, const char *);
struct tp_hw_output_mode *tp_hw_output_preferred_mode(struct tp_hw_output *);
void tp_hw_output_effective_resolution(struct tp_hw_output *, int *, int *);
size_t tp_hw_output_get_gamma_size(struct tp_hw_output *);
const struct tp_hw_drm_format_set *tp_hw_output_get_primary_formats(struct tp_hw_output *, uint32_t);
void tp_hw_output_send_frame(struct tp_hw_output *);
void tp_hw_output_send_present(struct tp_hw_output *, struct tp_hw_output_event_present *);
void tp_hw_output_send_request_state(struct tp_hw_output *, const struct tp_hw_output_state *);
bool tp_hw_output_test_state(struct tp_hw_output *, const struct tp_hw_output_state *);
bool tp_hw_output_commit_state(struct tp_hw_output *, const struct tp_hw_output_state *);
void tp_hw_output_state_init(struct tp_hw_output_state *);
void tp_hw_output_state_finish(struct tp_hw_output_state *);
void tp_hw_output_state_set_enabled(struct tp_hw_output_state *, bool);
void tp_hw_output_state_set_adaptive_sync_enabled(struct tp_hw_output_state *, bool);
void tp_hw_output_state_set_scale(struct tp_hw_output_state *, float);
void tp_hw_output_state_set_transform(struct tp_hw_output_state *, enum tp_hw_output_transform);
void tp_hw_output_state_set_mode(struct tp_hw_output_state *, struct tp_hw_output_mode *);
void tp_hw_output_state_set_custom_mode(struct tp_hw_output_state *, int, int, int);
void tp_hw_output_state_set_buffer(struct tp_hw_output_state *, struct tp_hw_buffer *);
