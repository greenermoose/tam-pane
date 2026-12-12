/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_TP_OUTPUT_H
#define TAM_PANE_TP_OUTPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif

/*
 * Native output view (P6 0.7.56). tp_output_snapshot() walks the
 * wlroots mode list once into a fixed array and records the preferred
 * index, so preferred-mode and mode-match queries are plain array
 * scans over values instead of pointer chases through wl_list nodes,
 * and the preferred lookup is O(1). Backends in practice expose at
 * most a handful of modes (KMS enumerates connector modes, headless
 * and nested expose none); past TP_OUTPUT_MAX_MODES the snapshot keeps
 * the first entries in backend order and flags truncation rather than
 * allocating. The wlr_output itself stays the protocol object until
 * the 0.8.4 wl_output cutover; this view is the backend-facing API.
 * Decisions: arch/backend.md.
 */
#define TP_OUTPUT_MAX_MODES 64u
#define TP_OUTPUT_NAME_MAX 40u

struct tp_mode {
	int32_t width, height;
	int32_t refresh; /* mHz */
	bool preferred;
	struct tp_hw_output_mode *wlr;
};

struct tp_output {
	struct tp_hw_output *wlr;
	char name[TP_OUTPUT_NAME_MAX];
	struct tp_mode modes[TP_OUTPUT_MAX_MODES];
	size_t modes_len;
	size_t preferred_index; /* valid when has_preferred */
	bool has_preferred;
	bool truncated; /* backend offered more than the cap */
};

/* Snapshot modes and name from output. False when either is NULL, or
 * the output has no name yet (modes are still snapshotted). */
bool tp_output_snapshot(struct tp_hw_output *output, struct tp_output *out);

/* Preferred mode with wlroots wlr_output_preferred_mode semantics:
 * the first flagged-preferred mode, else the first mode, else NULL. O(1). */
const struct tp_mode *tp_output_preferred_mode(const struct tp_output *out);

/*
 * Mode match with the monitor semantics Fred's logs rely on: exact
 * width/height; refresh_mhz <= 0 takes the highest refresh, otherwise
 * the closest refresh. NULL when nothing matches. The caller applies
 * its own tolerance policy (tp_monitor_set_mode refuses >10 mHz).
 */
const struct tp_mode *tp_output_find_mode(const struct tp_output *out,
	int32_t width, int32_t height, int32_t refresh_mhz);

#endif
