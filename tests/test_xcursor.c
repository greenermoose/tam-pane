/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/xcursor.c via tp_xcursor_ops. */
#include "check.h"
#include "tam-pane/cursor.h"
#include "tam-pane/xcursor.h"
#include <drm/drm_fourcc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tam-pane/output_layout.h"

/* ---- Minimal Xcursor file builder ---- */

#define TBUF_MAX 4096
static uint8_t tbuf[TBUF_MAX];
static size_t tpos;

static void t_u32(uint32_t v) {
	tbuf[tpos++] = (uint8_t)v;
	tbuf[tpos++] = (uint8_t)(v >> 8);
	tbuf[tpos++] = (uint8_t)(v >> 16);
	tbuf[tpos++] = (uint8_t)(v >> 24);
}

/* Begin a file with ntoc table entries; call t_image() per entry, then
 * t_end() to patch positions. */
static uint32_t toc_pos_off[16];

static void t_begin(uint32_t ntoc) {
	tpos = 0;
	t_u32(0x72756358u);
	t_u32(16);
	t_u32(1);
	t_u32(ntoc);
	for (size_t i = 0; i < ntoc; i++) {
		toc_pos_off[i] = (uint32_t)tpos + 8;
		t_u32(0);
		t_u32(0);
		t_u32(0);
	}
}

/* Append one image chunk; subtype selects nominal size. Frame f fills
 * every pixel with byte f (ARGB identical channels). */
static void t_image(uint32_t subtype, uint32_t w, uint32_t h,
	uint32_t xhot, uint32_t yhot, uint8_t fill) {
	size_t at = tpos;
	t_u32(36);
	t_u32(0xfffd0002u);
	t_u32(subtype);
	t_u32(1);
	t_u32(w);
	t_u32(h);
	t_u32(xhot);
	t_u32(yhot);
	t_u32(10); /* delay */
	for (uint32_t i = 0; i < w * h * 4; i++)
		tbuf[tpos++] = fill;
	(void)at;
}

static uint32_t pending_type[16];
static uint32_t pending_sub[16];
static size_t pn;

static void t_plan(uint32_t type, uint32_t subtype) {
	pending_type[pn] = type;
	pending_sub[pn] = subtype;
	pn++;
}

/* Types+subtypes must be planned before t_begin via t_plan_reset/t_plan;
 * chunk bodies are appended after the table in plan order. */
static void t_plan_reset(void) {
	pn = 0;
}

static void t_begin_planned(void) {
	size_t n = pn;
	uint32_t types[16], subs[16];
	for (size_t i = 0; i < n; i++) {
		types[i] = pending_type[i];
		subs[i] = pending_sub[i];
	}
	t_begin((uint32_t)n);
	for (size_t i = 0; i < n; i++) {
		/* patch type/subtype now; positions patched in t_seal */
		uint8_t *toc = tbuf + 16 + i * 12;
		toc[0] = (uint8_t)types[i];
		toc[1] = (uint8_t)(types[i] >> 8);
		toc[2] = (uint8_t)(types[i] >> 16);
		toc[3] = (uint8_t)(types[i] >> 24);
		toc[4] = (uint8_t)subs[i];
		toc[5] = (uint8_t)(subs[i] >> 8);
		toc[6] = (uint8_t)(subs[i] >> 16);
		toc[7] = (uint8_t)(subs[i] >> 24);
		toc_pos_off[i] = 16 + (uint32_t)i * 12 + 8;
	}
}

/* Record the current tail as the body of plan entry idx. */
static void t_seal(size_t idx) {
	uint32_t at = (uint32_t)tpos;
	uint8_t *p = tbuf + toc_pos_off[idx];
	p[0] = (uint8_t)at;
	p[1] = (uint8_t)(at >> 8);
	p[2] = (uint8_t)(at >> 16);
	p[3] = (uint8_t)(at >> 24);
}

static void t_comment_body(void) {
	t_u32(20);
	t_u32(0xfffd0001u);
	t_u32(1);
	t_u32(1);
	t_u32(4);
	t_u32(0);
	tbuf[tpos++] = 'h';
	tbuf[tpos++] = 'i';
	tbuf[tpos++] = '!';
	tbuf[tpos++] = '\0';
}

/* ---- Fake file/env ops ---- */

#define FMAX 8
struct fake_file {
	char path[256];
	uint8_t data[TBUF_MAX];
	size_t len;
};

struct fake {
	struct fake_file files[FMAX];
	size_t nfiles;
	const char *dirs[4];
	const char *env_key[4];
	const char *env_val[4];
	size_t nenv;
	int load_calls;
	char last_path[256];
};

static uint8_t *fake_load(void *ctx, const char *path, size_t *out_len) {
	struct fake *f = ctx;
	if (out_len)
		*out_len = 0;
	snprintf(f->last_path, sizeof(f->last_path), "%s", path);
	f->load_calls++;
	for (size_t i = 0; i < f->nfiles; i++) {
		if (strcmp(f->files[i].path, path) == 0) {
			if (out_len)
				*out_len = f->files[i].len;
			return f->files[i].data;
		}
	}
	return NULL;
}

static void fake_free(void *ctx, uint8_t *data) {
	(void)ctx;
	(void)data;
}

static const char *fake_getenv(void *ctx, const char *name) {
	struct fake *f = ctx;
	for (size_t i = 0; i < f->nenv; i++) {
		if (strcmp(f->env_key[i], name) == 0)
			return f->env_val[i];
	}
	return NULL;
}

static void fake_add(struct fake *f, const char *path, const uint8_t *data,
	size_t len) {
	snprintf(f->files[f->nfiles].path,
		sizeof(f->files[f->nfiles].path), "%s", path);
	memcpy(f->files[f->nfiles].data, data, len);
	f->files[f->nfiles].len = len;
	f->nfiles++;
}

/* Snapshot the current builder buffer into a fake file. */
static void fake_add_built(struct fake *f, const char *path) {
	fake_add(f, path, tbuf, tpos);
}

static struct tp_xcursor_ops *fake_ops_ptr(struct fake *f,
	struct tp_xcursor_ops *ops) {
	ops->load_file = fake_load;
	ops->free_file = fake_free;
	ops->search_dirs = f->dirs[0] ? f->dirs : NULL;
	ops->getenv = fake_getenv;
	return ops;
}

/* ---- Tests ---- */

static void test_env_validation(void) {
	bool use_tam = false;

	/* Since 0.7.11 the tam loader is the default. */
	unsetenv("TAM_PANE_XCURSOR");
	CHECK(tp_xcursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_XCURSOR", "", 1);
	use_tam = false;
	CHECK(tp_xcursor_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_XCURSOR", "tam", 1);
	use_tam = false;
	CHECK(tp_xcursor_env_valid(&use_tam) && use_tam);

	/* The wlr manager path retired in 0.7.12. */
	setenv("TAM_PANE_XCURSOR", "wlr", 1);
	use_tam = true;
	CHECK(!tp_xcursor_env_valid(&use_tam));

	setenv("TAM_PANE_XCURSOR", "bogus", 1);
	use_tam = true;
	CHECK(!tp_xcursor_env_valid(&use_tam));

	setenv("TAM_PANE_XCURSOR", "WLR", 1);
	CHECK(!tp_xcursor_env_valid(NULL));

	unsetenv("TAM_PANE_XCURSOR");
}

static void test_parse_single(void) {
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 1, 0, 0x7f);
	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == 0);
	CHECK(img.width == 2 && img.height == 2);
	CHECK(img.xhot == 1 && img.yhot == 0);
	CHECK(img.delay == 10);
	CHECK(img.pixels && img.pixels[0] == 0x7f7f7f7fu);
	tp_xcursor_image_finish(&img);
	CHECK(img.pixels == NULL && img.width == 0);
}

static void test_parse_size_selection(void) {
	struct tp_xcursor_image img = {0};

	t_plan_reset();
	t_plan(0xfffd0002u, 16);
	t_plan(0xfffd0002u, 32);
	t_begin_planned();
	t_seal(0);
	t_image(16, 2, 2, 0, 0, 0x10);
	t_seal(1);
	t_image(32, 4, 4, 0, 0, 0x20);

	CHECK(tp_xcursor_parse(tbuf, tpos, 16, &img) == 0);
	CHECK(img.pixels[0] == 0x10101010u);
	tp_xcursor_image_finish(&img);

	/* Smallest subtype >= want wins. */
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == 0);
	CHECK(img.width == 4 && img.pixels[0] == 0x20202020u);
	tp_xcursor_image_finish(&img);

	/* Nothing >= want: largest wins. */
	CHECK(tp_xcursor_parse(tbuf, tpos, 48, &img) == 0);
	CHECK(img.width == 4 && img.pixels[0] == 0x20202020u);
	tp_xcursor_image_finish(&img);

	/* Below all: smallest wins. */
	CHECK(tp_xcursor_parse(tbuf, tpos, 8, &img) == 0);
	CHECK(img.width == 2 && img.pixels[0] == 0x10101010u);
	tp_xcursor_image_finish(&img);

	/* Zero want means the 24 default: picks 32. */
	CHECK(tp_xcursor_parse(tbuf, tpos, 0, &img) == 0);
	CHECK(img.width == 4);
	tp_xcursor_image_finish(&img);
}

static void test_parse_animation_first_frame(void) {
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0xaa);
	t_seal(1);
	t_image(24, 2, 2, 0, 0, 0xbb);
	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == 0);
	CHECK(img.pixels[0] == 0xaaaaaaaaU);
	tp_xcursor_image_finish(&img);
}

static void test_parse_hotspot_clamp(void) {
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 99, 98, 0x01);
	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == 0);
	CHECK(img.xhot == 2 && img.yhot == 2);
	tp_xcursor_image_finish(&img);
}

static void test_parse_rejects(void) {
	struct tp_xcursor_image img = {0};

	/* Bad magic. */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0x01);
	tbuf[0] = 'N';
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == -1);

	/* Truncated header and NULL input. */
	CHECK(tp_xcursor_parse(tbuf, 10, 24, &img) == -1);
	CHECK(tp_xcursor_parse(NULL, 100, 24, &img) == -1);
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, NULL) == -1);

	/* Zero TOC entries. */
	tpos = 0;
	t_u32(0x72756358u);
	t_u32(16);
	t_u32(1);
	t_u32(0);
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == -1);

	/* Comment-only file: no usable image. */
	t_plan_reset();
	t_plan(0xfffd0001u, 1);
	t_begin_planned();
	t_seal(0);
	t_comment_body();
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == -1);

	/* Zero-size image. */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 0, 2, 0, 0, 0x01);
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == -1);

	/* Oversized dimensions (patch the chunk width to 1024). */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0x01);
	tbuf[tpos - 36] = 0x00;
	tbuf[tpos - 35] = 0x04;
	CHECK(tp_xcursor_parse(tbuf, tpos, 24, &img) == -1);

	/* Pixel data truncated. */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 4, 4, 0, 0, 0x01);
	CHECK(tp_xcursor_parse(tbuf, tpos - 7, 24, &img) == -1);
}

static void test_lookup_theme(void) {
	struct fake f = {0};
	struct tp_xcursor_ops ops_storage;
	struct tp_xcursor_ops *ops;
	f.dirs[0] = "/d0";
	f.dirs[1] = "/d1";
	f.dirs[2] = NULL;
	ops = fake_ops_ptr(&f, &ops_storage);

	/* Theme t1 carries "ptr" (subtype 20); "default" carries "other". */
	t_plan_reset();
	t_plan(0xfffd0002u, 20);
	t_begin_planned();
	t_seal(0);
	t_image(20, 2, 2, 0, 0, 0x11);
	fake_add_built(&f, "/d1/t1/cursors/ptr");

	t_plan_reset();
	t_plan(0xfffd0002u, 20);
	t_begin_planned();
	t_seal(0);
	t_image(20, 3, 3, 1, 1, 0x22);
	fake_add_built(&f, "/d1/default/cursors/other");

	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_load_named("t1", 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.width == 2 && img.pixels[0] == 0x11111111u);
	tp_xcursor_image_finish(&img);

	/* Falls back to the default theme for names the theme lacks. */
	CHECK(tp_xcursor_load_named("t1", 24, "other", ops, &f,
		&img) == 0);
	CHECK(img.width == 3 && img.xhot == 1 && img.yhot == 1);
	tp_xcursor_image_finish(&img);

	/* Missing everywhere. */
	CHECK(tp_xcursor_load_named("t1", 24, "nope", ops, &f, &img) == -1);

	/* Corrupt file in the only hit: still -1, no fallback accident. */
	uint8_t junk[8] = {1, 2, 3, 4, 5, 6, 7, 8};
	fake_add(&f, "/d0/t1/cursors/junk", junk, sizeof(junk));
	CHECK(tp_xcursor_load_named("t1", 24, "junk", ops, &f, &img) == -1);

	/* Traversal and empty names are refused without touching files. */
	int before = f.load_calls;
	CHECK(tp_xcursor_load_named("t1", 24, "../x", ops, &f, &img) == -1);
	CHECK(tp_xcursor_load_named("t1", 24, "a/b", ops, &f, &img) == -1);
	CHECK(tp_xcursor_load_named("t1", 24, "", ops, &f, &img) == -1);
	CHECK(f.load_calls == before);

	/* A hostile theme name falls back to default without touching it. */
	CHECK(tp_xcursor_load_named("../t", 24, "other", ops, &f,
		&img) == 0);
	CHECK(strstr(f.last_path, "..") == NULL);
	CHECK(strstr(f.last_path, "/default/") != NULL);
	tp_xcursor_image_finish(&img);
}

static void test_lookup_env_theme(void) {
	struct fake f = {0};
	struct tp_xcursor_ops ops_storage;
	struct tp_xcursor_ops *ops;
	f.dirs[0] = "/d";
	f.dirs[1] = NULL;
	f.nenv = 0; /* set per-case below */
	ops = fake_ops_ptr(&f, &ops_storage);

	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0x33);
	fake_add_built(&f, "/d/t1/cursors/ptr");
	fake_add_built(&f, "/d/default/cursors/ptr");

	/* NULL theme with XCURSOR_THEME set uses the env theme ... */
	f.env_key[0] = "XCURSOR_THEME";
	f.env_val[0] = "t1";
	f.nenv = 1;
	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_load_named(NULL, 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.pixels[0] == 0x33333333u);
	CHECK(strstr(f.last_path, "/t1/") != NULL);
	tp_xcursor_image_finish(&img);

	/* ... and without it falls back to "default". */
	f.nenv = 0;
	CHECK(tp_xcursor_load_named(NULL, 24, "ptr", ops, &f, &img) == 0);
	CHECK(strstr(f.last_path, "/default/") != NULL);
	tp_xcursor_image_finish(&img);

	/* XCURSOR_PATH entries become the search dirs. */
	struct fake g = {0};
	g.env_key[0] = "XCURSOR_PATH";
	g.env_val[0] = "/xp";
	g.nenv = 1;
	struct tp_xcursor_ops ops2_storage;
	struct tp_xcursor_ops *ops2 = fake_ops_ptr(&g, &ops2_storage);
	ops2->search_dirs = NULL; /* force the XCURSOR_PATH branch */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0x44);
	g.nfiles = 0;
	fake_add(&g, "/xp/t1/cursors/ptr", tbuf, tpos);
	CHECK(tp_xcursor_load_named("t1", 24, "ptr", ops2, &g, &img) == 0);
	CHECK(img.pixels[0] == 0x44444444u);
	tp_xcursor_image_finish(&img);
}

static void fake_add_text(struct fake *f, const char *path,
	const char *text) {
	fake_add(f, path, (const uint8_t *)text, strlen(text));
}

static void test_lookup_inherits(void) {
	struct fake f = {0};
	struct tp_xcursor_ops ops_storage;
	struct tp_xcursor_ops *ops;
	f.dirs[0] = "/d";
	f.dirs[1] = NULL;
	ops = fake_ops_ptr(&f, &ops_storage);

	/* t1 carries no cursor files and inherits t2. */
	fake_add_text(&f, "/d/t1/index.theme",
		"[Icon Theme]\nName=t1\nInherits=t2\n");
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 2, 2, 0, 0, 0x55);
	fake_add_built(&f, "/d/t2/cursors/ptr");

	struct tp_xcursor_image img = {0};
	CHECK(tp_xcursor_load_named("t1", 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.pixels[0] == 0x55555555u);
	tp_xcursor_image_finish(&img);

	/* Direct hits win over inherited ones. */
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 3, 3, 0, 0, 0x66);
	fake_add_built(&f, "/d/t1/cursors/ptr");
	CHECK(tp_xcursor_load_named("t1", 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.width == 3);
	tp_xcursor_image_finish(&img);

	/* Inheritance cycles terminate without a hit. */
	fake_add_text(&f, "/d/c1/index.theme",
		"[Icon Theme]\nInherits=c2\n");
	fake_add_text(&f, "/d/c2/index.theme",
		"[Icon Theme]\nInherits=c1\n");
	CHECK(tp_xcursor_load_named("c1", 24, "ptr", ops, &f, &img) == -1);

	/* Comma lists with whitespace; first hit wins. */
	fake_add_text(&f, "/d/m/index.theme",
		"[Icon Theme]\nInherits = t9 , t2\n");
	CHECK(tp_xcursor_load_named("m", 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.pixels[0] == 0x55555555u);
	tp_xcursor_image_finish(&img);

	/* Inherits outside [Icon Theme] is ignored. */
	fake_add_text(&f, "/d/n/index.theme",
		"[Other]\nInherits=t2\n");
	CHECK(tp_xcursor_load_named("n", 24, "ptr", ops, &f, &img) == -1);

	/* A hostile parent name from index.theme is skipped. */
	fake_add_text(&f, "/d/h/index.theme",
		"[Icon Theme]\nInherits=../t2,t2\n");
	CHECK(tp_xcursor_load_named("h", 24, "ptr", ops, &f, &img) == 0);
	CHECK(img.pixels[0] == 0x55555555u);
	tp_xcursor_image_finish(&img);
}

/* Dump a minimal valid cursor file for the headless smoke run. */
static int dump_fixture(const char *path) {
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 4, 4, 1, 1, 0x99);
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "cannot open %s\n", path);
		return 1;
	}
	size_t n = fwrite(tbuf, 1, tpos, f);
	fclose(f);
	if (n != tpos) {
		fprintf(stderr, "short write to %s\n", path);
		return 1;
	}
	printf("test_xcursor: dumped %zu bytes to %s\n", n, path);
	return 0;
}

/* ---- Fake allocator + cursor for set_named cache tests (P6 0.7.45) ---- */

struct test_pixel_buf {
	struct tp_hw_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void test_pixel_buf_destroy(struct tp_hw_buffer *tp_hw_buf) {
	struct test_pixel_buf *pb = tp_container_of(tp_hw_buf, pb, base);
	free(pb->pixels);
	free(pb);
}

static bool test_pixel_buf_begin(struct tp_hw_buffer *tp_hw_buf, uint32_t flags,
	void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct test_pixel_buf *pb = tp_container_of(tp_hw_buf, pb, base);
	*data = pb->pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = pb->stride;
	return true;
}

static void test_pixel_buf_end(struct tp_hw_buffer *tp_hw_buf) {
	(void)tp_hw_buf;
}

static const struct tp_hw_buffer_impl test_pixel_buf_impl = {
	.destroy = test_pixel_buf_destroy,
	.begin_data_ptr_access = test_pixel_buf_begin,
	.end_data_ptr_access = test_pixel_buf_end,
};

struct test_alloc {
	struct tp_hw_allocator base;
	int create_calls;
	struct test_pixel_buf *last;
};

static struct tp_hw_buffer *test_alloc_create_buffer(struct tp_hw_allocator *alloc,
	int width, int height, const struct tp_hw_drm_format *format) {
	struct test_alloc *ta = tp_container_of(alloc, ta, base);
	(void)format;
	if (width <= 0 || height <= 0)
		return NULL;
	struct test_pixel_buf *pb = calloc(1, sizeof(*pb));
	if (!pb)
		return NULL;
	pb->stride = (size_t)width * 4;
	pb->pixels = calloc((size_t)width * (size_t)height, sizeof(uint32_t));
	if (!pb->pixels) {
		free(pb);
		return NULL;
	}
	/* Real buffers can hold old contents. */
	memset(pb->pixels, 0xee, pb->stride * (size_t)height);
	tp_hw_buffer_init(&pb->base, &test_pixel_buf_impl, width, height);
	ta->last = pb;
	ta->create_calls++;
	return &pb->base;
}

static void test_alloc_destroy(struct tp_hw_allocator *alloc) {
	(void)alloc;
}

static const struct tp_hw_allocator_interface test_alloc_impl = {
	.create_buffer = test_alloc_create_buffer,
	.destroy = test_alloc_destroy,
};

static struct tp_hw_texture *test_texture_from_buffer(void *ctx,
	struct tp_hw_output *output, struct tp_hw_buffer *buffer, bool *out_owned) {
	(void)ctx;
	(void)output;
	(void)buffer;
	if (out_owned)
		*out_owned = true;
	return (struct tp_hw_texture *)0x1;
}

static void test_texture_destroy(void *ctx, struct tp_hw_texture *texture) {
	(void)ctx;
	(void)texture;
}

static bool test_add_texture(void *ctx, struct tp_egl_render_pass *pass,
	struct tp_hw_output *output, struct tp_hw_texture *texture,
	const struct tp_rect *dst_box, const struct tp_region *clip) {
	(void)ctx;
	(void)pass;
	(void)output;
	(void)texture;
	(void)dst_box;
	(void)clip;
	return true;
}

static bool test_damage_output(void *ctx, struct tp_hw_output *output,
	const struct tp_rect *box) {
	(void)ctx;
	(void)output;
	(void)box;
	return true;
}

static bool test_schedule_frame(void *ctx, struct tp_hw_output *output) {
	(void)ctx;
	(void)output;
	return true;
}

static void test_layout_closest(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, double lx, double ly,
	double *dest_lx, double *dest_ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	*dest_lx = lx;
	*dest_ly = ly;
}

static bool test_layout_contains(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, int lx, int ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
	return true;
}

static void test_layout_output_coords(void *ctx,
	struct tp_output_layout *layout, struct tp_hw_output *reference,
	double *lx, double *ly) {
	(void)ctx;
	(void)layout;
	(void)reference;
	(void)lx;
	(void)ly;
}

static void test_layout_get_box(void *ctx, struct tp_output_layout *layout,
	struct tp_hw_output *reference, struct tp_rect *dest_box) {
	(void)ctx;
	(void)layout;
	(void)reference;
	*dest_box = (struct tp_rect){.x = 0, .y = 0, .w = 1920, .h = 1080};
}

static const struct tp_cursor_ops test_cursor_ops = {
	.layout_closest_point = test_layout_closest,
	.layout_contains_point = test_layout_contains,
	.layout_output_coords = test_layout_output_coords,
	.layout_get_box = test_layout_get_box,
	.texture_from_buffer = test_texture_from_buffer,
	.texture_destroy = test_texture_destroy,
	.add_texture_to_pass = test_add_texture,
	.damage_output = test_damage_output,
	.schedule_output_frame = test_schedule_frame,
};

static void test_square_buffer(void) {
	CHECK(tp_xcursor_buffer_side(24, 24) == 64);
	CHECK(tp_xcursor_buffer_side(64, 64) == 64);
	CHECK(tp_xcursor_buffer_side(24, 65) == 128);
	CHECK(tp_xcursor_buffer_side(200, 24) == 256);
	CHECK(tp_xcursor_buffer_side(257, 24) == 0);

	tp_xcursor_cache_clear();
	struct fake f = {0};
	f.dirs[0] = "/t";
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 4, 3, 1, 1, 0x11);
	fake_add_built(&f, "/t/t1/cursors/ptr");
	struct tp_xcursor_ops ops_storage;
	struct tp_xcursor_ops *ops = fake_ops_ptr(&f, &ops_storage);
	struct test_alloc ta = {0};
	tp_hw_allocator_init(&ta.base, &test_alloc_impl, TP_HW_BUFFER_CAP_DATA_PTR);
	struct tp_cursor *cur = tp_cursor_create_with_ops(&test_cursor_ops, NULL);
	CHECK(cur != NULL);
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"ptr", 1.0f, ops, &f) == 0);
	CHECK(ta.last != NULL);
	CHECK(ta.last->base.width == 64 && ta.last->base.height == 64);
	int wrong = 0;
	for (int y = 0; y < 64; y++) {
		for (int x = 0; x < 64; x++) {
			uint32_t want = x < 4 && y < 3 ? 0x11111111u : 0;
			wrong += ta.last->pixels[y * 64 + x] != want;
		}
	}
	CHECK(wrong == 0);
	tp_cursor_destroy(cur);
	tp_xcursor_cache_clear();
}

static void test_named_buffer_cache(void) {
	tp_xcursor_cache_clear();

	struct fake f = {0};
	f.dirs[0] = "/t";
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 4, 4, 1, 1, 0x11);
	fake_add_built(&f, "/t/t1/cursors/ptr");
	t_plan_reset();
	t_plan(0xfffd0002u, 24);
	t_begin_planned();
	t_seal(0);
	t_image(24, 4, 4, 2, 2, 0x22);
	fake_add_built(&f, "/t/t1/cursors/hand");

	struct tp_xcursor_ops ops_storage;
	struct tp_xcursor_ops *ops = fake_ops_ptr(&f, &ops_storage);

	struct test_alloc ta;
	memset(&ta, 0, sizeof(ta));
	tp_hw_allocator_init(&ta.base, &test_alloc_impl, TP_HW_BUFFER_CAP_DATA_PTR);

	struct tp_cursor *cur = tp_cursor_create_with_ops(&test_cursor_ops, NULL);
	CHECK(cur != NULL);

	/* First set: theme load + buffer create. */
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"ptr", 1.0f, ops, &f) == 0);
	CHECK(f.load_calls == 1);
	CHECK(ta.create_calls == 1);

	/* Same name+scale: cache hit — no load, no create. */
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"ptr", 1.0f, ops, &f) == 0);
	CHECK(f.load_calls == 1);
	CHECK(ta.create_calls == 1);

	/* Different name: miss — load + create again. */
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"hand", 1.0f, ops, &f) == 0);
	CHECK(f.load_calls == 2);
	CHECK(ta.create_calls == 2);

	/* Scale change: miss. */
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"ptr", 2.0f, ops, &f) == 0);
	CHECK(f.load_calls == 3);
	CHECK(ta.create_calls == 3);

	/* Prior ptr@1.0 still cached. */
	CHECK(tp_xcursor_set_named_with_scale_ops(&ta.base, cur, "t1", 24,
			"ptr", 1.0f, ops, &f) == 0);
	CHECK(f.load_calls == 3);
	CHECK(ta.create_calls == 3);

	tp_cursor_destroy(cur);
	tp_xcursor_cache_clear();
	tp_hw_allocator_destroy(&ta.base);
}

static void test_scale_helpers(void) {
	/* Clamp keeps usable output scales, resets the rest to 1. */
	CHECK(tp_xcursor_clamp_scale(1.0f) == 1.0f);
	CHECK(tp_xcursor_clamp_scale(2.0f) == 2.0f);
	CHECK(tp_xcursor_clamp_scale(1.5f) == 1.5f);
	CHECK(tp_xcursor_clamp_scale(8.0f) == 8.0f);
	CHECK(tp_xcursor_clamp_scale(0.0f) == 1.0f);
	CHECK(tp_xcursor_clamp_scale(-2.0f) == 1.0f);
	CHECK(tp_xcursor_clamp_scale(0.4f) == 1.0f);
	CHECK(tp_xcursor_clamp_scale(9.0f) == 1.0f);
	CHECK(tp_xcursor_clamp_scale(NAN) == 1.0f);

	/* Scaled load size rounds the nominal size up by the scale. */
	CHECK(tp_xcursor_scaled_size(24, 1.0f) == 24);
	CHECK(tp_xcursor_scaled_size(24, 2.0f) == 48);
	CHECK(tp_xcursor_scaled_size(24, 1.5f) == 36);
	CHECK(tp_xcursor_scaled_size(24, 2.5f) == 60);
	CHECK(tp_xcursor_scaled_size(24, 1.25f) == 30);
	/* Size 0 means the 24 default, scaled like an explicit 24. */
	CHECK(tp_xcursor_scaled_size(0, 2.0f) == 48);
	/* Bogus scales fall back to the unscaled size. */
	CHECK(tp_xcursor_scaled_size(24, 0.0f) == 24);
	CHECK(tp_xcursor_scaled_size(24, 100.0f) == 24);

	/* Logical hotspot is the pixel hotspot divided back down. */
	CHECK(tp_xcursor_hotspot_logical(4, 1.0f) == 4);
	CHECK(tp_xcursor_hotspot_logical(8, 2.0f) == 4);
	CHECK(tp_xcursor_hotspot_logical(5, 2.0f) == 3);
	CHECK(tp_xcursor_hotspot_logical(7, 1.5f) == 5);
	CHECK(tp_xcursor_hotspot_logical(10, 0.0f) == 10);
	CHECK(tp_xcursor_hotspot_logical(0, 2.0f) == 0);
}

int main(int argc, char **argv) {
	if (argc == 3 && strcmp(argv[1], "--dump") == 0)
		return dump_fixture(argv[2]);
	if (argc != 1) {
		fprintf(stderr, "usage: test_xcursor [--dump FILE]\n");
		return 1;
	}
	test_scale_helpers();
	test_env_validation();
	test_parse_single();
	test_parse_size_selection();
	test_parse_animation_first_frame();
	test_parse_hotspot_clamp();
	test_parse_rejects();
	test_lookup_theme();
	test_lookup_env_theme();
	test_lookup_inherits();
	test_square_buffer();
	test_named_buffer_cache();
	CHECK_DONE("test_xcursor");
}
