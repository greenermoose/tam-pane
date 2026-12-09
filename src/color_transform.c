/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own 3x1D LUT color transform (P6 0.7.54). Mirrors wlroots
 * render/color.c LUT evaluation (MIT); see UPSTREAM.md. */
#include "tam-pane/color_transform.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct tp_color_transform *tp_color_transform_alloc(size_t dim) {
	if (dim == 0)
		return NULL;
	if (dim > (SIZE_MAX - sizeof(struct tp_color_transform)) /
			(3 * sizeof(uint16_t)))
		return NULL;
	size_t size = sizeof(struct tp_color_transform) +
		3 * dim * sizeof(uint16_t);
	struct tp_color_transform *tr = calloc(1, size);
	if (!tr)
		return NULL;
	tr->dim = dim;
	tr->refcount = 1;
	return tr;
}

struct tp_color_transform *tp_color_transform_new(size_t dim,
		const uint16_t *r, const uint16_t *g, const uint16_t *b) {
	if (!r || !g || !b)
		return NULL;
	struct tp_color_transform *tr = tp_color_transform_alloc(dim);
	if (!tr)
		return NULL;
	uint16_t *lut = tr->lut;
	memcpy(lut, r, dim * sizeof(uint16_t));
	memcpy(lut + dim, g, dim * sizeof(uint16_t));
	memcpy(lut + 2 * dim, b, dim * sizeof(uint16_t));
	return tr;
}

struct tp_color_transform *tp_color_transform_ref(
		struct tp_color_transform *tr) {
	if (tr)
		tr->refcount++;
	return tr;
}

void tp_color_transform_unref(struct tp_color_transform *tr) {
	if (!tr)
		return;
	if (--tr->refcount == 0)
		free(tr);
}

uint16_t *tp_color_transform_lut(struct tp_color_transform *tr, int channel) {
	if (!tr || channel < 0 || channel > 2)
		return NULL;
	return tr->lut + (size_t)channel * tr->dim;
}

const uint16_t *tp_color_transform_lut_ro(
		const struct tp_color_transform *tr, int channel) {
	if (!tr || channel < 0 || channel > 2)
		return NULL;
	return tr->lut + (size_t)channel * tr->dim;
}

static double clamp01(double x) {
	if (!(x > 0.0))
		return 0.0;
	if (x >= 1.0)
		return 1.0;
	return x;
}

static double lut_get(const uint16_t *lut, size_t len, size_t i) {
	if (i >= len)
		i = len - 1;
	/* wlroots divides in float, then widens; keep bit-exact parity. */
	return (double)((float)lut[i] / (float)UINT16_MAX);
}

/* wlroots lut_1d_eval, split so resampling shares one index per sample.
 * wlroots computes pos in float (float x size_t) before widening. */
static double lut_eval_at(const uint16_t *lut, size_t len, double x,
		size_t *idx, double *frac) {
	double pos = (double)((float)x * (float)(len - 1));
	double int_part;
	double fr = modf(pos, &int_part);
	if (idx)
		*idx = (size_t)int_part;
	if (frac)
		*frac = fr;
	double a = lut_get(lut, len, (size_t)int_part);
	double b = lut_get(lut, len, (size_t)int_part + 1);
	return a * (1.0 - fr) + b * fr;
}

static double lut_eval_shared(const uint16_t *lut, size_t len, size_t idx,
		double frac) {
	double a = lut_get(lut, len, idx);
	double b = lut_get(lut, len, idx + 1);
	return a * (1.0 - frac) + b * frac;
}

void tp_color_transform_eval(const struct tp_color_transform *tr,
		float out[3], const float in[3]) {
	if (!out || !in)
		return;
	if (!tr) {
		for (int i = 0; i < 3; i++)
			out[i] = (float)clamp01((double)in[i]);
		return;
	}
	for (int i = 0; i < 3; i++) {
		double x = clamp01((double)in[i]);
		out[i] = (float)lut_eval_at(tr->lut + (size_t)i * tr->dim,
			tr->dim, x, NULL, NULL);
	}
}

static uint16_t float_to_u16(float v) {
	if (!(v > 0.0f))
		return 0;
	if (v >= 1.0f)
		return 65535u;
	return (uint16_t)lroundf(v * 65535.0f);
}

bool tp_color_transform_resample_u16(const struct tp_color_transform *tr,
		size_t out_dim, uint16_t *r, uint16_t *g, uint16_t *b) {
	if (out_dim < 2 || !r || !g || !b)
		return false;
	uint16_t *dst[3] = {r, g, b};
	if (!tr) {
		for (size_t i = 0; i < out_dim; i++) {
			float t = (float)i / (float)(out_dim - 1);
			uint16_t v = float_to_u16(t);
			r[i] = v;
			g[i] = v;
			b[i] = v;
		}
		return true;
	}
	for (size_t i = 0; i < out_dim; i++) {
		float t = (float)i / (float)(out_dim - 1);
		size_t idx = 0;
		double frac = 0.0;
		/* First channel computes the shared index; all three use it. */
		for (int c = 0; c < 3; c++) {
			const uint16_t *lut = tr->lut + (size_t)c * tr->dim;
			double v;
			if (c == 0) {
				v = lut_eval_at(lut, tr->dim, (double)t, &idx, &frac);
			} else {
				v = lut_eval_shared(lut, tr->dim, idx, frac);
			}
			dst[c][i] = float_to_u16((float)v);
		}
	}
	return true;
}
