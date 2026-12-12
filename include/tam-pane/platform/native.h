/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Umbrella header for production code and small protocol constants
 * that used to come from generated wlroots headers (0.8.29). */
#pragma once
#include "tam-pane/platform/input.h"
#include "tam-pane/platform/output.h"
struct tp_hw_display;
struct tp_hw_client;
struct tp_hw_event_loop;
struct tp_hw_resource;
struct tp_hw_surface;
struct tp_hw_xdg_surface;
struct tp_hw_seat;
struct tp_hw_layer_surface_v1;
struct tp_hw_xdg_popup;
struct tp_hw_xdg_toplevel;
struct tp_hw_session_lock_surface_v1;
struct tp_hw_render_pass;
struct tp_hw_buffer_pass_options;
struct tp_hw_render_timer;
enum { WL_SHM_FORMAT_ARGB8888, WL_SHM_FORMAT_XRGB8888 };
enum zwlr_layer_shell_v1_layer { ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
 ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY };
enum tp_hw_edges { TP_HW_EDGE_TOP = 1, TP_HW_EDGE_BOTTOM = 2, TP_HW_EDGE_LEFT = 4, TP_HW_EDGE_RIGHT = 8 };
