/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_HEADLESS_H
#define TAM_PANE_HEADLESS_H

#include <stdbool.h>
#include <tam_loop.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* P6 0.7.26: own headless test backend. TAM_PANE_HEADLESS=wlr is rejected.
 * Matches the wlroots 0.20 headless contract over the own SHM
 * allocator (sole non-DMABUF allocator since 0.7.54). */

/* Validate TAM_PANE_HEADLESS. unset/""/"tam" -> tam; rejects retired "wlr". */
bool tp_headless_env_valid(bool *out_use_tam);

/* True when TAM_PANE_HEADLESS selects the tam headless backend. */
bool tp_headless_env_use_tam(void);

/* Create the tam headless backend, adding WLR_HEADLESS_OUTPUTS (default 1)
 * outputs at 1280x720 before start (mirrors wlroots attempt_headless_backend). */
struct tp_hw_backend *tp_headless_backend_create(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop);

bool tp_backend_is_tam_headless(const struct tp_hw_backend *backend);

/* Add an output. Requires a tam headless backend. */
struct tp_hw_output *tp_headless_add_output(struct tp_hw_backend *backend,
	unsigned int width, unsigned int height);

#endif
