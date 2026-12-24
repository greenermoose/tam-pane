/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal state for the direct Mesa EGL/GLES2 renderer (P6 0.7.51).
 *
 * Structure mirrors wlroots' render/{egl.c,gles2/} split in our own
 * modules (see arch/renderer.md and UPSTREAM.md). One global EGL
 * current-context discipline: begin-pass makes ours current and saves
 * the previous context; submit restores it. Visuals enter/leave does
 * the same around its own draws while no pass is open.
 */
#ifndef TAM_PANE_EGL_INTERNAL_H
#define TAM_PANE_EGL_INTERNAL_H

/* Empty WLR_PRIVATE (as wlroots builds itself) gives direct
 * access to impl/addons fields with identical layout. */
#ifndef WLR_PRIVATE
#define WLR_PRIVATE
#endif

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#ifndef GL_PACK_ROW_LENGTH_NV
#define GL_PACK_ROW_LENGTH_NV 0x0D02
#endif
#include <stdbool.h>
#include <stdint.h>
#include "tam-pane/platform/native.h"

struct gbm_device;
struct tp_egl_buffer;
struct tp_egl_renderer;
struct tp_egl_texture;
struct tp_gl_format;

/* Saved EGL current state, restored after our draws. */
struct tp_saved_ctx {
	EGLDisplay display;
	EGLContext context;
	EGLSurface draw_surface;
	EGLSurface read_surface;
};

/* EGL display/context plus the entry points we load. */
struct tp_egl {
	EGLDisplay display;
	EGLContext context;
	EGLDeviceEXT device;
	struct gbm_device *gbm_device;
	int gbm_fd; /* owned render-node fd behind gbm_device, or -1 */

	bool ext_image_dma_buf_import;
	bool ext_image_dma_buf_import_modifiers;
	bool ext_device_drm;
	bool ext_device_drm_render_node;
	bool ext_display_reference;
	bool has_modifiers;
	bool fence_checked;
	PFNEGLCREATESYNCKHRPROC create_sync;
	PFNEGLDESTROYSYNCKHRPROC destroy_sync;
	PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_fence;

	PFNEGLGETPLATFORMDISPLAYEXTPROC eglGetPlatformDisplayEXT;
	PFNEGLCREATEIMAGEKHRPROC eglCreateImageKHR;
	PFNEGLDESTROYIMAGEKHRPROC eglDestroyImageKHR;
	PFNEGLQUERYDMABUFFORMATSEXTPROC eglQueryDmaBufFormatsEXT;
	PFNEGLQUERYDMABUFMODIFIERSEXTPROC eglQueryDmaBufModifiersEXT;
	PFNEGLQUERYDEVICESTRINGEXTPROC eglQueryDeviceStringEXT;
	PFNEGLQUERYDEVICESEXTPROC eglQueryDevicesEXT;
	PFNEGLQUERYDISPLAYATTRIBEXTPROC eglQueryDisplayAttribEXT;

	struct tp_hw_drm_format_set dmabuf_texture_formats;
	struct tp_hw_drm_format_set dmabuf_render_formats;
};

/* All /dev/dri node paths of one DRM device via sysfs (see
 * egl_platform.c). Exposed for tests. */
int tp_dri_sibling_paths(const char *sysfs_drm_root, const char *node,
	char ***out_paths);

struct tp_egl_render_pass;
bool tp_egl_capture_submit(struct tp_egl_render_pass *, int *fence_fd);

struct tp_egl *tp_egl_create_with_drm_fd(int drm_fd);
void tp_egl_destroy(struct tp_egl *egl);
bool tp_egl_make_current(struct tp_egl *egl, struct tp_saved_ctx *save);
bool tp_egl_restore_context(const struct tp_saved_ctx *save);
bool tp_egl_unset_current(struct tp_egl *egl);
EGLImageKHR tp_egl_create_image_from_dmabuf(struct tp_egl *egl,
	struct tp_hw_dmabuf_attributes *attribs, bool *external_only);
bool tp_egl_destroy_image(struct tp_egl *egl, EGLImageKHR image);
int tp_egl_dup_drm_fd(struct tp_egl *egl);

/* One cached GL object set per wlr_buffer alive on this renderer.
 * DMABUF buffers own an EGLImage plus RBO/FBO/texture; data-pointer
 * (SHM) buffers own a texture/FBO pair rendered into and read back
 * on pass submit. Released by addon destroy or renderer teardown. */
struct tp_egl_buffer {
	struct tp_hw_buffer *buffer;
	struct tp_egl_renderer *renderer;
	struct tp_list link; /* tp_egl_renderer.buffers */
	struct tp_hw_addon addon;
	bool external_only;
	bool is_data_ptr;
	uint32_t data_ptr_format;
	size_t data_ptr_stride;
	EGLImageKHR image;
	GLuint rbo;
	GLuint fbo;
	GLuint tex;
	/* Ordinary-memory twin of a DMABUF render target of a software renderer.
	 * Passes draw here and submit copies the drawn rectangles out. */
	GLuint shadow_fbo;
	GLuint shadow_tex;
	bool shadow_refused; /* cannot be mapped: always draw directly */
	/* The buffer itself, mapped once through its DMA-BUF fd. Do not map it
	 * through GBM for each copy: showing a buffer closes the GEM handle GBM
	 * maps by, so every copy after the first showing would fail. */
	unsigned char *shadow_map;
	size_t shadow_map_size;
	const struct tp_gl_format *shadow_format;
	size_t shadow_stride;
	int shadow_fd; /* borrowed from the buffer, for DMA_BUF_IOCTL_SYNC */
	struct tp_egl_texture *cached_texture;
};

struct tp_egl_buffer *tp_buffer_get_or_create(
	struct tp_egl_renderer *renderer, struct tp_hw_buffer *buffer);
GLuint tp_buffer_get_fbo(struct tp_egl_buffer *buffer);
/* FBO to draw into: the shadow when this renderer uses them, else
 * tp_buffer_get_fbo. Whoever draws into a shadow must copy it out with
 * tp_buffer_copy_shadow. Reads keep using tp_buffer_get_fbo, which always
 * names the buffer itself. */
GLuint tp_buffer_get_target_fbo(struct tp_egl_buffer *buffer);
struct tp_region;
/* Copy drawn (NULL: everything) from the shadow to the buffer. True without
 * work when the buffer has no shadow. Our EGL context must be current. */
bool tp_buffer_copy_shadow(struct tp_egl_buffer *buffer,
	const struct tp_region *drawn);
void tp_buffer_destroy(struct tp_egl_buffer *buffer);

/* Texture wrapper. DMABUF wrappers borrow the buffer's GL texture and
 * hold one buffer lock per returned reference; data-pointer wrappers
 * own their GL texture (a copy). refcount counts outstanding
 * from_buffer returns: cached hits bump it, wlr_texture_destroy
 * drops it, and GL resources go away only at zero.
 *
 * Ownership contract (0.7.52 audit): unlike wlroots, one wrapper
 * object is shared by every from_buffer caller for a buffer, so
 * holders must destroy exactly once per acquire and must never
 * dereference the wrapper after its renderer is destroyed (a GPU
 * reset frees wrappers in teardown; holders compare a renderer
 * pointer they stored themselves, as cursor.c now does). The
 * refcount is a plain int: compositing is single-main-thread and
 * EGL current is thread-local, so no atomic is needed today. */
struct tp_egl_texture {
	struct tp_hw_texture tp_hw_texture;
	struct tp_egl_renderer *renderer;
	struct tp_list link; /* tp_egl_renderer.textures */
	GLenum target;
	GLuint tex;
	GLuint fbo;
	GLenum last_filter;
	bool has_alpha;
	uint32_t drm_format; /* INVALID for immutable DMABUF imports */
	struct tp_egl_buffer *buffer; /* NULL once the buffer died */
	bool dmabuf_borrowed; /* GL texture owned by the buffer cache */
	int refcount;
};

struct tp_egl_texture *tp_get_texture(struct tp_hw_texture *texture);
bool tp_texture_is_ours(struct tp_hw_texture *texture);
void tp_texture_free_gl(struct tp_egl_texture *texture);
struct tp_hw_texture *tp_texture_from_buffer_impl(
	struct tp_hw_renderer *renderer, struct tp_hw_buffer *buffer);

struct tp_egl_tex_shader {
	GLuint program;
	GLint proj;
	GLint tex_proj;
	GLint tex;
	GLint alpha;
	GLint pos_attrib;
};

struct tp_egl_renderer {
	struct tp_hw_renderer tp_hw_renderer;
	struct tp_egl *egl;
	int drm_fd; /* owned dup, or -1 */
	bool use_shadow; /* software renderer, unless TAM_PANE_SHADOW=0 */
	bool verify_shadow; /* read every copy back and count wrong pixels */
	const char *exts_str;
	struct {
		bool oes_egl_image_external;
		bool oes_egl_image;
		bool ext_texture_type_2_10_10_10_rev;
		bool oes_texture_half_float_linear;
		bool ext_texture_norm16;
		bool nv_pack_subimage;
	} exts;
	GLuint unit_quad_vbo;
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC glEGLImageTargetTexture2DOES;
	PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC
		glEGLImageTargetRenderbufferStorageOES;
	PFNGLGETGRAPHICSRESETSTATUSKHRPROC glGetGraphicsResetStatusKHR;
	struct {
		struct {
			GLuint program;
			GLint proj;
			GLint color;
			GLint pos_attrib;
		} quad;
		struct tp_egl_tex_shader tex_rgba;
		struct tp_egl_tex_shader tex_rgbx;
		struct tp_egl_tex_shader tex_ext;
	} shaders;
	struct tp_hw_drm_format_set shm_texture_formats;
	struct tp_list buffers; /* tp_egl_buffer.link */
	struct tp_list textures; /* tp_egl_texture.link */
};

struct tp_egl_renderer *tp_get_renderer(struct tp_hw_renderer *renderer);
const struct tp_hw_renderer_impl *tp_renderer_impl(void);
const struct tp_hw_texture_impl *tp_texture_impl(void);

/* Render pass entry (src/backend/egl_pass.c). */
struct tp_hw_render_pass *tp_egl_begin_legacy_pass(
	struct tp_hw_renderer *renderer, struct tp_hw_buffer *buffer,
	const struct tp_hw_buffer_pass_options *options);
bool tp_buffer_readback_current(struct tp_egl_buffer *tb);

/* ---- Pixel formats (src/backend/egl_format.c) ---- */

struct tp_gl_format {
	uint32_t drm_format;
	GLint gl_internalformat; /* 0: same as gl_format */
	GLint gl_format;
	GLint gl_type;
	int bpp;
	bool has_alpha;
};

const struct tp_gl_format *tp_format_from_drm(uint32_t drm_format);
const struct tp_gl_format *tp_format_from_gl(GLint gl_format, GLint gl_type,
	bool has_alpha);
bool tp_format_supported(struct tp_egl_renderer *renderer,
	const struct tp_gl_format *format);
void tp_fill_shm_formats(struct tp_egl_renderer *renderer,
	struct tp_hw_drm_format_set *out);
bool tp_format_check_stride(const struct tp_gl_format *format, size_t stride,
	uint32_t width);

#endif
