/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_NESTED_H
#define TAM_PANE_NESTED_H

#include <stdbool.h>
#include <stdint.h>
#include <tam_loop.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* P6 0.7.29: own nested Wayland test backend (sole path; TAM_PANE_NESTED=wlr
 * retired). Since 0.7.55 it speaks to the parent compositor over
 * libtam-wire.a client mode (no libwayland-client); the host
 * fractional-scale/viewporter negotiation lives inside the backend
 * and is exposed through the host-scale accessors below. See
 * arch/nested.md. */

/* Validate TAM_PANE_NESTED. unset/""/"tam" -> tam; "wlr" rejected. */
bool tp_nested_env_valid(bool *out_use_tam);

/* True when TAM_PANE_NESTED selects the tam nested backend. */
bool tp_nested_env_use_tam(void);

/* Create the tam nested backend (connects to the parent Wayland display).
 * Adds WLR_WL_OUTPUTS (default 1) xdg-toplevel outputs during start. */
struct tp_hw_backend *tp_nested_backend_create(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop);

bool tp_backend_is_tam_nested(const struct tp_hw_backend *backend);
bool tp_backend_is_nested(const struct tp_hw_backend *backend);
bool tp_output_is_tam_nested(const struct tp_hw_output *output);
bool tp_output_is_nested(const struct tp_hw_output *output);
bool tp_input_device_is_tam_nested(const struct tp_hw_input_device *device);
bool tp_input_device_is_nested(const struct tp_hw_input_device *device);

struct tp_region;

/* Synchronous output commit with optional buffer-space damage for nested
 * outputs. The region is borrowed only while committing. */
bool tp_output_commit_with_damage(struct tp_hw_output *output,
	const struct tp_hw_output_state *state, const struct tp_region *damage);

/* Host fractional scale for a tam nested output (0 when the parent
 * advertises none or the output is not nested). */
float tp_nested_output_host_scale(struct tp_hw_output *output);

/* True when a host wp_viewport exists for a tam nested output. */
bool tp_nested_output_has_host_viewport(struct tp_hw_output *output);

/* Called with each new preferred scale from the parent. The callback
 * is cleared when the output is destroyed. */
void tp_nested_output_set_host_scale_cb(struct tp_hw_output *output,
	void (*cb)(void *data, struct tp_hw_output *output, float scale),
	void *data);

/* Start host viewporter/fractional-scale negotiation for an output
 * (idempotent; completes whenever the parent globals are present). */
void tp_nested_setup_host_scale(struct tp_hw_output *output);

/* Set the host viewport destination; false when no viewport exists. */
bool tp_nested_output_set_viewport_destination(struct tp_hw_output *output,
	int32_t width, int32_t height);

/* Add an output on a started tam nested backend. */
struct tp_hw_output *tp_nested_add_output(struct tp_hw_backend *backend);

#endif
