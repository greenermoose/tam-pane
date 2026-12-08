/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_NESTED_H
#define TAM_PANE_NESTED_H

#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>

/* P6 0.7.27: experimental own nested Wayland test backend behind
 * TAM_PANE_NESTED=wlr|tam (default wlr). SHM-only; matches the wlroots
 * 0.20 Wayland-backend contract enough for nested pointer/fractional-scale. */

/* Validate TAM_PANE_NESTED. unset/""/"wlr" -> wlr; "tam" -> tam. */
bool tp_nested_env_valid(bool *out_use_tam);

/* True when TAM_PANE_NESTED selects the tam nested backend. */
bool tp_nested_env_use_tam(void);

/* Create the tam nested backend (connects to the parent Wayland display).
 * Adds WLR_WL_OUTPUTS (default 1) xdg-toplevel outputs during start. */
struct wlr_backend *tp_nested_backend_create(struct wl_event_loop *loop);

bool tp_backend_is_tam_nested(const struct wlr_backend *backend);
bool tp_backend_is_nested(const struct wlr_backend *backend);
bool tp_output_is_tam_nested(const struct wlr_output *output);
bool tp_output_is_nested(const struct wlr_output *output);
bool tp_input_device_is_tam_nested(const struct wlr_input_device *device);
bool tp_input_device_is_nested(const struct wlr_input_device *device);

struct wl_display *tp_nested_backend_get_remote_display(
	struct wlr_backend *backend);
struct wl_surface *tp_nested_output_get_surface(struct wlr_output *output);

/* Add an output. Forwards to wlr_wl_output_create on the wlr path; requires
 * a started tam nested backend on the tam path. */
struct wlr_output *tp_nested_add_output(struct wlr_backend *backend);

#endif
