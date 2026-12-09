/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_COLOR_TRANSFORM_H
#define TAM_PANE_COLOR_TRANSFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Own 3x1D LUT color transform (P6 0.7.54), replacing wlroots'
 * wlr_color_transform. Only the LUT_3X1D kind exists: it is the only
 * kind tam-pane ever builds (gamma ramps, client gamma tables), and
 * the only consumer is evaluation onto a KMS gamma grid. The whole
 * transform (header + three ramps) is one allocation.
 *
 * Evaluation matches wlroots render/color.c lut_1d_eval exactly for
 * inputs in [0,1] (double math, cast to float). Inputs outside
 * [0,1] are clamped; wlroots reads out of bounds there through its
 * clamped index getter, which no caller relies on. A NULL transform
 * evaluates as identity. See arch/renderer.md. */
struct tp_color_transform {
	size_t dim;
	uint32_t refcount;
	uint16_t lut[]; /* 3 * dim entries: r, then g, then b */
};

/* Allocate a zeroed transform with dim-entry ramps. NULL on error. */
struct tp_color_transform *tp_color_transform_alloc(size_t dim);

/* Allocate and copy three ramps. NULL when any ramp is NULL or on error. */
struct tp_color_transform *tp_color_transform_new(size_t dim,
	const uint16_t *r, const uint16_t *g, const uint16_t *b);

struct tp_color_transform *tp_color_transform_ref(
	struct tp_color_transform *tr);
void tp_color_transform_unref(struct tp_color_transform *tr);

/* Ramp base for channel 0, 1, or 2; NULL for other channels or NULL tr. */
uint16_t *tp_color_transform_lut(struct tp_color_transform *tr, int channel);
const uint16_t *tp_color_transform_lut_ro(
	const struct tp_color_transform *tr, int channel);

/* Evaluate in[3] through the three ramps into out[3]. NULL tr is identity. */
void tp_color_transform_eval(const struct tp_color_transform *tr,
	float out[3], const float in[3]);

/* Resample onto a uniform out_dim grid as uint16 ramps (the KMS gamma
 * blob shape): sample i uses t = i/(out_dim-1), evaluated through the
 * shared per-sample index. Results match per-sample eval plus the
 * clamp-and-round conversion in kms_state.c. NULL tr is identity.
 * Returns false on bad arguments. */
bool tp_color_transform_resample_u16(const struct tp_color_transform *tr,
	size_t out_dim, uint16_t *r, uint16_t *g, uint16_t *b);

#endif
