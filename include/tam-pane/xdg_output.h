/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own zxdg_output_manager_v1 (P6 0.7.48): logical position/size/name
 * for clients, driven by tp_output_layout instead of wlroots. Logic
 * mirrors wlroots 0.20 types/wlr_xdg_output_v1.c; the 0.8.x wire
 * cutover replaces it with libtam-wire.a. */
#ifndef TAM_PANE_XDG_OUTPUT_H
#define TAM_PANE_XDG_OUTPUT_H

#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_output_layout;

struct tp_xdg_output_manager *tp_xdg_output_manager_create(
	struct tp_hw_display *display, struct tp_output_layout *layout);

#endif
