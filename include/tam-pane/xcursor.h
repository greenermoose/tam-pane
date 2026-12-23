/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_XCURSOR_H
#define TAM_PANE_XCURSOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tp_hw_allocator;
struct tp_cursor;

/* P6 0.7.12: tam-pane's own Xcursor theme loader. Parses Xcursor image
 * files with libc only (no libXcursor link), replacing the retired
 * wlr_xcursor_manager lookup; pixels are uploaded through the
 * compositor allocator into tp_cursor (P6 0.7.16). Cursor loads happen
 * on theme/config change, shape change, and output scale changes —
 * never per motion frame (P6 0.7.45: named buffer cache + pointer
 * live-image short-circuit).
 */

/* One decoded Xcursor image: width*height ARGB pixels, caller-owned. */
struct tp_xcursor_image {
	uint32_t width;
	uint32_t height;
	uint32_t xhot;
	uint32_t yhot;
	uint32_t delay;
	uint32_t *pixels;
};

void tp_xcursor_image_finish(struct tp_xcursor_image *img);

/* Injectable file/theme seams for hardware-free unit tests. A NULL ops
 * pointer selects production behavior (fopen/fread, getenv, and the
 * standard icon search path). */
struct tp_xcursor_ops {
	/* Read a whole file; returns heap bytes and sets *out_len, or NULL. */
	uint8_t *(*load_file)(void *ctx, const char *path, size_t *out_len);
	void (*free_file)(void *ctx, uint8_t *data);
	/* NULL-terminated theme root dirs, or NULL for the default path. */
	const char *const *search_dirs;
	/* Environment lookup, or NULL for getenv. */
	const char *(*getenv)(void *ctx, const char *name);
};

/* Validate TAM_PANE_XCURSOR (unset/""/"tam" -> true; "wlr" retired in
 * 0.7.12). Returns false and logs an error on retired or unknown values. */
bool tp_xcursor_env_valid(bool *out_use_tam);

/* Parse one Xcursor file in memory, selecting the image whose nominal
 * size best matches want_size. Returns 0 on success, -1 on malformed
 * input (bad magic, truncation, overflow, no usable image). */
int tp_xcursor_parse(const uint8_t *data, size_t len, uint32_t want_size,
	struct tp_xcursor_image *out);

/* Load a named cursor from a theme ("default" when theme is NULL or
 * empty), falling back to the "default" theme when the requested theme
 * lacks the name. Animation frames collapse to the first frame.
 * Returns 0 on success, -1 when nothing usable was found. */
int tp_xcursor_load_named(const char *theme, uint32_t size, const char *name,
	const struct tp_xcursor_ops *ops, void *ops_ctx,
	struct tp_xcursor_image *out);

/* Per-output cursor scale (P6 0.7.13): clamp, scaled load size, and
 * logical hotspot. Pure helpers with no file or display access, so unit
 * tests cover them without an allocator. A size of 0 means the 24
 * default, mirroring tp_xcursor_parse. */
float tp_xcursor_clamp_scale(float scale);
uint32_t tp_xcursor_scaled_size(uint32_t size, float scale);
int32_t tp_xcursor_hotspot_logical(uint32_t hot, float scale);

/* Side of the square buffer that holds a cursor image: 64, 128 or 256,
 * or 0 for a larger image, which keeps its own size. The image sits at
 * the top left and the rest is transparent. Some display hardware takes
 * no other size: a GeForce 9400M accepts exactly 64x64 and refused the
 * usual 24x24 image, so every pointer movement was drawn in software. */
uint32_t tp_xcursor_buffer_side(uint32_t width, uint32_t height);

/* Upload a named cursor theme image onto a tp_cursor at the given
 * output scale, allocating the pixel buffer from the compositor
 * allocator. The image loaded is the theme's best match for
 * size*scale, and the buffer scale plus logical hotspot follow the
 * tp_cursor_set_buffer contract (one buffer, scaled on all outputs).
 * Successful uploads are cached by theme/name/size/scale so shape
 * flips reuse the buffer without re-reading the theme (P6 0.7.45).
 * The ops variants are for tests; the plain variants use production
 * file and environment access. Returns 0 on success, -1 on failure. */
int tp_xcursor_set_named_with_scale_ops(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, float scale, const struct tp_xcursor_ops *ops,
	void *ops_ctx);
int tp_xcursor_set_named_with_scale(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, float scale);

/* Scale-1 shorthands for the with_scale variants above. */
int tp_xcursor_set_named_with_ops(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name, const struct tp_xcursor_ops *ops, void *ops_ctx);
int tp_xcursor_set_named(struct tp_hw_allocator *alloc,
	struct tp_cursor *cursor, const char *theme, uint32_t size,
	const char *name);

/* Drop every cached named cursor buffer (P6 0.7.45). Tests call this
 * between cases; production rarely needs it. */
void tp_xcursor_cache_clear(void);

#endif
