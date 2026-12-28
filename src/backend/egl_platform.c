/* SPDX-License-Identifier: GPL-3.0-or-later */
/* EGL platform/display/context setup for the direct renderer (P6 0.7.51).
 *
 * Follows wlroots render/egl.c (MIT) in structure: try the EGL device
 * platform for the backend DRM fd, fall back to GBM, and use a
 * surfaceless display when there is no DRM fd (headless tests).
 * Rewritten in tam-pane style with tam_log diagnostics. See
 * arch/renderer.md and UPSTREAM.md.
 */
#include "egl_internal.h"

#include <dirent.h>
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tam.h>
#include <unistd.h>

#include "tam-pane/platform/native.h"

static bool check_ext(const char *exts, const char *ext) {
	if (!exts) {
		return false;
	}
	size_t extlen = strlen(ext);
	const char *end = exts + strlen(exts);
	while (exts < end) {
		if (*exts == ' ') {
			exts++;
			continue;
		}
		size_t n = strcspn(exts, " ");
		if (n == extlen && strncmp(ext, exts, n) == 0) {
			return true;
		}
		exts += n;
	}
	return false;
}

static void load_proc(void *proc_ptr, const char *name) {
	/* Copy the function pointer's bytes instead of casting between
	 * function and object pointers, which ISO C forbids (the cast
	 * only warns here, but POSIX glibc sizes make memcpy exact). */
	__eglMustCastToProperFunctionPointerType fn = eglGetProcAddress(name);
	_Static_assert(sizeof(fn) == sizeof(void *),
		"function and object pointer sizes differ");
	if (fn == NULL) {
		tam_log_debug("tam egl: eglGetProcAddress(%s) missing", name);
	}
	memcpy(proc_ptr, &fn, sizeof(fn));
}

static int get_dmabuf_formats(struct tp_egl *egl, EGLint **out_formats);
static int get_dmabuf_modifiers(struct tp_egl *egl, EGLint format,
	uint64_t **out_modifiers, EGLBoolean **out_external_only);

static void init_dmabuf_formats(struct tp_egl *egl) {
	EGLint *formats = NULL;
	int formats_len = get_dmabuf_formats(egl, &formats);
	if (formats_len < 0) {
		return;
	}
	bool has_modifiers = false;
	for (int i = 0; i < formats_len; i++) {
		EGLint fmt = formats[i];
		uint64_t *modifiers = NULL;
		EGLBoolean *external_only = NULL;
		int modifiers_len = 0;
		if (egl->ext_image_dma_buf_import_modifiers) {
			modifiers_len = get_dmabuf_modifiers(egl, fmt, &modifiers,
				&external_only);
		}
		if (modifiers_len < 0) {
			continue;
		}
		has_modifiers = has_modifiers || modifiers_len > 0;
		bool all_external_only = true;
		for (int j = 0; j < modifiers_len; j++) {
			tp_hw_drm_format_set_add(&egl->dmabuf_texture_formats, fmt,
				modifiers[j]);
			if (!external_only[j]) {
				tp_hw_drm_format_set_add(&egl->dmabuf_render_formats,
					fmt, modifiers[j]);
				all_external_only = false;
			}
		}
		/* Implicit modifiers always work; renderable when any
		 * explicit modifier renders (or none are reported). */
		tp_hw_drm_format_set_add(&egl->dmabuf_texture_formats, fmt,
			DRM_FORMAT_MOD_INVALID);
		if (modifiers_len == 0 || !all_external_only) {
			tp_hw_drm_format_set_add(&egl->dmabuf_render_formats, fmt,
				DRM_FORMAT_MOD_INVALID);
		}
		if (modifiers_len == 0) {
			tp_hw_drm_format_set_add(&egl->dmabuf_texture_formats, fmt,
				DRM_FORMAT_MOD_LINEAR);
			tp_hw_drm_format_set_add(&egl->dmabuf_render_formats, fmt,
				DRM_FORMAT_MOD_LINEAR);
		}
		free(modifiers);
		free(external_only);
	}
	free(formats);
	egl->has_modifiers = has_modifiers;
}

/* Resolve an fd to its /dev/dri path (best effort, malloc'd). */
static char *fd_path(int fd) {
	char link_path[64];
	snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);
	char buf[PATH_MAX];
	ssize_t n = readlink(link_path, buf, sizeof(buf) - 1);
	if (n < 0) {
		return NULL;
	}
	buf[n] = '\0';
	return strdup(buf);
}

static const char *base_name_of(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

/* All /dev/dri node paths belonging to the same DRM device as `node`
 * (a cardN or renderDN name or path), found through sysfs:
 * <root>/<node>/device/drm/ lists every node of the device. The
 * cardN <-> renderDN numbering correspondence cannot be derived from
 * the names (render nodes start at 128), so wlroots asks libdrm;
 * sysfs gives the same answer with no extra dependency. Returns the
 * count and a malloc'd array of malloc'd "/dev/dri/<name>" strings,
 * or 0 with *out_paths NULL. Caller frees strings and array. */
int tp_dri_sibling_paths(const char *sysfs_drm_root, const char *node,
		char ***out_paths) {
	if (!out_paths) {
		return 0;
	}
	*out_paths = NULL;
	if (!sysfs_drm_root || !node) {
		return 0;
	}
	const char *base = base_name_of(node);
	char dir[PATH_MAX];
	int n = snprintf(dir, sizeof(dir), "%s/%s/device/drm",
		sysfs_drm_root, base);
	if (n < 0 || (size_t)n >= sizeof(dir)) {
		return 0;
	}
	DIR *d = opendir(dir);
	if (!d) {
		return 0;
	}
	char **paths = NULL;
	int count = 0, cap = 0;
	struct dirent *ent;
	while ((ent = readdir(d)) != NULL) {
		if (strncmp(ent->d_name, "card", 4) != 0 &&
				strncmp(ent->d_name, "renderD", 7) != 0) {
			continue;
		}
		if (count == cap) {
			cap = cap ? cap * 2 : 4;
			char **grown = realloc(paths, (size_t)cap * sizeof(*paths));
			if (!grown) {
				break;
			}
			paths = grown;
		}
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "/dev/dri/%s", ent->d_name);
		paths[count] = strdup(path);
		if (!paths[count]) {
			break;
		}
		count++;
	}
	closedir(d);
	if (count == 0) {
		free(paths);
		return 0;
	}
	*out_paths = paths;
	return count;
}

static void free_paths(char **paths, int count) {
	for (int i = 0; i < count; i++) {
		free(paths[i]);
	}
	free(paths);
}

/* /dev/dri/cardN -> sibling /dev/dri/renderDN (malloc'd), or NULL. */
static char *render_node_path(const char *primary_path) {
	char **paths = NULL;
	int count = tp_dri_sibling_paths("/sys/class/drm", primary_path, &paths);
	char *found = NULL;
	for (int i = 0; i < count && !found; i++) {
		if (strncmp(base_name_of(paths[i]), "renderD", 7) == 0) {
			found = strdup(paths[i]);
		}
	}
	free_paths(paths, count);
	return found;
}

/* Node paths for an fd's DRM device: its own /dev/dri path plus all
 * sysfs siblings. Returns count, or 0 with *out_paths NULL. */
static int fd_device_paths(int fd, char ***out_paths) {
	*out_paths = NULL;
	char *own = fd_path(fd);
	if (!own) {
		return 0;
	}
	int count = tp_dri_sibling_paths("/sys/class/drm", own, out_paths);
	char **paths = *out_paths;
	bool present = false;
	for (int i = 0; i < count; i++) {
		if (strcmp(paths[i], own) == 0) {
			present = true;
			break;
		}
	}
	if (!present) {
		char **grown = realloc(paths, (size_t)(count + 1) * sizeof(*paths));
		if (!grown) {
			free_paths(paths, count);
			*out_paths = NULL;
			free(own);
			return 0;
		}
		paths = grown;
		paths[count] = strdup(own);
		if (!paths[count]) {
			free_paths(paths, count);
			*out_paths = NULL;
			free(own);
			return 0;
		}
		count++;
	}
	*out_paths = paths;
	free(own);
	return count;
}

static bool path_list_contains(char **paths, int count, const char *name) {
	for (int i = 0; i < count; i++) {
		if (strcmp(paths[i], name) == 0) {
			return true;
		}
	}
	return false;
}

static int dup_cloexec(int fd) {
	int nfd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	if (nfd < 0 && errno == EINVAL) {
		nfd = dup(fd);
		if (nfd >= 0) {
			int flags = fcntl(nfd, F_GETFD);
			if (flags >= 0) {
				fcntl(nfd, F_SETFD, flags | FD_CLOEXEC);
			}
		}
	}
	return nfd;
}

static bool device_is_software(struct tp_egl *egl, EGLDeviceEXT device,
		const char *device_exts) {
	(void)egl;
	(void)device;
	return check_ext(device_exts, "EGL_MESA_device_software");
}

/* Find the EGL device for drm_fd, or a software device when drm_fd < 0.
 * Procs must already be loaded. */
static EGLDeviceEXT find_egl_device(struct tp_egl *egl, int drm_fd,
		bool *out_is_software) {
	*out_is_software = false;
	if (!egl->eglQueryDevicesEXT) {
		return EGL_NO_DEVICE_EXT;
	}
	EGLint nb_devices = 0;
	if (!egl->eglQueryDevicesEXT(0, NULL, &nb_devices) || nb_devices <= 0) {
		return EGL_NO_DEVICE_EXT;
	}
	EGLDeviceEXT *devices = calloc((size_t)nb_devices, sizeof(*devices));
	if (!devices) {
		return EGL_NO_DEVICE_EXT;
	}
	if (!egl->eglQueryDevicesEXT(nb_devices, devices, &nb_devices)) {
		free(devices);
		return EGL_NO_DEVICE_EXT;
	}
	/* Match against every node of the fd's device (primary and
	 * render), as wlroots does through libdrm: Mesa reports the
	 * primary path even when the backend fd is the render node. */
	char **want_paths = NULL;
	int want_count = drm_fd >= 0 ? fd_device_paths(drm_fd, &want_paths) : 0;
	bool search_software = drm_fd < 0;
	EGLDeviceEXT found = EGL_NO_DEVICE_EXT;
	for (int i = 0; i < nb_devices; i++) {
		if (!egl->eglQueryDeviceStringEXT) {
			break;
		}
		const char *exts = egl->eglQueryDeviceStringEXT(devices[i],
			EGL_EXTENSIONS);
		if (!exts) {
			continue;
		}
		bool software = device_is_software(egl, devices[i], exts);
		bool match;
		if (search_software) {
			match = software;
		} else if (want_count == 0) {
			match = false;
		} else {
			match = false;
			const char *name = NULL;
			if (check_ext(exts, "EGL_EXT_device_drm")) {
				name = egl->eglQueryDeviceStringEXT(devices[i],
					EGL_DRM_DEVICE_FILE_EXT);
				match = name != NULL &&
					path_list_contains(want_paths, want_count, name);
			}
			if (!match &&
					check_ext(exts, "EGL_EXT_device_drm_render_node")) {
				name = egl->eglQueryDeviceStringEXT(devices[i],
					EGL_DRM_RENDER_NODE_FILE_EXT);
				match = name != NULL &&
					path_list_contains(want_paths, want_count, name);
			}
		}
		if (match) {
			found = devices[i];
			*out_is_software = software;
			break;
		}
	}
	free_paths(want_paths, want_count);
	free(devices);
	return found;
}

/* EGL hands every caller in the process the same display for the same
 * device, and eglTerminate ends it for all of them. After a graphics reset
 * the new renderer opens the display before the old one lets go of it, so
 * count the users and terminate after the last (B62). */
struct display_users {
	EGLDisplay display;
	unsigned count;
	struct display_users *next;
};
static struct display_users *open_displays;

static bool egl_open_display(struct tp_egl *egl, EGLDisplay display,
		EGLint *major, EGLint *minor) {
	if (eglInitialize(display, major, minor) == EGL_FALSE) {
		tam_log_error("tam egl: eglInitialize failed");
		return false;
	}
	struct display_users *users = open_displays;
	while (users && users->display != display) {
		users = users->next;
	}
	if (!users) {
		users = calloc(1, sizeof(*users));
		if (!users) {
			eglTerminate(display);
			return false;
		}
		users->display = display;
		users->next = open_displays;
		open_displays = users;
	}
	users->count++;
	egl->display = display;
	return true;
}

/* Does nothing when egl has no open display. */
static void egl_close_display(struct tp_egl *egl) {
	struct display_users **link = &open_displays;
	while (*link && (*link)->display != egl->display) {
		link = &(*link)->next;
	}
	struct display_users *users = *link;
	if (users && --users->count == 0) {
		*link = users->next;
		free(users);
		eglTerminate(egl->display);
	}
	egl->display = EGL_NO_DISPLAY;
}

static bool egl_init_display(struct tp_egl *egl, EGLDisplay display,
		bool allow_software) {
	EGLint major = 0, minor = 0;
	if (!egl_open_display(egl, display, &major, &minor)) {
		return false;
	}
	const char *display_exts = eglQueryString(display, EGL_EXTENSIONS);
	if (!display_exts) {
		tam_log_error("tam egl: failed to query display extensions");
		return false;
	}
	if (check_ext(display_exts, "EGL_KHR_image_base")) {
		load_proc(&egl->eglCreateImageKHR, "eglCreateImageKHR");
		load_proc(&egl->eglDestroyImageKHR, "eglDestroyImageKHR");
	}
	egl->ext_image_dma_buf_import =
		check_ext(display_exts, "EGL_EXT_image_dma_buf_import");
	if (check_ext(display_exts, "EGL_EXT_image_dma_buf_import_modifiers")) {
		egl->ext_image_dma_buf_import_modifiers = true;
		load_proc(&egl->eglQueryDmaBufFormatsEXT,
			"eglQueryDmaBufFormatsEXT");
		load_proc(&egl->eglQueryDmaBufModifiersEXT,
			"eglQueryDmaBufModifiersEXT");
	}
	/* Device query: learn the device and refuse software rendering
	 * on a real DRM fd (the caller may still fall back to GBM).
	 * As in wlroots, a failed query fails display init: silently
	 * continuing would let the software check below be bypassed. */
	const char *client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
	bool device_query = check_ext(client_exts, "EGL_EXT_device_base") ||
		check_ext(client_exts, "EGL_EXT_device_query");
	if (device_query) {
		if (!egl->eglQueryDisplayAttribEXT ||
				!egl->eglQueryDeviceStringEXT) {
			tam_log_error("tam egl: device query procs missing");
			return false;
		}
		EGLAttrib device_attrib = 0;
		if (!egl->eglQueryDisplayAttribEXT(display, EGL_DEVICE_EXT,
				&device_attrib)) {
			tam_log_error("tam egl: "
				"eglQueryDisplayAttribEXT(EGL_DEVICE_EXT) failed");
			return false;
		}
		egl->device = (EGLDeviceEXT)device_attrib;
		const char *device_exts = egl->eglQueryDeviceStringEXT(
			egl->device, EGL_EXTENSIONS);
		if (!device_exts) {
			tam_log_error("tam egl: failed to query device extensions");
			return false;
		}
		egl->ext_device_drm =
			check_ext(device_exts, "EGL_EXT_device_drm");
		egl->ext_device_drm_render_node = check_ext(
			device_exts, "EGL_EXT_device_drm_render_node");
		if (!allow_software &&
				device_is_software(egl, egl->device, device_exts)) {
			tam_log_warn("tam egl: software device "
				"for DRM fd, trying next platform");
			return false;
		}
	}

	if (!check_ext(display_exts, "EGL_KHR_no_config_context") &&
			!check_ext(display_exts, "EGL_MESA_configless_context")) {
		tam_log_error("tam egl: no-config context not supported");
		return false;
	}
	if (!check_ext(display_exts, "EGL_KHR_surfaceless_context")) {
		tam_log_error("tam egl: surfaceless context not supported");
		return false;
	}
	init_dmabuf_formats(egl);
	tam_log_info("tam egl: EGL %d.%d surfaceless-context ok", major, minor);
	return true;
}

static void egl_reset_display_state(struct tp_egl *egl) {
	egl->device = EGL_NO_DEVICE_EXT;
	egl->ext_image_dma_buf_import = false;
	egl->ext_image_dma_buf_import_modifiers = false;
	egl->ext_device_drm = false;
	egl->ext_device_drm_render_node = false;
	egl->has_modifiers = false;
	egl->eglCreateImageKHR = NULL;
	egl->eglDestroyImageKHR = NULL;
	egl->eglQueryDmaBufFormatsEXT = NULL;
	egl->eglQueryDmaBufModifiersEXT = NULL;
	tp_hw_drm_format_set_finish(&egl->dmabuf_texture_formats);
	tp_hw_drm_format_set_finish(&egl->dmabuf_render_formats);
	memset(&egl->dmabuf_texture_formats, 0,
		sizeof(egl->dmabuf_texture_formats));
	memset(&egl->dmabuf_render_formats, 0,
		sizeof(egl->dmabuf_render_formats));
}

static bool egl_init_platform(struct tp_egl *egl, EGLenum platform,
		void *remote_display, bool allow_software) {
	EGLDisplay display = egl->eglGetPlatformDisplayEXT(platform,
		remote_display, NULL);
	if (display == EGL_NO_DISPLAY) {
		tam_log_error("tam egl: eglGetPlatformDisplayEXT failed");
		return false;
	}
	if (!egl_init_display(egl, display, allow_software)) {
		egl_close_display(egl);
		return false;
	}
	const char *display_exts = eglQueryString(display, EGL_EXTENSIONS);
	EGLint attribs[16];
	size_t atti = 0;
	attribs[atti++] = EGL_CONTEXT_CLIENT_VERSION;
	attribs[atti++] = 2;
	if (check_ext(display_exts, "EGL_EXT_create_context_robustness")) {
		attribs[atti++] = EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT;
		attribs[atti++] = EGL_LOSE_CONTEXT_ON_RESET_EXT;
	}
	if (check_ext(display_exts, "EGL_KHR_context_flush_control")) {
		attribs[atti++] = EGL_CONTEXT_RELEASE_BEHAVIOR_KHR;
		attribs[atti++] = EGL_CONTEXT_RELEASE_BEHAVIOR_NONE_KHR;
	}
	attribs[atti++] = EGL_NONE;
	egl->context = eglCreateContext(display, EGL_NO_CONFIG_KHR,
		EGL_NO_CONTEXT, attribs);
	if (egl->context == EGL_NO_CONTEXT) {
		tam_log_error("tam egl: eglCreateContext failed");
		egl_close_display(egl);
		return false;
	}
	return true;
}

static struct tp_egl *egl_create_common(void) {
	const char *client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
	if (!client_exts) {
		tam_log_error("tam egl: EGL_EXT_client_extensions not supported");
		return NULL;
	}
	if (!check_ext(client_exts, "EGL_EXT_platform_base")) {
		tam_log_error("tam egl: EGL_EXT_platform_base not supported");
		return NULL;
	}
	struct tp_egl *egl = calloc(1, sizeof(*egl));
	if (!egl) {
		return NULL;
	}
	egl->device = EGL_NO_DEVICE_EXT;
	egl->gbm_fd = -1;
	load_proc(&egl->eglGetPlatformDisplayEXT, "eglGetPlatformDisplayEXT");
	if (!egl->eglGetPlatformDisplayEXT) {
		tam_log_error("tam egl: eglGetPlatformDisplayEXT missing");
		free(egl);
		return NULL;
	}
	if (check_ext(client_exts, "EGL_EXT_device_base") ||
			check_ext(client_exts, "EGL_EXT_device_enumeration")) {
		load_proc(&egl->eglQueryDevicesEXT, "eglQueryDevicesEXT");
	}
	if (check_ext(client_exts, "EGL_EXT_device_base") ||
			check_ext(client_exts, "EGL_EXT_device_query")) {
		load_proc(&egl->eglQueryDeviceStringEXT,
			"eglQueryDeviceStringEXT");
		load_proc(&egl->eglQueryDisplayAttribEXT,
			"eglQueryDisplayAttribEXT");
	}
	if (eglBindAPI(EGL_OPENGL_ES_API) == EGL_FALSE) {
		tam_log_error("tam egl: eglBindAPI(EGL_OPENGL_ES_API) failed");
		free(egl);
		return NULL;
	}
	return egl;
}

struct tp_egl *tp_egl_create_with_drm_fd(int drm_fd) {
	bool allow_software = drm_fd < 0;
	struct tp_egl *egl = egl_create_common();
	if (!egl) {
		return NULL;
	}
	const char *client_exts = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
	if (drm_fd >= 0 && check_ext(client_exts, "EGL_EXT_platform_device")) {
		bool is_software = false;
		EGLDeviceEXT device = find_egl_device(egl, drm_fd, &is_software);
		if (device != EGL_NO_DEVICE_EXT && !is_software) {
			if (egl_init_platform(egl, EGL_PLATFORM_DEVICE_EXT,
					device, allow_software)) {
				tam_log_debug("tam egl: EGL_PLATFORM_DEVICE_EXT");
				return egl;
			}
		}
	}
	if (drm_fd >= 0 && check_ext(client_exts, "EGL_KHR_platform_gbm")) {
		/* A failed device-platform attempt may have populated display
		 * extensions, procs, device fields, and format sets; reset all
		 * display-scoped state before retrying on GBM. */
		egl_reset_display_state(egl);
		char *primary = fd_path(drm_fd);
		char *render_path = primary ? render_node_path(primary) : NULL;
		int gbm_fd = -1;
		if (render_path) {
			gbm_fd = open(render_path, O_RDWR | O_CLOEXEC);
		}
		free(render_path);
		free(primary);
		if (gbm_fd < 0) {
			gbm_fd = dup_cloexec(drm_fd);
		}
		if (gbm_fd >= 0) {
			egl->gbm_device = gbm_create_device(gbm_fd);
			if (egl->gbm_device) {
				egl->gbm_fd = gbm_fd;
				if (egl_init_platform(egl, EGL_PLATFORM_GBM_KHR,
						egl->gbm_device, allow_software)) {
					tam_log_debug("tam egl: EGL_PLATFORM_GBM_KHR");
					return egl;
				}
				gbm_device_destroy(egl->gbm_device);
				egl->gbm_device = NULL;
			}
			close(gbm_fd);
			egl->gbm_fd = -1;
		}
	}
	if (drm_fd < 0 &&
			check_ext(client_exts, "EGL_MESA_platform_surfaceless")) {
		egl_reset_display_state(egl);
		if (egl_init_platform(egl, EGL_PLATFORM_SURFACELESS_MESA,
				EGL_DEFAULT_DISPLAY, allow_software)) {
			tam_log_debug("tam egl: EGL_PLATFORM_SURFACELESS_MESA");
			return egl;
		}
	}
	tam_log_error("tam egl: failed to initialize EGL (drm fd %d)", drm_fd);
	tp_hw_drm_format_set_finish(&egl->dmabuf_texture_formats);
	tp_hw_drm_format_set_finish(&egl->dmabuf_render_formats);
	free(egl);
	eglReleaseThread();
	return NULL;
}

void tp_egl_destroy(struct tp_egl *egl) {
	if (!egl) {
		return;
	}
	tp_hw_drm_format_set_finish(&egl->dmabuf_render_formats);
	tp_hw_drm_format_set_finish(&egl->dmabuf_texture_formats);
	eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
		EGL_NO_CONTEXT);
	if (egl->context != EGL_NO_CONTEXT) {
		eglDestroyContext(egl->display, egl->context);
	}
	/* Before the GBM device goes: the display uses it. */
	egl_close_display(egl);
	eglReleaseThread();
	if (egl->gbm_device) {
		gbm_device_destroy(egl->gbm_device);
		close(egl->gbm_fd);
	}
	free(egl);
}

bool tp_egl_make_current(struct tp_egl *egl, struct tp_saved_ctx *save) {
	if (save) {
		save->display = eglGetCurrentDisplay();
		save->context = eglGetCurrentContext();
		save->draw_surface = eglGetCurrentSurface(EGL_DRAW);
		save->read_surface = eglGetCurrentSurface(EGL_READ);
	}
	if (!eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
			egl->context)) {
		tam_log_error("tam egl: eglMakeCurrent failed");
		return false;
	}
	return true;
}

bool tp_egl_unset_current(struct tp_egl *egl) {
	return eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE,
		EGL_NO_CONTEXT) == EGL_TRUE;
}

bool tp_egl_restore_context(const struct tp_saved_ctx *save) {
	EGLDisplay display = save->display == EGL_NO_DISPLAY ?
		eglGetCurrentDisplay() : save->display;
	if (display == EGL_NO_DISPLAY) {
		return true;
	}
	return eglMakeCurrent(display, save->draw_surface, save->read_surface,
		save->context) == EGL_TRUE;
}

EGLImageKHR tp_egl_create_image_from_dmabuf(struct tp_egl *egl,
		struct tp_hw_dmabuf_attributes *attributes, bool *external_only) {
	if (!egl->eglCreateImageKHR || !egl->ext_image_dma_buf_import) {
		tam_log_error("tam egl: dmabuf import extension not present");
		return EGL_NO_IMAGE_KHR;
	}
	if (attributes->modifier != DRM_FORMAT_MOD_INVALID &&
			attributes->modifier != DRM_FORMAT_MOD_LINEAR &&
			!egl->has_modifiers) {
		tam_log_error("tam egl: EGL implementation doesn't support modifiers");
		return EGL_NO_IMAGE_KHR;
	}
	EGLint attribs[50];
	unsigned int atti = 0;
	attribs[atti++] = EGL_WIDTH;
	attribs[atti++] = attributes->width;
	attribs[atti++] = EGL_HEIGHT;
	attribs[atti++] = attributes->height;
	attribs[atti++] = EGL_LINUX_DRM_FOURCC_EXT;
	attribs[atti++] = (EGLint)attributes->format;
	static const struct {
		EGLint fd, offset, pitch, mod_lo, mod_hi;
	} plane_attrs[TP_HW_DMABUF_MAX_PLANES] = {
		{EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT,
			EGL_DMA_BUF_PLANE0_PITCH_EXT,
			EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
			EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
		{EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT,
			EGL_DMA_BUF_PLANE1_PITCH_EXT,
			EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
			EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
		{EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT,
			EGL_DMA_BUF_PLANE2_PITCH_EXT,
			EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
			EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
		{EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT,
			EGL_DMA_BUF_PLANE3_PITCH_EXT,
			EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
			EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
	};
	if (attributes->n_planes < 1 ||
			attributes->n_planes > TP_HW_DMABUF_MAX_PLANES) {
		tam_log_error("tam egl: invalid dmabuf n_planes=%d",
			attributes->n_planes);
		return EGL_NO_IMAGE_KHR;
	}
	for (int i = 0; i < attributes->n_planes; i++) {
		attribs[atti++] = plane_attrs[i].fd;
		attribs[atti++] = attributes->fd[i];
		attribs[atti++] = plane_attrs[i].offset;
		attribs[atti++] = attributes->offset[i];
		attribs[atti++] = plane_attrs[i].pitch;
		attribs[atti++] = (EGLint)attributes->stride[i];
		if (egl->has_modifiers &&
				attributes->modifier != DRM_FORMAT_MOD_INVALID) {
			attribs[atti++] = plane_attrs[i].mod_lo;
			attribs[atti++] = (EGLint)(attributes->modifier & 0xFFFFFFFF);
			attribs[atti++] = plane_attrs[i].mod_hi;
			attribs[atti++] = (EGLint)(attributes->modifier >> 32);
		}
	}
	attribs[atti++] = EGL_IMAGE_PRESERVED_KHR;
	attribs[atti++] = EGL_TRUE;
	attribs[atti++] = EGL_NONE;
	EGLImageKHR image = egl->eglCreateImageKHR(egl->display, EGL_NO_CONTEXT,
		EGL_LINUX_DMA_BUF_EXT, NULL, attribs);
	if (image == EGL_NO_IMAGE_KHR) {
		tam_log_error("tam egl: eglCreateImageKHR failed");
		return EGL_NO_IMAGE_KHR;
	}
	*external_only = !tp_hw_drm_format_set_has(&egl->dmabuf_render_formats,
		attributes->format, attributes->modifier);
	return image;
}

bool tp_egl_destroy_image(struct tp_egl *egl, EGLImageKHR image) {
	if (!egl->eglDestroyImageKHR || !image) {
		return image == EGL_NO_IMAGE_KHR;
	}
	return egl->eglDestroyImageKHR(egl->display, image) == EGL_TRUE;
}

int tp_egl_dup_drm_fd(struct tp_egl *egl) {
	if (egl->device != EGL_NO_DEVICE_EXT && egl->eglQueryDeviceStringEXT &&
			(egl->ext_device_drm || egl->ext_device_drm_render_node)) {
		const char *name = NULL;
		char *render_name = NULL;
		if (egl->ext_device_drm_render_node) {
			name = egl->eglQueryDeviceStringEXT(egl->device,
				EGL_DRM_RENDER_NODE_FILE_EXT);
			if (name) {
				render_name = strdup(name);
			}
		}
		if (!render_name && egl->ext_device_drm) {
			name = egl->eglQueryDeviceStringEXT(egl->device,
				EGL_DRM_DEVICE_FILE_EXT);
			if (name) {
				render_name = render_node_path(name);
				if (!render_name) {
					render_name = strdup(name);
				}
			}
		}
		if (render_name) {
			int fd = open(render_name, O_RDWR | O_NONBLOCK | O_CLOEXEC);
			free(render_name);
			if (fd >= 0) {
				return fd;
			}
		}
	}
	if (egl->gbm_device) {
		return dup_cloexec(gbm_device_get_fd(egl->gbm_device));
	}
	return -1;
}

static int get_dmabuf_formats(struct tp_egl *egl, EGLint **out_formats) {
	*out_formats = NULL;
	if (!egl->ext_image_dma_buf_import) {
		return -1;
	}
	if (!egl->ext_image_dma_buf_import_modifiers ||
			!egl->eglQueryDmaBufFormatsEXT) {
		static const EGLint fallback_formats[] = {
			DRM_FORMAT_ARGB8888,
			DRM_FORMAT_XRGB8888,
		};
		int num = (int)(sizeof(fallback_formats) / sizeof(fallback_formats[0]));
		*out_formats = calloc((size_t)num, sizeof(**out_formats));
		if (!*out_formats) {
			return -1;
		}
		memcpy(*out_formats, fallback_formats,
			(size_t)num * sizeof(**out_formats));
		return num;
	}
	EGLint num = 0;
	if (!egl->eglQueryDmaBufFormatsEXT(egl->display, 0, NULL, &num)) {
		tam_log_error("tam egl: failed to query dmabuf format count");
		return -1;
	}
	if (num <= 0) {
		return 0;
	}
	*out_formats = calloc((size_t)num, sizeof(**out_formats));
	if (!*out_formats) {
		return -1;
	}
	if (!egl->eglQueryDmaBufFormatsEXT(egl->display, num, *out_formats, &num)) {
		tam_log_error("tam egl: failed to query dmabuf formats");
		free(*out_formats);
		*out_formats = NULL;
		return -1;
	}
	return num;
}

static int get_dmabuf_modifiers(struct tp_egl *egl, EGLint format,
		uint64_t **out_modifiers, EGLBoolean **out_external_only) {
	*out_modifiers = NULL;
	*out_external_only = NULL;
	if (!egl->ext_image_dma_buf_import) {
		return -1;
	}
	if (!egl->ext_image_dma_buf_import_modifiers ||
			!egl->eglQueryDmaBufModifiersEXT) {
		return 0;
	}
	EGLint num = 0;
	if (!egl->eglQueryDmaBufModifiersEXT(egl->display, format, 0, NULL,
			NULL, &num)) {
		tam_log_error("tam egl: failed to query dmabuf modifier count");
		return -1;
	}
	if (num <= 0) {
		return 0;
	}
	*out_modifiers = calloc((size_t)num, sizeof(**out_modifiers));
	*out_external_only = calloc((size_t)num, sizeof(**out_external_only));
	if (!*out_modifiers || !*out_external_only) {
		free(*out_modifiers);
		free(*out_external_only);
		*out_modifiers = NULL;
		*out_external_only = NULL;
		return -1;
	}
	if (!egl->eglQueryDmaBufModifiersEXT(egl->display, format, num,
			*out_modifiers, *out_external_only, &num)) {
		tam_log_error("tam egl: failed to query dmabuf modifiers");
		free(*out_modifiers);
		free(*out_external_only);
		*out_modifiers = NULL;
		*out_external_only = NULL;
		return -1;
	}
	return num;
}

