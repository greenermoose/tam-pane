/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "tam-pane/server.h"
#include "tam-pane/wire/capture.h"
#include "tam-pane/wire/shell.h"

struct native_output {
	struct tp_list link;
	struct tp_list frame_waiters;
	struct tp_monitor *monitor;
	struct tp_wire_output *wire;
	struct tp_wire_capture *capture;
	struct tp_wire_shell_box usable;
	struct tp_wire_surface *lock_surface;
	struct tp_wire_presentation *samples;
	uint64_t lock_token;
	uint32_t commit_seq;
	bool reserved, submitting;
};

struct tp_native_scene {
	struct tp_server *server;
	struct tp_wire_display *display;
	struct tp_scene_node *parking, *layers[TP_LAYER_COUNT];
	struct tp_list outputs, surfaces;
	struct native_output *placement;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *keyboard, *pointer, *lock_keyboard, *ime_focus;
	struct tp_wire_surface *panel; /* took the keyboard, then asked on demand */
	struct tp_wire_surface *cursor_surface, *drag_icon;
	struct tp_scene_node *drag_overlay, *ime_overlay;
	int32_t drag_x, drag_y;
	bool dragging, drag_buttons;
	struct tp_wire_window *grab;
	uint64_t buttons[(KEY_CNT + 63) / 64];
	unsigned button_count;
	bool finishing, client_cursor, owns_keyboard, outputs_dirty, syncing_outputs;
	dev_t device;
	struct tp_wire_dmabuf_format *formats;
	size_t format_count;
};

struct surface_tree {
	struct tp_list link;
	struct tp_list frame_link;
	struct tp_wire_surface *surface;
	struct tp_wire_surface *keyboard_owner;
	struct tp_wire_window *window;
	struct tp_client *client;
	struct tp_wire_capture *capture;
	struct tp_scene_node *outer, *content, *buffer;
	bool fullscreen;
};

void tp_native_publish_output_capture(struct tp_native_scene *, struct native_output *);
void tp_native_publish_window_capture(struct tp_native_scene *, struct surface_tree *);
void tp_native_publish_capture_cursors(struct tp_native_scene *);
void tp_native_capture_request(struct tp_wire_capture *, enum tp_wire_capture_mode, void *);
