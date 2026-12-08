/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_HEADLESS_H
#define TAM_PANE_HEADLESS_H

#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_output.h>

/* P6 0.7.24: experimental own headless test backend behind
 * TAM_PANE_HEADLESS=wlr|tam (default wlr). Matches the wlroots 0.20
 * headless contract so pixman / wlr_allocator_autocreate keep working. */

/* Validate TAM_PANE_HEADLESS. unset/""/"wlr" -> wlr; "tam" -> tam. */
bool tp_headless_env_valid(bool *out_use_tam);

/* True when TAM_PANE_HEADLESS selects the tam headless backend. */
bool tp_headless_env_use_tam(void);

/* Create the tam headless backend, adding WLR_HEADLESS_OUTPUTS (default 1)
 * outputs at 1280x720 before start (mirrors wlroots attempt_headless_backend). */
struct wlr_backend *tp_headless_backend_create(struct wl_event_loop *loop);

bool tp_backend_is_tam_headless(const struct wlr_backend *backend);

/* Add an output. Forwards to wlr_headless_add_output when backend is the
 * wlroots headless backend; otherwise requires a tam headless backend. */
struct wlr_output *tp_headless_add_output(struct wlr_backend *backend,
	unsigned int width, unsigned int height);

#endif
