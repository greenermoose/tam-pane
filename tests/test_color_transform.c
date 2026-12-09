/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Golden vectors captured from wlroots 0.20 wlr_color_transform_eval
 * on 2026-12-09 (probe linked against libwlroots, ramps from
 * tp_gamma_fill_lut(4500,256)). Bit-exact float comparison. */
#include "check.h"
#include "tam-pane/color_transform.h"
#include "tam-pane/gamma.h"
#include <stdint.h>
#include <string.h>

static uint32_t fbits(float v) {
	uint32_t bits;
	memcpy(&bits, &v, sizeof(bits));
	return bits;
}

static void test_golden_eval(void) {
	uint16_t r[256], g[256], b[256];
	tp_gamma_fill_lut(4500, 256, r, g, b);
	struct tp_color_transform *tr = tp_color_transform_new(256, r, g, b);
	CHECK(tr != NULL);
	CHECK(tr->dim == 256);

	static const struct {
		float x;
		uint32_t bits[3];
	} cases[] = {
		{0.0f, {0x00000000u, 0x00000000u, 0x00000000u}},
		{0.1f, {0x3dcccccdU, 0x3daeb4aeU, 0x3d968c97U}},
		{1.0f / 3.0f, {0x3eaaaaabU, 0x3e919692U, 0x3e7ae4fbU}},
		{0.5f, {0x3f000000U, 0x3eda62daU, 0x3ebc2bbcU}},
		{0.75f, {0x3f400000U, 0x3f23ca64U, 0x3f0d20cdU}},
		{0.999f, {0x3f7fbe77U, 0x3f5a2b02U, 0x3f3bfb8aU}},
		{1.0f, {0x3f800000U, 0x3f5a62daU, 0x3f3c2bbcU}},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		float in[3] = {cases[i].x, cases[i].x, cases[i].x};
		float out[3] = {0, 0, 0};
		tp_color_transform_eval(tr, out, in);
		for (int c = 0; c < 3; c++)
			CHECK(fbits(out[c]) == cases[i].bits[c]);
	}
	tp_color_transform_unref(tr);
}

static void test_identity_and_clamp(void) {
	uint16_t id[256];
	for (int i = 0; i < 256; i++)
		id[i] = (uint16_t)(i * 257u);
	struct tp_color_transform *tr = tp_color_transform_new(256, id, id, id);
	CHECK(tr != NULL);
	float in[3] = {0.25f, 0.5f, 0.25f};
	float out[3] = {0, 0, 0};
	tp_color_transform_eval(tr, out, in);
	CHECK(fbits(out[0]) == 0x3e800000u);
	CHECK(fbits(out[1]) == 0x3f000000u);
	/* Out of range clamps (wlroots reads through its clamped getter). */
	float hi[3] = {2.0f, -1.0f, 1.0f};
	tp_color_transform_eval(tr, out, hi);
	CHECK(out[0] == 1.0f);
	CHECK(out[1] == 0.0f);
	CHECK(out[2] == 1.0f);
	/* NULL transform is identity. */
	tp_color_transform_eval(NULL, out, in);
	CHECK(out[0] == 0.25f && out[1] == 0.5f && out[2] == 0.25f);
	tp_color_transform_unref(tr);
}

static void test_resample_golden(void) {
	uint16_t r[256], g[256], b[256];
	tp_gamma_fill_lut(4500, 256, r, g, b);
	struct tp_color_transform *tr = tp_color_transform_new(256, r, g, b);
	CHECK(tr != NULL);

	static const struct {
		int i;
		uint16_t v[3];
	} g256[] = {
		{0, {0, 0, 0}},
		{1, {257, 219, 189}},
		{63, {16191, 13812, 11901}},
		{127, {32639, 27843, 23991}},
		{128, {32896, 28063, 24180}},
		{200, {51400, 43848, 37781}},
		{254, {65278, 55687, 47982}},
		{255, {65535, 55906, 48171}},
	};
	uint16_t out_r[256], out_g[256], out_b[256];
	CHECK(tp_color_transform_resample_u16(tr, 256, out_r, out_g, out_b));
	for (size_t k = 0; k < sizeof(g256) / sizeof(g256[0]); k++) {
		int i = g256[k].i;
		CHECK(out_r[i] == g256[k].v[0]);
		CHECK(out_g[i] == g256[k].v[1]);
		CHECK(out_b[i] == g256[k].v[2]);
	}

	static const struct {
		int i;
		uint16_t v[3];
	} g1024[] = {
		{0, {0, 0, 0}},
		{1, {64, 55, 47}},
		{341, {21845, 18635, 16057}},
		{512, {32800, 27980, 24109}},
		{677, {43370, 36997, 31878}},
		{1022, {65471, 55851, 48124}},
		{1023, {65535, 55906, 48171}},
	};
	static uint16_t big_r[1024], big_g[1024], big_b[1024];
	CHECK(tp_color_transform_resample_u16(tr, 1024, big_r, big_g, big_b));
	for (size_t k = 0; k < sizeof(g1024) / sizeof(g1024[0]); k++) {
		int i = g1024[k].i;
		CHECK(big_r[i] == g1024[k].v[0]);
		CHECK(big_g[i] == g1024[k].v[1]);
		CHECK(big_b[i] == g1024[k].v[2]);
	}
	/* Same-size resample reproduces the source ramps exactly. */
	for (int i = 0; i < 256; i++) {
		CHECK(out_r[i] == r[i]);
		CHECK(out_g[i] == g[i]);
		CHECK(out_b[i] == b[i]);
	}
	CHECK(!tp_color_transform_resample_u16(tr, 1, out_r, out_g, out_b));
	CHECK(!tp_color_transform_resample_u16(tr, 256, NULL, out_g, out_b));
	tp_color_transform_unref(tr);
}

static void test_lifecycle(void) {
	CHECK(tp_color_transform_alloc(0) == NULL);
	CHECK(tp_color_transform_new(4, NULL, NULL, NULL) == NULL);
	struct tp_color_transform *tr = tp_color_transform_alloc(4);
	CHECK(tr != NULL);
	CHECK(tr->refcount == 1);
	CHECK(tp_color_transform_lut(tr, 0) == tr->lut);
	CHECK(tp_color_transform_lut(tr, 1) == tr->lut + 4);
	CHECK(tp_color_transform_lut(tr, 3) == NULL);
	CHECK(tp_color_transform_lut(NULL, 0) == NULL);
	CHECK(tp_color_transform_ref(tr) == tr);
	CHECK(tr->refcount == 2);
	tp_color_transform_unref(tr);
	CHECK(tr->refcount == 1);
	tp_color_transform_unref(tr);
	tp_color_transform_unref(NULL);
	CHECK(tp_color_transform_ref(NULL) == NULL);

	/* NaN input must clamp cleanly to 0 without UB. */
	struct tp_color_transform *tr2 = tp_color_transform_alloc(4);
	CHECK(tr2 != NULL);
	for (int c = 0; c < 3; c++) {
		uint16_t *l = tp_color_transform_lut(tr2, c);
		l[0] = 0; l[1] = 21845; l[2] = 43690; l[3] = 65535;
	}
	float nan_in[3] = {0.0f / 0.0f, -1.0f, 2.0f};
	float nan_out[3] = {0.5f, 0.5f, 0.5f};
	tp_color_transform_eval(tr2, nan_out, nan_in);
	CHECK(nan_out[0] == 0.0f && nan_out[1] == 0.0f && nan_out[2] == 1.0f);
	tp_color_transform_eval(NULL, nan_out, nan_in);
	CHECK(nan_out[0] == 0.0f && nan_out[1] == 0.0f && nan_out[2] == 1.0f);
	tp_color_transform_unref(tr2);
}

int main(void) {
	test_golden_eval();
	test_identity_and_clamp();
	test_resample_golden();
	test_lifecycle();
	CHECK_DONE("test_color_transform");
}
