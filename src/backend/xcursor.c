/* SPDX-License-Identifier: GPL-3.0-or-later */
/* tam-pane's own Xcursor theme loader (P6 0.7.12; sole cursor image
 * path since the wlr_xcursor_manager retirement).
 *
 * Parses Xcursor image files with libc only and uploads the pixels
 * through the compositor allocator into tp_cursor (P6 0.7.16).
 */
#include "tam-pane/cursor.h"
#include "tam-pane/xcursor.h"
#include <drm/drm_fourcc.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include "tam-pane/platform/native.h"

/* Xcursor file format (Xcursor(3)): little-endian CARD32 fields. */
#define TP_XCUR_MAGIC 0x72756358u /* "Xcur" */
#define TP_XCUR_FILE_HEADER_LEN 16u
#define TP_XCUR_TOC_ENTRY_LEN 12u
#define TP_XCUR_IMAGE_TYPE 0xfffd0002u
#define TP_XCUR_IMAGE_HEADER_LEN 36u

/* Bounds: cursor files are small; anything bigger is corrupt or hostile. */
#define TP_XCUR_FILE_MAX (16u * 1024u * 1024u)
#define TP_XCUR_DIM_MAX 256u
#define TP_XCUR_TOC_MAX 256u
#define TP_XCUR_NAME_MAX 128u

static uint32_t read_u32le(const uint8_t *p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void tp_xcursor_image_finish(struct tp_xcursor_image *img) {
	if (!img)
		return;
	free(img->pixels);
	*img = (struct tp_xcursor_image){0};
}

bool tp_xcursor_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_XCURSOR");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_XCURSOR=wlr was retired in P6 0.7.12; "
			"tam-pane loads Xcursor themes directly");
		return false;
	}
	tam_log_error("unknown TAM_PANE_XCURSOR='%s' (expected 'tam')",
		choice);
	return false;
}

/* Best-size match: smallest nominal size >= want, else the largest. */
static bool better_subtype(uint32_t cand, uint32_t best, uint32_t want,
	bool have_best) {
	if (!have_best)
		return true;
	bool cand_ge = cand >= want;
	bool best_ge = best >= want;
	if (cand_ge != best_ge)
		return cand_ge;
	if (cand_ge)
		return cand < best;
	return cand > best;
}

int tp_xcursor_parse(const uint8_t *data, size_t len, uint32_t want_size,
	struct tp_xcursor_image *out) {
	if (!data || len == 0 || !out)
		return -1;
	*out = (struct tp_xcursor_image){0};
	if (want_size == 0)
		want_size = 24;
	if (len < TP_XCUR_FILE_HEADER_LEN)
		return -1;
	if (read_u32le(data) != TP_XCUR_MAGIC)
		return -1;
	if (read_u32le(data + 4) < TP_XCUR_FILE_HEADER_LEN)
		return -1;
	uint32_t ntoc = read_u32le(data + 12);
	if (ntoc == 0 || ntoc > TP_XCUR_TOC_MAX)
		return -1;
	if (TP_XCUR_TOC_MAX > (SIZE_MAX - TP_XCUR_FILE_HEADER_LEN) /
			TP_XCUR_TOC_ENTRY_LEN)
		return -1;
	if ((size_t)ntoc * TP_XCUR_TOC_ENTRY_LEN >
		len - TP_XCUR_FILE_HEADER_LEN)
		return -1;

	bool have_best = false;
	uint32_t best_subtype = 0;
	uint32_t best_w = 0, best_h = 0, best_xhot = 0, best_yhot = 0;
	uint32_t best_delay = 0, best_off = 0;

	for (uint32_t i = 0; i < ntoc; i++) {
		const uint8_t *toc = data + TP_XCUR_FILE_HEADER_LEN +
			(size_t)i * TP_XCUR_TOC_ENTRY_LEN;
		uint32_t type = read_u32le(toc);
		uint32_t subtype = read_u32le(toc + 4);
		uint32_t pos = read_u32le(toc + 8);
		if (type != TP_XCUR_IMAGE_TYPE)
			continue; /* comment or unknown chunk: skip */
		if (pos < TP_XCUR_FILE_HEADER_LEN || pos > len)
			continue;
		if (len - pos < TP_XCUR_IMAGE_HEADER_LEN)
			continue;
		const uint8_t *ch = data + pos;
		if (read_u32le(ch) != TP_XCUR_IMAGE_HEADER_LEN)
			continue;
		if (read_u32le(ch + 4) != TP_XCUR_IMAGE_TYPE)
			continue;
		uint32_t w = read_u32le(ch + 16);
		uint32_t h = read_u32le(ch + 20);
		if (w == 0 || h == 0 || w > TP_XCUR_DIM_MAX ||
			h > TP_XCUR_DIM_MAX)
			continue;
		if ((uint64_t)w * h > (uint64_t)TP_XCUR_DIM_MAX *
				TP_XCUR_DIM_MAX)
			continue;
		if (len - pos - TP_XCUR_IMAGE_HEADER_LEN <
			(size_t)w * h * 4)
			continue;
		/* First frame wins for repeated subtypes (animations). */
		if (have_best && subtype == best_subtype)
			continue;
		if (!better_subtype(subtype, best_subtype, want_size,
				have_best))
			continue;
		have_best = true;
		best_subtype = subtype;
		best_w = w;
		best_h = h;
		best_xhot = read_u32le(ch + 24);
		best_yhot = read_u32le(ch + 28);
		best_delay = read_u32le(ch + 32);
		best_off = pos + TP_XCUR_IMAGE_HEADER_LEN;
	}

	if (!have_best)
		return -1;
	if (best_xhot > best_w)
		best_xhot = best_w;
	if (best_yhot > best_h)
		best_yhot = best_h;
	size_t px = (size_t)best_w * best_h * 4;
	uint32_t *pixels = malloc(px);
	if (!pixels)
		return -1;
	memcpy(pixels, data + best_off, px);
	*out = (struct tp_xcursor_image){
		.width = best_w,
		.height = best_h,
		.xhot = best_xhot,
		.yhot = best_yhot,
		.delay = best_delay,
		.pixels = pixels,
	};
	return 0;
}

/* ---- Theme lookup ---- */

static bool name_ok(const char *s) {
	if (!s || !*s || strlen(s) > TP_XCUR_NAME_MAX)
		return false;
	if (strchr(s, '/') || strstr(s, ".."))
		return false;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (c < 0x20 || c > 0x7e)
			return false;
	}
	return true;
}

static const char *op_getenv(const struct tp_xcursor_ops *ops, void *ctx,
	const char *name) {
	if (ops && ops->getenv)
		return ops->getenv(ctx, name);
	return getenv(name);
}

/* Production whole-file read with a hard size cap. */
static uint8_t *prod_load_file(void *ctx, const char *path, size_t *out_len) {
	(void)ctx;
	if (out_len)
		*out_len = 0;
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return NULL;
	}
	long n = ftell(f);
	if (n <= 0 || (uint64_t)n > TP_XCUR_FILE_MAX) {
		fclose(f);
		return NULL;
	}
	if (fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return NULL;
	}
	uint8_t *buf = malloc((size_t)n);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	size_t got = fread(buf, 1, (size_t)n, f);
	fclose(f);
	if (got != (size_t)n) {
		free(buf);
		return NULL;
	}
	if (out_len)
		*out_len = (size_t)n;
	return buf;
}

static uint8_t *op_load_file(const struct tp_xcursor_ops *ops, void *ctx,
	const char *path, size_t *out_len) {
	if (out_len)
		*out_len = 0;
	if (ops && ops->load_file)
		return ops->load_file(ctx, path, out_len);
	return prod_load_file(ctx, path, out_len);
}

static void op_free_file(const struct tp_xcursor_ops *ops, void *ctx,
	uint8_t *data) {
	if (ops && ops->free_file) {
		ops->free_file(ctx, data);
		return;
	}
	free(data);
}

/* Try one theme name across every search dir. */
static int load_from_theme(const char *theme, const char *name,
	uint32_t want_size, const struct tp_xcursor_ops *ops, void *ctx,
	const char *const *dirs, size_t ndirs,
	struct tp_xcursor_image *out) {
	char path[4096];
	for (size_t i = 0; i < ndirs; i++) {
		if (!dirs[i] || !*dirs[i])
			continue;
		int n = snprintf(path, sizeof(path), "%s/%s/cursors/%s",
			dirs[i], theme, name);
		if (n <= 0 || (size_t)n >= sizeof(path))
			continue;
		size_t len = 0;
		uint8_t *data = op_load_file(ops, ctx, path, &len);
		if (!data)
			continue;
		int rc = tp_xcursor_parse(data, len, want_size, out);
		op_free_file(ops, ctx, data);
		if (rc == 0)
			return 0;
	}
	return -1;
}

/* Inherits chains (`index.theme` `[Icon Theme]` `Inherits=`): the stock
 * `default` theme carries no cursor files and delegates to Adwaita, so
 * a loader without inheritance finds nothing on a stock desktop. */

#define TP_XCUR_INHERIT_MAX 8
#define TP_XCUR_THEME_FILE_MAX 4096

/* Parse the Inherits value out of index.theme bytes. Writes comma- or
 * colon-separated parent names into parents[][129], returns the count. */
static size_t parse_inherits(const char *text, size_t len,
	char parents[TP_XCUR_INHERIT_MAX][TP_XCUR_NAME_MAX + 1]) {
	size_t n = 0;
	if (!text || len == 0)
		return 0;
	/* Find the [Icon Theme] section. */
	size_t sec = len;
	const char icon_theme[] = "[Icon Theme]";
	for (size_t i = 0; i + sizeof(icon_theme) - 1 <= len; i++) {
		if (memcmp(text + i, icon_theme, sizeof(icon_theme) - 1) == 0) {
			sec = i;
			break;
		}
	}
	if (sec == len)
		return 0;
	/* Skip the [Icon Theme] header line itself. */
	size_t i = sec;
	while (i < len && text[i] != '\n')
		i++;
	if (i < len)
		i++;
	for (; i < len && n < TP_XCUR_INHERIT_MAX;) {
		size_t eol = i;
		while (eol < len && text[eol] != '\n')
			eol++;
		size_t llen = eol - i;
		while (llen > 0 && (text[i + llen - 1] == '\r' ||
				text[i + llen - 1] == ' ' ||
				text[i + llen - 1] == '\t'))
			llen--;
		size_t k = i;
		while (k < i + llen && (text[k] == ' ' || text[k] == '\t'))
			k++;
		if (k < i + llen && text[k] == '[')
			break; /* next section */
		const char key[] = "Inherits";
		if (llen >= sizeof(key) - 1 + 1 &&
			memcmp(text + k, key, sizeof(key) - 1) == 0) {
			k += sizeof(key) - 1;
			while (k < i + llen && (text[k] == ' ' ||
					text[k] == '\t'))
				k++;
			if (k < i + llen && text[k] == '=') {
				k++;
				while (k < i + llen) {
					while (k < i + llen &&
						(text[k] == ' ' ||
							text[k] == '\t' ||
							text[k] == ',' ||
							text[k] == ':' ||
							text[k] == ';'))
						k++;
					size_t start = k;
					while (k < i + llen &&
						text[k] != ',' &&
						text[k] != ':' &&
						text[k] != ';' &&
						text[k] != ' ' &&
						text[k] != '\t')
						k++;
					if (k > start &&
						k - start <= TP_XCUR_NAME_MAX &&
						n < TP_XCUR_INHERIT_MAX) {
						memcpy(parents[n], text + start,
							k - start);
						parents[n][k - start] = '\0';
						n++;
					}
				}
				return n;
			}
		}
		i = eol + 1;
	}
	return n;
}

/* Load the first index.theme found for theme across the search dirs. */
static size_t load_inherits(const char *theme,
	const struct tp_xcursor_ops *ops, void *ctx,
	const char *const *dirs, size_t ndirs,
	char parents[TP_XCUR_INHERIT_MAX][TP_XCUR_NAME_MAX + 1]) {
	char path[4096];
	for (size_t i = 0; i < ndirs; i++) {
		if (!dirs[i] || !*dirs[i])
			continue;
		int n = snprintf(path, sizeof(path), "%s/%s/index.theme",
			dirs[i], theme);
		if (n <= 0 || (size_t)n >= sizeof(path))
			continue;
		size_t len = 0;
		uint8_t *data = op_load_file(ops, ctx, path, &len);
		if (!data)
			continue;
		size_t capped = len > TP_XCUR_THEME_FILE_MAX ?
			TP_XCUR_THEME_FILE_MAX : len;
		size_t got = parse_inherits((const char *)data, capped,
			parents);
		op_free_file(ops, ctx, data);
		if (got > 0)
			return got;
		/* A theme dir without Inherits contributes no parents;
		 * keep looking in later dirs for one that does. */
	}
	return 0;
}

/* Theme lookup with index.theme inheritance (cycle-safe, depth-capped). */
static int load_chained(const char *theme, const char *name,
	uint32_t want_size, const struct tp_xcursor_ops *ops, void *ctx,
	const char *const *dirs, size_t ndirs,
	char visited[TP_XCUR_INHERIT_MAX + 1][TP_XCUR_NAME_MAX + 1],
	size_t nvisited, struct tp_xcursor_image *out) {
	if (!theme || nvisited > TP_XCUR_INHERIT_MAX)
		return -1;
	for (size_t i = 0; i < nvisited; i++) {
		if (strcmp(visited[i], theme) == 0)
			return -1;
	}
	if (load_from_theme(theme, name, want_size, ops, ctx, dirs, ndirs,
			out) == 0)
		return 0;
	if (nvisited >= TP_XCUR_INHERIT_MAX + 1)
		return -1;
	snprintf(visited[nvisited], sizeof(visited[nvisited]), "%s", theme);
	nvisited++;
	char parents[TP_XCUR_INHERIT_MAX][TP_XCUR_NAME_MAX + 1];
	size_t nparents = load_inherits(theme, ops, ctx, dirs, ndirs,
		parents);
	for (size_t i = 0; i < nparents; i++) {
		if (!name_ok(parents[i]))
			continue;
		if (load_chained(parents[i], name, want_size, ops, ctx,
				dirs, ndirs, visited, nvisited, out) == 0)
			return 0;
	}
	return -1;
}

int tp_xcursor_load_named(const char *theme, uint32_t size, const char *name,
	const struct tp_xcursor_ops *ops, void *ops_ctx,
	struct tp_xcursor_image *out) {
	if (!out)
		return -1;
	*out = (struct tp_xcursor_image){0};
	if (!name_ok(name))
		return -1;
	if (!name_ok(theme))
		theme = NULL;
	if (!theme || !*theme)
		theme = op_getenv(ops, ops_ctx, "XCURSOR_THEME");
	if (!theme || !*theme)
		theme = "default";
	if (!name_ok(theme))
		theme = "default";
	if (size == 0)
		size = 24;

	char home_icons[4096];
	char xdg_icons[4096];
	const char *defaults[8];
	size_t ndefaults = 0;
	const char *const *dirs = NULL;
	size_t ndirs = 0;

	const char *xcpath = op_getenv(ops, ops_ctx, "XCURSOR_PATH");
	const char *home = op_getenv(ops, ops_ctx, "HOME");
	const char *xdg = op_getenv(ops, ops_ctx, "XDG_DATA_HOME");

	if (ops && ops->search_dirs) {
		for (dirs = ops->search_dirs; dirs[ndirs]; ndirs++)
			;
	} else if (xcpath && *xcpath) {
		/* Colon-separated dir list (libXcursor-compatible). */
		static char split[8][4096];
		size_t n = 0;
		const char *p = xcpath;
		while (*p && n < 8) {
			const char *end = strchr(p, ':');
			size_t l = end ? (size_t)(end - p) : strlen(p);
			if (l > 0 && l < sizeof(split[0])) {
				memcpy(split[n], p, l);
				split[n][l] = '\0';
				defaults[ndefaults++] = split[n];
				n++;
			}
			p = end ? end + 1 : p + l;
		}
		dirs = defaults;
		ndirs = ndefaults;
	} else {
		if (home && *home) {
			int n = snprintf(home_icons, sizeof(home_icons),
				"%s/.icons", home);
			if (n > 0 && (size_t)n < sizeof(home_icons))
				defaults[ndefaults++] = home_icons;
		}
		const char *base = (xdg && *xdg) ? xdg : NULL;
		char xdg_base[4096];
		if (!base && home && *home) {
			if (snprintf(xdg_base, sizeof(xdg_base),
					"%s/.local/share/icons", home) > 0)
				base = xdg_base;
		}
		if (base && *base) {
			size_t l = strlen(base);
			if (l < sizeof(xdg_icons)) {
				memcpy(xdg_icons, base, l + 1);
				defaults[ndefaults++] = xdg_icons;
			}
		}
		defaults[ndefaults++] = "/usr/share/icons";
		defaults[ndefaults++] = "/usr/local/share/icons";
		dirs = defaults;
		ndirs = ndefaults;
	}

	char visited[TP_XCUR_INHERIT_MAX + 1][TP_XCUR_NAME_MAX + 1];
	memset(visited, 0, sizeof(visited));
	if (load_chained(theme, name, size, ops, ops_ctx, dirs, ndirs,
			visited, 0, out) == 0)
		return 0;
	if (strcmp(theme, "default") != 0) {
		memset(visited, 0, sizeof(visited));
		return load_chained("default", name, size, ops, ops_ctx,
			dirs, ndirs, visited, 0, out);
	}
	return -1;
}

/* ---- Per-output scale (P6 0.7.13) ---- */

float tp_xcursor_clamp_scale(float scale) {
	if (!(scale >= 0.5f && scale <= 8.0f))
		return 1.0f;
	return scale;
}

uint32_t tp_xcursor_scaled_size(uint32_t size, float scale) {
	if (size == 0)
		size = 24;
	float s = tp_xcursor_clamp_scale(scale);
	double want = ceil((double)size * (double)s);
	if (want < 1.0)
		return 1;
	if (want > (double)UINT32_MAX)
		return UINT32_MAX;
	return (uint32_t)want;
}

int32_t tp_xcursor_hotspot_logical(uint32_t hot, float scale) {
	float s = tp_xcursor_clamp_scale(scale);
	long v = lroundf((float)hot / s);
	if (v < 0)
		return 0;
	if (v > INT32_MAX)
		return INT32_MAX;
	return (int32_t)v;
}

uint32_t tp_xcursor_buffer_side(uint32_t width, uint32_t height) {
	uint32_t need = width > height ? width : height;
	for (uint32_t side = 64; side <= 256; side *= 2) {
		if (need <= side)
			return side;
	}
	return 0;
}

/* ---- Named buffer cache (P6 0.7.45) ---- */

#define TP_XCUR_CACHE_MAX 8
#define TP_XCUR_THEME_MAX 64

struct tp_xcursor_cache_ent {
	bool used;
	char theme[TP_XCUR_THEME_MAX];
	char name[TP_XCUR_NAME_MAX];
	uint32_t want_size;
	float scale;
	struct tp_hw_buffer *buf;
	int32_t hx;
	int32_t hy;
};

static struct tp_xcursor_cache_ent xcursor_cache[TP_XCUR_CACHE_MAX];
static unsigned xcursor_cache_next;

static const char *theme_key(const char *theme) {
	return (theme && theme[0]) ? theme : "default";
}

static void cache_ent_clear(struct tp_xcursor_cache_ent *e) {
	if (!e)
		return;
	if (e->buf) {
		tp_hw_buffer_unlock(e->buf);
		e->buf = NULL;
	}
	*e = (struct tp_xcursor_cache_ent){0};
}

void tp_xcursor_cache_clear(void) {
	for (unsigned i = 0; i < TP_XCUR_CACHE_MAX; i++)
		cache_ent_clear(&xcursor_cache[i]);
	xcursor_cache_next = 0;
}

static struct tp_xcursor_cache_ent *cache_find(const char *theme,
	const char *name, uint32_t want_size, float scale) {
	const char *tk = theme_key(theme);
	for (unsigned i = 0; i < TP_XCUR_CACHE_MAX; i++) {
		struct tp_xcursor_cache_ent *e = &xcursor_cache[i];
		if (!e->used || !e->buf)
			continue;
		if (e->want_size != want_size || e->scale != scale)
			continue;
		if (strcmp(e->theme, tk) != 0 || strcmp(e->name, name) != 0)
			continue;
		return e;
	}
	return NULL;
}

static void cache_store(const char *theme, const char *name,
	uint32_t want_size, float scale, struct tp_hw_buffer *buf,
	int32_t hx, int32_t hy) {
	if (!buf || !name || !name[0])
		return;
	struct tp_hw_buffer *held = tp_hw_buffer_lock(buf);
	if (!held)
		return;
	struct tp_xcursor_cache_ent *e = &xcursor_cache[xcursor_cache_next];
	xcursor_cache_next = (xcursor_cache_next + 1u) % TP_XCUR_CACHE_MAX;
	cache_ent_clear(e);
	snprintf(e->theme, sizeof(e->theme), "%s", theme_key(theme));
	snprintf(e->name, sizeof(e->name), "%s", name);
	e->want_size = want_size;
	e->scale = scale;
	e->buf = held;
	e->hx = hx;
	e->hy = hy;
	e->used = true;
}

/* ---- Upload onto tp_cursor via the compositor allocator ---- */

/* Create and fill a cursor buffer; on success out_hx and out_hy are the
 * logical hotspots and out_scale is the clamped scale. Caller owns one
 * reference (drop when done); the cursor locks its own. */
static struct tp_hw_buffer *upload_image(struct tp_hw_allocator *alloc,
	const struct tp_xcursor_image *img, float scale,
	int32_t *out_hx, int32_t *out_hy, float *out_scale) {
	if (!alloc || !img || !img->pixels || img->width == 0 ||
		img->height == 0)
		return NULL;
	uint64_t linear = DRM_FORMAT_MOD_LINEAR;
	struct tp_hw_drm_format fmt = {
		.format = DRM_FORMAT_ARGB8888,
		.len = 1,
		.capacity = 1,
		.modifiers = &linear,
	};
	uint32_t side = tp_xcursor_buffer_side(img->width, img->height);
	uint32_t width = side ? side : img->width;
	uint32_t height = side ? side : img->height;
	struct tp_hw_buffer *buf = tp_hw_allocator_create_buffer(alloc,
		(int)width, (int)height, &fmt);
	if (!buf) {
		tam_log_error("tam xcursor: cannot allocate %ux%u "
			"ARGB8888 cursor buffer", width, height);
		return NULL;
	}
	void *map = NULL;
	uint32_t map_format = 0;
	size_t stride = 0;
	if (!tp_hw_buffer_begin_data_ptr_access(buf,
			TP_HW_BUFFER_DATA_PTR_ACCESS_WRITE, &map, &map_format,
			&stride) ||
		!map || map_format != DRM_FORMAT_ARGB8888) {
		tam_log_error("tam xcursor: cannot map cursor buffer "
			"(format 0x%x)", map_format);
		tp_hw_buffer_drop(buf);
		return NULL;
	}
	const uint8_t *src = (const uint8_t *)img->pixels;
	uint8_t *dst = map;
	size_t row = (size_t)img->width * 4;
	for (uint32_t y = 0; y < height; y++) {
		uint8_t *line = dst + (size_t)y * stride;
		size_t used = y < img->height ? row : 0;
		if (used > 0)
			memcpy(line, src + (size_t)y * row, used);
		memset(line + used, 0, (size_t)width * 4 - used);
	}
	tp_hw_buffer_end_data_ptr_access(buf);
	/* One buffer for all outputs at the maximum output scale; the
	 * cursor downscales it on lower-scale outputs. The hotspot is
	 * logical, so it is divided back down by the same scale. */
	float s = tp_xcursor_clamp_scale(scale);
	if (out_hx)
		*out_hx = tp_xcursor_hotspot_logical(img->xhot, s);
	if (out_hy)
		*out_hy = tp_xcursor_hotspot_logical(img->yhot, s);
	if (out_scale)
		*out_scale = s;
	return buf;
}

int tp_xcursor_set_named_with_scale_ops(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, float scale, const struct tp_xcursor_ops *ops,
	void *ops_ctx) {
	if (!alloc || !cursor)
		return -1;
	if (!name || !name[0])
		name = "default";
	float s = tp_xcursor_clamp_scale(scale);
	uint32_t want = tp_xcursor_scaled_size(size, s);
	struct tp_xcursor_cache_ent *hit = cache_find(theme, name, want, s);
	if (hit) {
		tp_cursor_set_buffer(cursor, hit->buf, hit->hx, hit->hy, hit->scale);
		tam_log_debug("tam xcursor: cache hit '%s' at scale %.2f",
			name, (double)s);
		return 0;
	}
	struct tp_xcursor_image img = {0};
	if (tp_xcursor_load_named(theme, want, name, ops, ops_ctx,
			&img) != 0) {
		tam_log_error("tam xcursor: cannot find '%s' in theme '%s' "
			"(size %u)", name, theme ? theme : "(default)", want);
		return -1;
	}
	int32_t hx = 0, hy = 0;
	float applied = s;
	struct tp_hw_buffer *buf = upload_image(alloc, &img, s, &hx, &hy,
		&applied);
	if (!buf) {
		tp_xcursor_image_finish(&img);
		return -1;
	}
	tp_cursor_set_buffer(cursor, buf, hx, hy, applied);
	cache_store(theme, name, want, applied, buf, hx, hy);
	tam_log_debug("tam xcursor: loaded '%s' %ux%u hotspot %u,%u "
		"at scale %.2f", name, img.width, img.height,
		img.xhot, img.yhot, (double)applied);
	tp_hw_buffer_drop(buf); /* cursor + cache each hold a lock */
	tp_xcursor_image_finish(&img);
	return 0;
}

int tp_xcursor_set_named_with_scale(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, float scale) {
	return tp_xcursor_set_named_with_scale_ops(alloc, cursor, theme,
		size, name, scale, NULL, NULL);
}

int tp_xcursor_set_named_with_ops(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, const struct tp_xcursor_ops *ops, void *ops_ctx) {
	return tp_xcursor_set_named_with_scale_ops(alloc, cursor, theme,
		size, name, 1.0f, ops, ops_ctx);
}

int tp_xcursor_set_named(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name) {
	return tp_xcursor_set_named_with_scale(alloc, cursor, theme, size,
		name, 1.0f);
}
