/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native output view (P6 0.7.56). See include/tam-pane/tp_output.h. */
#include "tam-pane/tp_output.h"
#include <stdio.h>
#include <string.h>

bool tp_output_snapshot(struct tp_hw_output *output, struct tp_output *out) {
	if (!output || !out)
		return false;
	memset(out, 0, sizeof(*out));
	out->wlr = output;
	snprintf(out->name, sizeof(out->name), "%s",
		output->name ? output->name : "");

	struct tp_hw_output_mode *mode;
	tp_list_for_each(mode, &output->modes, link) {
		if (out->modes_len >= TP_OUTPUT_MAX_MODES) {
			out->truncated = true;
			/* Even when truncated (>64 EDID modes), preserve the first
			 * preferred mode by placing it in the last slot. */
			if (mode->preferred && !out->has_preferred) {
				size_t idx = TP_OUTPUT_MAX_MODES - 1;
				struct tp_mode *dst = &out->modes[idx];
				dst->width = mode->width;
				dst->height = mode->height;
				dst->refresh = mode->refresh;
				dst->preferred = true;
				dst->wlr = mode;
				out->has_preferred = true;
				out->preferred_index = idx;
				break;
			}
			continue;
		}
		struct tp_mode *dst = &out->modes[out->modes_len];
		dst->width = mode->width;
		dst->height = mode->height;
		dst->refresh = mode->refresh;
		dst->preferred = mode->preferred;
		dst->wlr = mode;
		if (mode->preferred && !out->has_preferred) {
			out->has_preferred = true;
			out->preferred_index = out->modes_len;
		}
		out->modes_len++;
	}
	return output->name != NULL;
}

const struct tp_mode *tp_output_preferred_mode(const struct tp_output *out) {
	if (!out || out->modes_len == 0)
		return NULL;
	if (out->has_preferred && out->preferred_index < out->modes_len)
		return &out->modes[out->preferred_index];
	return &out->modes[0];
}

const struct tp_mode *tp_output_find_mode(const struct tp_output *out,
	int32_t width, int32_t height, int32_t refresh_mhz) {
	if (!out)
		return NULL;
	const struct tp_mode *best = NULL;
	int64_t best_diff = 0;
	for (size_t i = 0; i < out->modes_len; i++) {
		const struct tp_mode *m = &out->modes[i];
		if (m->width != width || m->height != height)
			continue;
		if (refresh_mhz <= 0) {
			if (!best || m->refresh > best->refresh)
				best = m;
		} else {
			int64_t diff = (int64_t)m->refresh - (int64_t)refresh_mhz;
			if (diff < 0)
				diff = -diff;
			if (!best || diff < best_diff) {
				best = m;
				best_diff = diff;
			}
		}
	}
	return best;
}
