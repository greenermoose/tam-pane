/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* Own nested Wayland test backend (P6 0.7.29; libtam-wire in 0.7.55):
 * sole nested path (TAM_PANE_NESTED=wlr retired). SHM-only; each
 * wlr_output is an xdg-toplevel window on the parent compositor,
 * spoken to over libtam-wire.a client mode (arch/nested.md). */
#include "tam-pane/buffer.h"
#include "tam-pane/nested.h"
#include "nested_internal.h"

#include <drm/drm_fourcc.h>
#include <limits.h>
#include "tam-pane/region.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <tam.h>
#include <tam_wire.h>
#include <tam_wire_protocol.h>
#include <tam_wire_xdg_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <tam_wire_fractional_protocol.h>
#include "tam-pane/platform/native.h"

bool tp_nested_test_shm_buffer(struct tp_nested_backend *backend,
	struct tp_hw_buffer *tp_hw_buffer);
uint32_t tp_nested_drm_to_wl_shm(uint32_t drm);
