/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "test_input_headless_client.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>
#include "security-context-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include <gbm.h>
#include <glob.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "wlr-gamma-control-unstable-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"
#include "ext-data-control-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <tam.h>
#include <stdio.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <fcntl.h>
#include <poll.h>
#include <drm/drm_fourcc.h>
#include "presentation-time-client-protocol.h"

enum tp_global_class { TP_GLOBAL_UNKNOWN = 0, TP_GLOBAL_UNPRIVILEGED, TP_GLOBAL_PRIVILEGED };
enum tp_global_class tp_security_classify_global(const char *interface_name);

static int surface_frame_done_count;

static void on_surface_frame_done(void *data, struct wl_callback *cb,
		uint32_t time) {
	(void)data;
	(void)time;
	surface_frame_done_count++;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener surface_frame_done_listener = {
	.done = on_surface_frame_done,
};
static void client_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_listener = { .ping = client_ping };


static void window_surface_enter(void *data, struct wl_surface *surface,
	struct wl_output *output) {
	(void)surface;
	(void)output;
	struct test_window *window = data;
	window->surface_enters++;
	if (window->membership)
		window->membership->entered++;
}
static void window_surface_leave(void *data, struct wl_surface *surface,
	struct wl_output *output) {
	(void)surface;
	(void)output;
	struct test_window *window = data;
	if (window->membership)
		window->membership->left++;
}
static void window_surface_preferred(void *data, struct wl_surface *surface,
	int32_t scale) {
	(void)surface;
	struct test_window *window = data;
	if (window->membership) {
		window->membership->scale = scale;
		if (window->membership->before_configure &&
		    !window->membership->before_configure->configured)
			window->membership->early_scale = true;
	}
}
static const struct wl_surface_listener window_surface_listener = {
	.enter = window_surface_enter,
	.leave = window_surface_leave,
	.preferred_buffer_scale = window_surface_preferred,
};

struct wl_buffer *create_sized_buffer(struct test_client *client,
		int32_t w, int32_t h);

static void window_configure(void *data, struct xdg_surface *surface,
		uint32_t serial) {
	struct test_window *window = data;
	xdg_surface_ack_configure(surface, serial);
	/* Prefer a test-provided buffer; otherwise commit one that matches the
	 * configured size so chrome-first content gating can clear. */
	int32_t w = window->width > 0 ? window->width : 2;
	int32_t h = window->height > 0 ? window->height : 2;
	if (!window->buffer) {
		window->buffer = create_sized_buffer(window->client, w, h);
		if (!window->buffer)
			window->buffer = window->client->buffer;
	}
	wl_surface_attach(window->surface, window->buffer, 0, 0);
	wl_surface_damage(window->surface, 0, 0, w, h);
	wl_surface_commit(window->surface);
	window->configured = true;
}

static void window_toplevel_configure(void *data, struct xdg_toplevel *top,
		int32_t width, int32_t height, struct wl_array *states) {
	struct test_window *window = data;
	if (width > 0) window->width = width;
	if (height > 0) window->height = height;
}

static void window_close(void *data, struct xdg_toplevel *top) {
	((struct test_window *)data)->closed = true;
}

static const struct xdg_surface_listener surface_listener = {
	.configure = window_configure,
};

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = window_toplevel_configure,
	.close = window_close,
};

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard,
		uint32_t format, int32_t fd, uint32_t size) {
	struct test_client *client = data;
	client->keymaps++;
	if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size) {
		const char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
		if (map != MAP_FAILED) {
			struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
			struct xkb_keymap *keymap = context && map[size - 1] == '\0' ?
				xkb_keymap_new_from_string(context, map, XKB_KEYMAP_FORMAT_TEXT_V1,
					XKB_KEYMAP_COMPILE_NO_FLAGS) : NULL;
			client->valid_keymap = keymap != NULL;
			xkb_keymap_unref(keymap);
			xkb_context_unref(context);
			munmap((void *)map, size);
		}
	}
	close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
	struct test_client *client = data;
	client->keyboard_focus = surface;
	client->keyboard_enter_serial = serial;
	client->slash_on_enter = false;
	client->caps_on_enter = false;
	uint32_t *key;
	wl_array_for_each(key, keys) {
		if (*key == KEY_SLASH)
			client->slash_on_enter = true;
		if (*key == KEY_CAPSLOCK)
			client->caps_on_enter = true;
	}
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface) {
	struct test_client *client = data;
	/* libwayland passes NULL when this client already destroyed the surface. */
	if (!surface || client->keyboard_focus == surface) client->keyboard_focus = NULL;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	struct test_client *client = data;
	client->last_key_serial = serial;
	if (client->key_events < 8) {
		client->keys[client->key_events] = key;
		client->key_states[client->key_events] = state;
		client->key_mods[client->key_events] = client->depressed;
	}
	client->key_events++;
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t depressed, uint32_t latched,
		uint32_t locked, uint32_t group) {
	struct test_client *client = data;
	client->depressed = depressed;
	client->seen_locked |= locked;
}

static void keyboard_repeat(void *data, struct wl_keyboard *keyboard,
		int32_t rate, int32_t delay) {}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat,
};

static void pointer_enter(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
		wl_fixed_t sy) {
	struct test_client *client = data;
	client->pointer_enters++;
	client->pointer_enter_serial = serial;
	client->pointer_focus = surface;
	client->pointer_x = wl_fixed_to_double(sx);
	client->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface) {
	((struct test_client *)data)->pointer_focus = NULL;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
		uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
	struct test_client *client = data;
	client->pointer_motions++;
	client->pointer_x = wl_fixed_to_double(sx);
	client->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_button(void *data, struct wl_pointer *pointer,
		uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	struct test_client *client = data;
	client->pointer_buttons++;
	client->pointer_button_serial = serial;
}

static void pointer_axis(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
	((struct test_client *)data)->pointer_axes++;
}

static void pointer_frame(void *data, struct wl_pointer *pointer) {
	((struct test_client *)data)->pointer_frames++;
}
static void pointer_axis_source(void *data, struct wl_pointer *pointer,
		uint32_t source) {}
static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis) {}
static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t discrete) {}
static void pointer_axis_value120(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t value120) {}
static void pointer_axis_relative_direction(void *data,
		struct wl_pointer *pointer, uint32_t axis, uint32_t direction) {}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
	.axis_value120 = pointer_axis_value120,
	.axis_relative_direction = pointer_axis_relative_direction,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
		uint32_t capabilities) {
	struct test_client *client = data;
	if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !client->keyboard) {
		client->keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(client->keyboard, &keyboard_listener, client);
	}
	if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !client->pointer) {
		client->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(client->pointer, &pointer_listener, client);
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {}
static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

/* ---- 0.2.0 protocol client listeners ---- */

static void ft_wlr_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		const char *title) {
	struct test_ft_wlr *ft = data;
	snprintf(ft->title, sizeof(ft->title), "%s", title ? title : "");
}
static void ft_wlr_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		const char *app_id) {
	struct test_ft_wlr *ft = data;
	snprintf(ft->app_id, sizeof(ft->app_id), "%s", app_id ? app_id : "");
}
static void ft_wlr_output_enter(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	((struct test_ft_wlr *)data)->output_entered = true;
}
static void ft_wlr_output_leave(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	((struct test_ft_wlr *)data)->output_entered = false;
}
static void ft_wlr_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct wl_array *state) {
	struct test_ft_wlr *ft = data;
	ft->activated = false;
	ft->fullscreen = false;
	uint32_t *p;
	wl_array_for_each(p, state) {
		if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
			ft->activated = true;
		if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN)
			ft->fullscreen = true;
	}
}
static void ft_wlr_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {}
static void ft_wlr_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
	((struct test_ft_wlr *)data)->closed = true;
}
static void ft_wlr_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
		struct zwlr_foreign_toplevel_handle_v1 *parent) {}

static const struct zwlr_foreign_toplevel_handle_v1_listener ft_wlr_handle_listener = {
	.title = ft_wlr_title,
	.app_id = ft_wlr_app_id,
	.output_enter = ft_wlr_output_enter,
	.output_leave = ft_wlr_output_leave,
	.state = ft_wlr_state,
	.done = ft_wlr_done,
	.closed = ft_wlr_closed,
	.parent = ft_wlr_parent,
};

static void ft_wlr_mgr_toplevel(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *mgr,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct test_client *c = data;
	if (c->ft_wlr_count < 8) {
		struct test_ft_wlr *ft = &c->ft_wlr[c->ft_wlr_count++];
		memset(ft, 0, sizeof(*ft));
		ft->handle = handle;
		zwlr_foreign_toplevel_handle_v1_add_listener(
			handle, &ft_wlr_handle_listener, ft);
	}
}
static void ft_wlr_mgr_finished(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *mgr) {}
static const struct zwlr_foreign_toplevel_manager_v1_listener ft_wlr_mgr_listener = {
	.toplevel = ft_wlr_mgr_toplevel,
	.finished = ft_wlr_mgr_finished,
};

static void ft_ext_closed(void *data, struct ext_foreign_toplevel_handle_v1 *h) {
	((struct test_ft_ext *)data)->closed = true;
}
static void ft_ext_done(void *data, struct ext_foreign_toplevel_handle_v1 *h) {}
static void ft_ext_title(void *data, struct ext_foreign_toplevel_handle_v1 *h,
		const char *title) {
	struct test_ft_ext *ft = data;
	snprintf(ft->title, sizeof(ft->title), "%s", title ? title : "");
}
static void ft_ext_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *h,
		const char *app_id) {
	struct test_ft_ext *ft = data;
	snprintf(ft->app_id, sizeof(ft->app_id), "%s", app_id ? app_id : "");
}
static void ft_ext_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *h,
		const char *id) {}
static const struct ext_foreign_toplevel_handle_v1_listener ft_ext_handle_listener = {
	.closed = ft_ext_closed,
	.done = ft_ext_done,
	.title = ft_ext_title,
	.app_id = ft_ext_app_id,
	.identifier = ft_ext_identifier,
};

static void ft_ext_list_toplevel(void *data,
		struct ext_foreign_toplevel_list_v1 *list,
		struct ext_foreign_toplevel_handle_v1 *handle) {
	struct test_client *c = data;
	if (c->ft_ext_count < 8) {
		struct test_ft_ext *ft = &c->ft_ext[c->ft_ext_count++];
		memset(ft, 0, sizeof(*ft));
		ft->handle = handle;
		ext_foreign_toplevel_handle_v1_add_listener(
			handle, &ft_ext_handle_listener, ft);
	}
}
static void ft_ext_list_finished(void *data,
		struct ext_foreign_toplevel_list_v1 *list) {}
static const struct ext_foreign_toplevel_list_v1_listener ft_ext_list_listener = {
	.toplevel = ft_ext_list_toplevel,
	.finished = ft_ext_list_finished,
};

static void ws_id(void *data, struct ext_workspace_handle_v1 *h, const char *id) {
	struct test_ws_item *w = data;
	snprintf(w->id, sizeof(w->id), "%s", id ? id : "");
}
static void ws_name(void *data, struct ext_workspace_handle_v1 *h, const char *name) {
	struct test_ws_item *w = data;
	snprintf(w->name, sizeof(w->name), "%s", name ? name : "");
}
static void ws_coords(void *data, struct ext_workspace_handle_v1 *h,
		struct wl_array *coords) {}
static void ws_state(void *data, struct ext_workspace_handle_v1 *h, uint32_t state) {
	((struct test_ws_item *)data)->state = state;
}
static void ws_caps(void *data, struct ext_workspace_handle_v1 *h, uint32_t caps) {}
static void ws_removed(void *data, struct ext_workspace_handle_v1 *h) {
	((struct test_ws_item *)data)->removed = true;
}
static const struct ext_workspace_handle_v1_listener ws_handle_listener = {
	.id = ws_id,
	.name = ws_name,
	.coordinates = ws_coords,
	.state = ws_state,
	.capabilities = ws_caps,
	.removed = ws_removed,
};

static void ws_grp_caps(void *data, struct ext_workspace_group_handle_v1 *g,
		uint32_t caps) {}
static void ws_grp_out_enter(void *data, struct ext_workspace_group_handle_v1 *g,
		struct wl_output *o) {}
static void ws_grp_out_leave(void *data, struct ext_workspace_group_handle_v1 *g,
		struct wl_output *o) {}
static void ws_grp_ws_enter(void *data, struct ext_workspace_group_handle_v1 *g,
		struct ext_workspace_handle_v1 *w) {}
static void ws_grp_ws_leave(void *data, struct ext_workspace_group_handle_v1 *g,
		struct ext_workspace_handle_v1 *w) {}
static void ws_grp_removed(void *data, struct ext_workspace_group_handle_v1 *g) {}
static const struct ext_workspace_group_handle_v1_listener ws_group_listener = {
	.capabilities = ws_grp_caps,
	.output_enter = ws_grp_out_enter,
	.output_leave = ws_grp_out_leave,
	.workspace_enter = ws_grp_ws_enter,
	.workspace_leave = ws_grp_ws_leave,
	.removed = ws_grp_removed,
};

static void ws_mgr_group(void *data, struct ext_workspace_manager_v1 *mgr,
		struct ext_workspace_group_handle_v1 *grp) {
	struct test_client *c = data;
	c->ws_group_count++;
	ext_workspace_group_handle_v1_add_listener(grp, &ws_group_listener, c);
}
static void ws_mgr_workspace(void *data, struct ext_workspace_manager_v1 *mgr,
		struct ext_workspace_handle_v1 *ws) {
	struct test_client *c = data;
	if (c->ws_count < 32) {
		struct test_ws_item *item = &c->ws_items[c->ws_count++];
		memset(item, 0, sizeof(*item));
		item->handle = ws;
		ext_workspace_handle_v1_add_listener(ws, &ws_handle_listener, item);
	}
}
static void ws_mgr_done(void *data, struct ext_workspace_manager_v1 *mgr) {}
static void ws_mgr_finished(void *data, struct ext_workspace_manager_v1 *mgr) {}
static const struct ext_workspace_manager_v1_listener ws_mgr_listener = {
	.workspace_group = ws_mgr_group,
	.workspace = ws_mgr_workspace,
	.done = ws_mgr_done,
	.finished = ws_mgr_finished,
};

static void lock_locked(void *data, struct ext_session_lock_v1 *lock) {
	((struct test_lock_state *)data)->locked = true;
}
static void lock_finished(void *data, struct ext_session_lock_v1 *lock) {
	((struct test_lock_state *)data)->finished = true;
}
static const struct ext_session_lock_v1_listener lock_listener = {
	.locked = lock_locked,
	.finished = lock_finished,
};

struct wl_buffer *create_sized_buffer(struct test_client *client,
		int32_t w, int32_t h);

static void lock_surf_configure(void *data,
		struct ext_session_lock_surface_v1 *ls, uint32_t serial,
		uint32_t width, uint32_t height) {
	struct test_lock_surf_state *st = data;
	st->width = width;
	st->height = height;
	ext_session_lock_surface_v1_ack_configure(ls, serial);
	if (!st->configured && st->client->shm && st->width > 0 && st->height > 0) {
		st->configured = true;
		struct wl_buffer *buf = create_sized_buffer(
			st->client, (int32_t)st->width, (int32_t)st->height);
		wl_surface_attach(st->surface, buf, 0, 0);
		wl_surface_damage(st->surface, 0, 0, (int32_t)st->width,
						  (int32_t)st->height);
		wl_surface_commit(st->surface);
	}
}
static const struct ext_session_lock_surface_v1_listener lock_surf_listener = {
	.configure = lock_surf_configure,
};

static void idle_idled(void *data, struct ext_idle_notification_v1 *n) {
	((struct test_idle_state *)data)->idled = true;
}
static void idle_resumed(void *data, struct ext_idle_notification_v1 *n) {
	((struct test_idle_state *)data)->resumed = true;
}
static const struct ext_idle_notification_v1_listener idle_notif_listener = {
	.idled = idle_idled,
	.resumed = idle_resumed,
};

static void power_mode(void *data, struct zwlr_output_power_v1 *p,
		uint32_t mode) {
	struct test_power_state *st = data;
	st->got_mode = true;
	st->mode = mode;
}
static void power_failed(void *data, struct zwlr_output_power_v1 *p) {
	((struct test_power_state *)data)->failed = true;
}
static const struct zwlr_output_power_v1_listener power_listener = {
	.mode = power_mode,
	.failed = power_failed,
};

static void sc_buffer(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t format, uint32_t w, uint32_t h, uint32_t stride) {
	struct test_screencopy_state *st = data;
	st->got_buffer = true;
	st->format = format;
	st->width = w;
	st->height = h;
	st->stride = stride;
}
static void sc_flags(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t flags) { ((struct test_screencopy_state *)data)->flags = flags; }
static void sc_ready(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec) {
	(void)f; (void)sec_hi; (void)sec_lo; (void)nsec;
	((struct test_screencopy_state *)data)->ready = true;
}
static void sc_failed(void *data, struct zwlr_screencopy_frame_v1 *f) {
	(void)f;
	((struct test_screencopy_state *)data)->failed = true;
}
static void sc_damage(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
	(void)data; (void)f; (void)x; (void)y; (void)w; (void)h;
}
static void sc_linux_dmabuf(void *data, struct zwlr_screencopy_frame_v1 *f,
		uint32_t fmt, uint32_t w, uint32_t h) {
	(void)f;
	struct test_screencopy_state *st = data;
	st->got_dmabuf = true;
	st->dmabuf_format = fmt;
	st->dmabuf_width = w;
	st->dmabuf_height = h;
}
static void sc_buffer_done(void *data, struct zwlr_screencopy_frame_v1 *f) {
	(void)f;
	((struct test_screencopy_state *)data)->buffer_done = true;
}
static const struct zwlr_screencopy_frame_v1_listener sc_frame_listener = {
	.buffer = sc_buffer,
	.flags = sc_flags,
	.ready = sc_ready,
	.failed = sc_failed,
	.damage = sc_damage,
	.linux_dmabuf = sc_linux_dmabuf,
	.buffer_done = sc_buffer_done,
};

static void icc_buffer_size(void *data,
		struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h) {
	(void)s;
	struct test_icc_session_state *st = data;
	st->width = w;
	st->height = h;
}
static void icc_shm_format(void *data,
		struct ext_image_copy_capture_session_v1 *s, uint32_t fmt) {
	(void)s;
	struct test_icc_session_state *st = data;
	if (!st->has_shm_format || fmt == WL_SHM_FORMAT_ARGB8888 ||
		fmt == WL_SHM_FORMAT_XRGB8888) {
		st->shm_format = fmt;
		st->has_shm_format = true;
	}
}
static void icc_dmabuf_device(void *data,
		struct ext_image_copy_capture_session_v1 *s, struct wl_array *dev) {
	(void)s; (void)dev;
	((struct test_icc_session_state *)data)->has_dmabuf_device = true;
}
static void icc_dmabuf_format(void *data,
		struct ext_image_copy_capture_session_v1 *s, uint32_t fmt,
		struct wl_array *mods) {
	(void)s; (void)mods;
	struct test_icc_session_state *st = data;
	st->has_dmabuf_format = true;
	st->dmabuf_format = fmt;
}
static void icc_done(void *data, struct ext_image_copy_capture_session_v1 *s) {
	(void)s;
	((struct test_icc_session_state *)data)->done = true;
}
static void icc_stopped(void *data,
		struct ext_image_copy_capture_session_v1 *s) {
	(void)s;
	((struct test_icc_session_state *)data)->stopped = true;
}
static const struct ext_image_copy_capture_session_v1_listener
	icc_session_listener = {
	.buffer_size = icc_buffer_size,
	.shm_format = icc_shm_format,
	.dmabuf_device = icc_dmabuf_device,
	.dmabuf_format = icc_dmabuf_format,
	.done = icc_done,
	.stopped = icc_stopped,
};

static void iccf_transform(void *data,
		struct ext_image_copy_capture_frame_v1 *f, uint32_t transform) {
	(void)data; (void)f; (void)transform;
}
static void iccf_damage(void *data, struct ext_image_copy_capture_frame_v1 *f,
		int32_t x, int32_t y, int32_t w, int32_t h) {
	(void)data; (void)f; (void)x; (void)y; (void)w; (void)h;
}
static void iccf_presentation_time(void *data,
		struct ext_image_copy_capture_frame_v1 *f, uint32_t hi, uint32_t lo,
		uint32_t ns) {
	(void)data; (void)f; (void)hi; (void)lo; (void)ns;
}
static void iccf_ready(void *data, struct ext_image_copy_capture_frame_v1 *f) {
	(void)f;
	((struct test_icc_frame_state *)data)->ready = true;
}
static void iccf_failed(void *data, struct ext_image_copy_capture_frame_v1 *f,
		uint32_t reason) {
	(void)f; (void)reason;
	((struct test_icc_frame_state *)data)->failed = true;
}
static const struct ext_image_copy_capture_frame_v1_listener
	icc_frame_listener = {
	.transform = iccf_transform,
	.damage = iccf_damage,
	.presentation_time = iccf_presentation_time,
	.ready = iccf_ready,
	.failed = iccf_failed,
};


static void om_head_name(void *data, struct zwlr_output_head_v1 *h,
		const char *name) {
	(void)h;
	struct test_om_head *th = data;
	snprintf(th->name, sizeof(th->name), "%s", name ? name : "");
}
static void om_head_desc(void *data, struct zwlr_output_head_v1 *h,
		const char *d) { (void)data; (void)h; (void)d; }
static void om_head_phys(void *data, struct zwlr_output_head_v1 *h,
		int32_t w, int32_t hh) { (void)data; (void)h; (void)w; (void)hh; }
static void om_head_mode(void *data, struct zwlr_output_head_v1 *h,
		struct zwlr_output_mode_v1 *m) { (void)data; (void)h; (void)m; }
static void om_head_enabled(void *data, struct zwlr_output_head_v1 *h,
		int32_t en) {
	(void)h;
	((struct test_om_head *)data)->enabled = en != 0;
}
static void om_head_current_mode(void *data, struct zwlr_output_head_v1 *h,
		struct zwlr_output_mode_v1 *m) { (void)data; (void)h; (void)m; }
static void om_head_position(void *data, struct zwlr_output_head_v1 *h,
		int32_t x, int32_t y) {
	(void)h;
	struct test_om_head *th = data;
	th->x = x;
	th->y = y;
}
static void om_head_transform(void *data, struct zwlr_output_head_v1 *h,
		int32_t t) { (void)data; (void)h; (void)t; }
static void om_head_scale(void *data, struct zwlr_output_head_v1 *h,
		wl_fixed_t s) {
	(void)h;
	((struct test_om_head *)data)->scale = wl_fixed_to_double(s);
}
static void om_head_finished(void *data, struct zwlr_output_head_v1 *h) {
	(void)h;
	((struct test_om_head *)data)->finished = true;
}
static void om_head_make(void *data, struct zwlr_output_head_v1 *h,
		const char *s) { (void)data; (void)h; (void)s; }
static void om_head_model(void *data, struct zwlr_output_head_v1 *h,
		const char *s) { (void)data; (void)h; (void)s; }
static void om_head_serial_number(void *data, struct zwlr_output_head_v1 *h,
		const char *s) { (void)data; (void)h; (void)s; }
static void om_head_adaptive_sync(void *data, struct zwlr_output_head_v1 *h,
		uint32_t st) { (void)data; (void)h; (void)st; }
static const struct zwlr_output_head_v1_listener om_head_listener = {
	.name = om_head_name,
	.description = om_head_desc,
	.physical_size = om_head_phys,
	.mode = om_head_mode,
	.enabled = om_head_enabled,
	.current_mode = om_head_current_mode,
	.position = om_head_position,
	.transform = om_head_transform,
	.scale = om_head_scale,
	.finished = om_head_finished,
	.make = om_head_make,
	.model = om_head_model,
	.serial_number = om_head_serial_number,
	.adaptive_sync = om_head_adaptive_sync,
};
static void om_mgr_head(void *data, struct zwlr_output_manager_v1 *m,
		struct zwlr_output_head_v1 *h) {
	(void)m;
	struct test_om_state *st = data;
	if (st->head_count >= 8)
		return;
	struct test_om_head *th = &st->heads[st->head_count++];
	memset(th, 0, sizeof(*th));
	th->head = h;
	zwlr_output_head_v1_add_listener(h, &om_head_listener, th);
}
static void om_mgr_done(void *data, struct zwlr_output_manager_v1 *m,
		uint32_t serial) {
	(void)m;
	struct test_om_state *st = data;
	st->serial = serial;
	st->got_done = true;
}
static void om_mgr_finished(void *data, struct zwlr_output_manager_v1 *m) {
	(void)data; (void)m;
}
static const struct zwlr_output_manager_v1_listener om_mgr_listener = {
	.head = om_mgr_head,
	.done = om_mgr_done,
	.finished = om_mgr_finished,
};

static void om_cfg_succeeded(void *data,
		struct zwlr_output_configuration_v1 *c) {
	(void)c;
	((struct test_om_cfg_state *)data)->succeeded = true;
}
static void om_cfg_failed(void *data, struct zwlr_output_configuration_v1 *c) {
	(void)c;
	((struct test_om_cfg_state *)data)->failed = true;
}
static void om_cfg_cancelled(void *data,
		struct zwlr_output_configuration_v1 *c) {
	(void)c;
	((struct test_om_cfg_state *)data)->cancelled = true;
}
static const struct zwlr_output_configuration_v1_listener om_cfg_listener = {
	.succeeded = om_cfg_succeeded,
	.failed = om_cfg_failed,
	.cancelled = om_cfg_cancelled,
};

static void gamma_size_cb(void *data, struct zwlr_gamma_control_v1 *g,
		uint32_t size) {
	(void)g;
	struct test_gamma_state *st = data;
	st->got_size = true;
	st->size = size;
}
static void gamma_failed_cb(void *data, struct zwlr_gamma_control_v1 *g) {
	(void)g;
	((struct test_gamma_state *)data)->failed = true;
}
static const struct zwlr_gamma_control_v1_listener gamma_listener = {
	.gamma_size = gamma_size_cb,
	.failed = gamma_failed_cb,
};

static void xo_pos(void *data, struct zxdg_output_v1 *xo, int32_t x, int32_t y) {
	(void)xo;
	struct test_xdg_out_state *st = data;
	st->x = x;
	st->y = y;
}
static void xo_size(void *data, struct zxdg_output_v1 *xo, int32_t w, int32_t h) {
	(void)xo;
	struct test_xdg_out_state *st = data;
	st->w = w;
	st->h = h;
}
static void xo_done(void *data, struct zxdg_output_v1 *xo) {
	(void)xo;
	((struct test_xdg_out_state *)data)->done = true;
}
static void xo_name(void *data, struct zxdg_output_v1 *xo, const char *name) {
	(void)xo;
	struct test_xdg_out_state *st = data;
	snprintf(st->name, sizeof(st->name), "%s", name ? name : "");
}
static void xo_desc(void *data, struct zxdg_output_v1 *xo, const char *d) {
	(void)data; (void)xo; (void)d;
}
static const struct zxdg_output_v1_listener xdg_out_listener = {
	.logical_position = xo_pos,
	.logical_size = xo_size,
	.done = xo_done,
	.name = xo_name,
	.description = xo_desc,
};

/* ---- 0.2.2 protocol client listeners ---- */

static void decor_configure(void *data,
		struct zxdg_toplevel_decoration_v1 *d, uint32_t mode) {
	(void)d;
	struct test_decor_state *st = data;
	st->mode = mode;
	st->configures++;
}
static const struct zxdg_toplevel_decoration_v1_listener decor_listener = {
	.configure = decor_configure,
};

static void act_token_done(void *data, struct xdg_activation_token_v1 *t,
		const char *token) {
	(void)t;
	struct test_act_token_state *st = data;
	snprintf(st->token, sizeof(st->token), "%s", token ? token : "");
	st->done = true;
}
static const struct xdg_activation_token_v1_listener act_token_listener = {
	.done = act_token_done,
};

static void wlr_dc_src_send(void *data, struct zwlr_data_control_source_v1 *s,
		const char *mime, int32_t fd) {
	(void)data; (void)s; (void)mime;
	const char msg[] = "clip-ok";
	ssize_t n = write(fd, msg, sizeof(msg) - 1);
	(void)n;
	close(fd);
}
static void wlr_dc_src_cancelled(void *data,
		struct zwlr_data_control_source_v1 *s) {
	(void)data; (void)s;
}
static const struct zwlr_data_control_source_v1_listener wlr_dc_src_listener = {
	.send = wlr_dc_src_send,
	.cancelled = wlr_dc_src_cancelled,
};

static void ext_dc_offer_mime(void *data, struct ext_data_control_offer_v1 *o,
		const char *mime) {
	(void)o;
	struct test_ext_dc_state *st = data;
	snprintf(st->last_mime, sizeof(st->last_mime), "%s", mime ? mime : "");
}
static const struct ext_data_control_offer_v1_listener ext_dc_offer_listener = {
	.offer = ext_dc_offer_mime,
};
static void ext_dc_data_offer(void *data, struct ext_data_control_device_v1 *d,
		struct ext_data_control_offer_v1 *offer) {
	(void)d;
	ext_data_control_offer_v1_add_listener(offer, &ext_dc_offer_listener, data);
}
static void ext_dc_selection(void *data, struct ext_data_control_device_v1 *d,
		struct ext_data_control_offer_v1 *offer) {
	(void)d;
	struct test_ext_dc_state *st = data;
	if (st->sel_offer)
		ext_data_control_offer_v1_destroy(st->sel_offer);
	st->sel_offer = offer;
	if (offer)
		st->got_sel = true;
}
static void ext_dc_finished(void *data, struct ext_data_control_device_v1 *d) {
	(void)data; (void)d;
}
static void ext_dc_primary_selection(void *data,
		struct ext_data_control_device_v1 *d,
		struct ext_data_control_offer_v1 *offer) {
	(void)d;
	struct test_ext_dc_state *st = data;
	if (st->prim_offer)
		ext_data_control_offer_v1_destroy(st->prim_offer);
	st->prim_offer = offer;
	if (offer)
		st->got_prim = true;
}
static const struct ext_data_control_device_v1_listener ext_dc_dev_listener = {
	.data_offer = ext_dc_data_offer,
	.selection = ext_dc_selection,
	.finished = ext_dc_finished,
	.primary_selection = ext_dc_primary_selection,
};

static void ti_enter(void *data, struct zwp_text_input_v3 *ti,
		struct wl_surface *surface) {
	(void)ti;
	struct test_ti_state *st = data;
	st->entered = surface;
	st->enters++;
}
static void ti_leave(void *data, struct zwp_text_input_v3 *ti,
		struct wl_surface *surface) {
	(void)ti; (void)surface;
	struct test_ti_state *st = data;
	st->entered = NULL;
	st->leaves++;
}
static void ti_preedit(void *data, struct zwp_text_input_v3 *ti,
		const char *text, int32_t begin, int32_t end) {
	(void)ti; (void)begin; (void)end;
	struct test_ti_state *st = data;
	snprintf(st->preedit, sizeof(st->preedit), "%s", text ? text : "");
}
static void ti_commit(void *data, struct zwp_text_input_v3 *ti,
		const char *text) {
	(void)ti;
	struct test_ti_state *st = data;
	st->commits++;
	snprintf(st->commit, sizeof(st->commit), "%s", text ? text : "");
	if (text && st->accum && st->accum_cap > 0) {
		size_t n = strlen(text);
		if (st->accum_len + n < st->accum_cap) {
			memcpy(st->accum + st->accum_len, text, n);
			st->accum_len += n;
			st->accum[st->accum_len] = '\0';
		}
	}
}
static void ti_delete(void *data, struct zwp_text_input_v3 *ti,
		uint32_t before, uint32_t after) {
	(void)data; (void)ti; (void)before; (void)after;
}
static void ti_done(void *data, struct zwp_text_input_v3 *ti, uint32_t serial) {
	(void)ti; (void)serial;
	((struct test_ti_state *)data)->dones++;
}
static const struct zwp_text_input_v3_listener ti_listener = {
	.enter = ti_enter,
	.leave = ti_leave,
	.preedit_string = ti_preedit,
	.commit_string = ti_commit,
	.delete_surrounding_text = ti_delete,
	.done = ti_done,
};

static void im_activate(void *data, struct zwp_input_method_v2 *im) {
	(void)im;
	((struct test_im_state *)data)->pending_active = true;
}
static void im_deactivate(void *data, struct zwp_input_method_v2 *im) {
	(void)im;
	((struct test_im_state *)data)->pending_active = false;
}
static void im_surrounding(void *data, struct zwp_input_method_v2 *im,
		const char *text, uint32_t cursor, uint32_t anchor) {
	(void)im; (void)cursor; (void)anchor;
	struct test_im_state *st = data;
	snprintf(st->surrounding, sizeof(st->surrounding), "%s", text ? text : "");
}
static void im_change_cause(void *data, struct zwp_input_method_v2 *im,
		uint32_t cause) {
	(void)data; (void)im; (void)cause;
}
static void im_content_type(void *data, struct zwp_input_method_v2 *im,
		uint32_t hint, uint32_t purpose) {
	(void)data; (void)im; (void)hint; (void)purpose;
}
static void im_done(void *data, struct zwp_input_method_v2 *im) {
	(void)im;
	struct test_im_state *st = data;
	st->active = st->pending_active;
	st->dones++;
}
static void im_unavailable(void *data, struct zwp_input_method_v2 *im) {
	(void)im;
	((struct test_im_state *)data)->unavailable = true;
}
static const struct zwp_input_method_v2_listener im_listener = {
	.activate = im_activate,
	.deactivate = im_deactivate,
	.surrounding_text = im_surrounding,
	.text_change_cause = im_change_cause,
	.content_type = im_content_type,
	.done = im_done,
	.unavailable = im_unavailable,
};

static void im_grab_keymap(void *data,
		struct zwp_input_method_keyboard_grab_v2 *g, uint32_t format,
		int32_t fd, uint32_t size) {
	(void)g;
	((struct test_im_grab_state *)data)->keymap =
		format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 1 && fd >= 0;
	close(fd);
}
static void im_grab_key(void *data,
		struct zwp_input_method_keyboard_grab_v2 *g, uint32_t serial,
		uint32_t time, uint32_t key, uint32_t state) {
	(void)g; (void)serial; (void)time; (void)state;
	struct test_im_grab_state *st = data;
	st->key_events++;
	st->last_key = key;
}
static void im_grab_modifiers(void *data,
		struct zwp_input_method_keyboard_grab_v2 *g, uint32_t serial,
		uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp) {
	(void)g; (void)serial; (void)dep; (void)lat; (void)lock; (void)grp;
	((struct test_im_grab_state *)data)->modifiers++;
}
static void im_grab_repeat(void *data,
		struct zwp_input_method_keyboard_grab_v2 *g, int32_t rate,
		int32_t delay) {
	(void)g;
	((struct test_im_grab_state *)data)->repeat = rate > 0 && delay > 0;
}
static const struct zwp_input_method_keyboard_grab_v2_listener im_grab_listener = {
	.keymap = im_grab_keymap,
	.key = im_grab_key,
	.modifiers = im_grab_modifiers,
	.repeat_info = im_grab_repeat,
};

static void registry_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	struct test_client *client = data;
	if (tp_security_classify_global(interface) == TP_GLOBAL_UNKNOWN) {
		fprintf(stderr, "unclassified global advertised: %s\n", interface);
		client->unclassified_globals++;
	}
	if (!strcmp(interface, wl_compositor_interface.name))
		client->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	else if (!strcmp(interface, wl_data_device_manager_interface.name))
		client->data_device_mgr = wl_registry_bind(registry, name,
			&wl_data_device_manager_interface, version < 3 ? version : 3);
	else if (!strcmp(interface, wl_shm_interface.name))
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, wl_output_interface.name)) {
		struct wl_output *out = wl_registry_bind(registry, name,
			&wl_output_interface, version < 3 ? version : 3);
		if (!client->output)
			client->output = out;
		if (client->output_count < 8)
			client->outputs[client->output_count++] = out;
	}
	else if (!strcmp(interface, wl_seat_interface.name)) {
		client->seat = wl_registry_bind(registry, name, &wl_seat_interface,
			version < 5 ? version : 5);
		wl_seat_add_listener(client->seat, &seat_listener, client);
	} else if (!strcmp(interface, xdg_wm_base_interface.name)) {
		/* Version 3 for xdg_popup.reposition. Version 4 would add
		 * toplevel events these listeners do not handle. */
		client->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version < 3 ? version : 3);
		xdg_wm_base_add_listener(client->wm_base, &wm_listener, client);
	} else if (!strcmp(interface, zwlr_layer_shell_v1_interface.name)) {
		client->layer_shell_name = name;
		client->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
	} else if (!strcmp(interface, wp_security_context_manager_v1_interface.name)) {
		client->security_context_mgr = wl_registry_bind(registry, name,
			&wp_security_context_manager_v1_interface, 1);
	} else if (!strcmp(interface, "wp_viewporter")) {
		client->has_viewporter = true;
		client->viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
	} else if (!strcmp(interface, "wp_fractional_scale_manager_v1")) {
		client->has_fractional_scale = true;
	} else if (!strcmp(interface, "wp_presentation")) {
		client->has_presentation = true;
	} else if (!strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
		client->has_wlr_foreign_toplevel = true;
		client->wlr_ft_mgr = wl_registry_bind(registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface,
			version < 3 ? version : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(
			client->wlr_ft_mgr, &ft_wlr_mgr_listener, client);
	} else if (!strcmp(interface, ext_foreign_toplevel_list_v1_interface.name)) {
		client->has_ext_foreign_toplevel = true;
		client->ext_ft_list = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(
			client->ext_ft_list, &ft_ext_list_listener, client);
	} else if (!strcmp(interface, ext_workspace_manager_v1_interface.name)) {
		client->has_ext_workspace = true;
		client->ws_mgr = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface, 1);
		ext_workspace_manager_v1_add_listener(
			client->ws_mgr, &ws_mgr_listener, client);
	} else if (!strcmp(interface, ext_session_lock_manager_v1_interface.name)) {
		client->has_ext_session_lock = true;
		client->lock_mgr_name = name;
		client->lock_mgr = wl_registry_bind(registry, name,
			&ext_session_lock_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_idle_notifier_v1_interface.name)) {
		client->has_idle_notify = true;
		client->idle_notifier = wl_registry_bind(registry, name,
			&ext_idle_notifier_v1_interface, 1);
	} else if (!strcmp(interface, zwp_idle_inhibit_manager_v1_interface.name)) {
		client->has_idle_inhibit = true;
		client->idle_inhibit_mgr = wl_registry_bind(registry, name,
			&zwp_idle_inhibit_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name)) {
		client->has_shortcuts_inhibit = true;
		client->shortcuts_inhibit_mgr = wl_registry_bind(registry, name,
			&zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwlr_output_power_manager_v1_interface.name)) {
		client->has_output_power = true;
		client->output_power_mgr = wl_registry_bind(registry, name,
			&zwlr_output_power_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwlr_screencopy_manager_v1_interface.name)) {
		client->has_screencopy = true;
		client->screencopy_mgr_name = name;
		client->screencopy_mgr = wl_registry_bind(registry, name,
			&zwlr_screencopy_manager_v1_interface,
			version < 3 ? version : 3);
	} else if (!strcmp(interface, ext_image_copy_capture_manager_v1_interface.name)) {
		client->has_image_copy = true;
		client->image_copy_mgr = wl_registry_bind(registry, name,
			&ext_image_copy_capture_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_output_image_capture_source_manager_v1_interface.name)) {
		client->has_output_capture_src = true;
		client->output_src_mgr = wl_registry_bind(registry, name,
			&ext_output_image_capture_source_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name)) {
		client->has_toplevel_capture_src = true;
		client->toplevel_src_mgr = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwlr_output_manager_v1_interface.name)) {
		client->has_output_mgmt = true;
		client->output_mgr_name = name;
		client->output_mgr = wl_registry_bind(registry, name,
			&zwlr_output_manager_v1_interface, version < 4 ? version : 4);
	} else if (!strcmp(interface, zwlr_gamma_control_manager_v1_interface.name)) {
		client->has_gamma_control = true;
		client->gamma_mgr = wl_registry_bind(registry, name,
			&zwlr_gamma_control_manager_v1_interface, 1);
	} else if (!strcmp(interface, wp_cursor_shape_manager_v1_interface.name)) {
		client->has_cursor_shape = true;
		client->cursor_shape_mgr = wl_registry_bind(registry, name,
			&wp_cursor_shape_manager_v1_interface, 1);
	} else if (!strcmp(interface, zxdg_output_manager_v1_interface.name)) {
		client->has_xdg_output = true;
		client->xdg_output_mgr = wl_registry_bind(registry, name,
			&zxdg_output_manager_v1_interface, version < 3 ? version : 3);
	} else if (!strcmp(interface, zwp_text_input_manager_v3_interface.name)) {
		client->has_text_input = true;
		client->text_input_mgr = wl_registry_bind(registry, name,
			&zwp_text_input_manager_v3_interface, 1);
	} else if (!strcmp(interface, zwp_input_method_manager_v2_interface.name)) {
		client->has_input_method = true;
		client->input_method_mgr = wl_registry_bind(registry, name,
			&zwp_input_method_manager_v2_interface, 1);
	} else if (!strcmp(interface, xdg_activation_v1_interface.name)) {
		client->has_xdg_activation = true;
		client->xdg_activation = wl_registry_bind(registry, name,
			&xdg_activation_v1_interface, 1);
	} else if (!strcmp(interface, zwp_primary_selection_device_manager_v1_interface.name)) {
		client->has_primary_selection = true;
		client->primary_selection_mgr = wl_registry_bind(registry, name,
			&zwp_primary_selection_device_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwlr_data_control_manager_v1_interface.name)) {
		client->has_wlr_data_control = true;
		client->wlr_data_control_mgr = wl_registry_bind(registry, name,
			&zwlr_data_control_manager_v1_interface, version < 2 ? version : 2);
	} else if (!strcmp(interface, ext_data_control_manager_v1_interface.name)) {
		client->has_ext_data_control = true;
		client->ext_data_control_mgr = wl_registry_bind(registry, name,
			&ext_data_control_manager_v1_interface, 1);
	} else if (!strcmp(interface, zxdg_decoration_manager_v1_interface.name)) {
		client->has_xdg_decoration = true;
		client->xdg_decoration_mgr = wl_registry_bind(registry, name,
			&zxdg_decoration_manager_v1_interface, 1);
	}
}

static void registry_remove(void *data, struct wl_registry *registry,
		uint32_t name) {}
static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_remove,
};

bool ih_globals_ready(struct test_client *client) {
	return client->compositor && client->shm && client->seat && client->wm_base &&
		client->layer_shell && client->keyboard && client->pointer &&
		client->has_viewporter && client->has_fractional_scale;
}

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *ls,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct test_layer *l = data;
	l->width = width;
	l->height = height;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if (l->configured && !l->viewport)
		return;
	if (!l->configured) {
		l->configured = true;
		wl_surface_attach(l->surface, l->client->buffer, 0, 0);
		wl_surface_damage(l->surface, 0, 0, 2, 2);
		}
	if (l->viewport)
		wp_viewport_set_destination(l->viewport, width, height);
	wl_surface_commit(l->surface);
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	((struct test_layer *)data)->closed = true;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = layer_closed,
};

void create_layer_on(struct test_client *client, struct test_layer *l,
		struct wl_output *output, uint32_t layer, uint32_t anchor, uint32_t w, uint32_t h,
		int32_t excl, uint32_t kb) {
	memset(l, 0, sizeof(*l));
	l->client = client;
	l->surface = wl_compositor_create_surface(client->compositor);
	l->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		client->layer_shell, l->surface, output, layer, "test-panel");
	zwlr_layer_surface_v1_add_listener(l->layer_surface, &layer_listener, l);
	zwlr_layer_surface_v1_set_anchor(l->layer_surface, anchor);
	zwlr_layer_surface_v1_set_size(l->layer_surface, w, h);
	zwlr_layer_surface_v1_set_exclusive_zone(l->layer_surface, excl);
	zwlr_layer_surface_v1_set_keyboard_interactivity(l->layer_surface, kb);
	wl_surface_commit(l->surface);
}

void ih_client_layer_set_keyboard(void *layer, uint32_t kb) {
	zwlr_layer_surface_v1_set_keyboard_interactivity(layer, kb);
}

void create_layer(struct test_client *client, struct test_layer *l,
		uint32_t layer, uint32_t anchor, uint32_t w, uint32_t h,
		int32_t excl, uint32_t kb) {
	create_layer_on(client, l, NULL, layer, anchor, w, h, excl, kb);
}

void destroy_layer(struct test_layer *l) {
	if (l->viewport)
		wp_viewport_destroy(l->viewport);
	if (l->layer_surface)
		zwlr_layer_surface_v1_destroy(l->layer_surface);
	if (l->surface)
		wl_surface_destroy(l->surface);
	memset(l, 0, sizeof(*l));
}


static void popup_xdg_configure(void *data, struct xdg_surface *surface,
		uint32_t serial) {
	struct test_popup *p = data;
	xdg_surface_ack_configure(surface, serial);
	if (!p->configured) {
		p->configured = true;
		wl_surface_attach(p->surface, p->client->buffer, 0, 0);
		wl_surface_damage(p->surface, 0, 0, 2, 2);
		wl_surface_commit(p->surface);
	}
}

static const struct xdg_surface_listener popup_surface_listener = {
	.configure = popup_xdg_configure,
};

static void popup_configure(void *data, struct xdg_popup *popup,
		int32_t x, int32_t y, int32_t w, int32_t h) {
	struct test_popup *p = data;
	p->x = x;
	p->y = y;
	p->w = w;
	p->h = h;
}
static void popup_done(void *data, struct xdg_popup *popup) {}

static void popup_repositioned(void *data, struct xdg_popup *popup,
		uint32_t token) {
	((struct test_popup *)data)->repositioned = token;
}

static const struct xdg_popup_listener popup_listener = {
	.configure = popup_configure,
	.popup_done = popup_done,
	.repositioned = popup_repositioned,
};

/* A blank w x h buffer, for a window with a real size (the shared buffer
 * is 2x2, below TP_FLOAT_MIN_W/H). */
struct wl_buffer *create_sized_buffer_fmt(struct test_client *client,
		int32_t w, int32_t h, uint32_t format) {
	static unsigned int seq = 0;
	char name[64];
	snprintf(name, sizeof(name), "/tam-pane-test-%ld-%u-%dx%d", (long)getpid(),
		++seq, w, h);
	int fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
	if (fd < 0) return NULL;
	shm_unlink(name);
	int32_t size = w * h * 4;
	if (ftruncate(fd, size) < 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	memset(data, 0xff, (size_t)size);
	munmap(data, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, fd, size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4,
		format);
	wl_shm_pool_destroy(pool);
	close(fd); /* libwayland sent a duplicate */
	return b;
}

struct wl_buffer *create_sized_buffer(struct test_client *client,
		int32_t w, int32_t h) {
	return create_sized_buffer_fmt(client, w, h, WL_SHM_FORMAT_ARGB8888);
}

int create_shm_buffer(struct test_client *client) {
	char name[64];
	snprintf(name, sizeof(name), "/tam-pane-test-%ld", (long)getpid());
	client->shm_fd = shm_open(name, O_CREAT | O_EXCL | O_RDWR, 0600);
	if (client->shm_fd < 0) return -1;
	shm_unlink(name);
	if (ftruncate(client->shm_fd, 16) < 0) return -1;
	client->shm_data = mmap(NULL, 16, PROT_READ | PROT_WRITE, MAP_SHARED,
		client->shm_fd, 0);
	if (client->shm_data == MAP_FAILED) return -1;
	memset(client->shm_data, 0xff, 16);
	struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, client->shm_fd, 16);
	client->buffer = wl_shm_pool_create_buffer(pool, 0, 2, 2, 8,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	return client->buffer ? 0 : -1;
}

/* Create a toplevel and make its first commit. With fullscreen set, it
 * asks for fullscreen before that commit, as programs that start
 * fullscreen do. */
void configure_window_full(struct test_client *client,
		struct test_window *window, const char *app_id, const char *title,
		bool fullscreen) {
	*window = (struct test_window){ .client = client };
	window->surface = wl_compositor_create_surface(client->compositor);
	window->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		window->surface);
	xdg_surface_add_listener(window->xdg_surface, &surface_listener, window);
	wl_surface_add_listener(window->surface, &window_surface_listener, window);
	window->toplevel = xdg_surface_get_toplevel(window->xdg_surface);
	xdg_toplevel_add_listener(window->toplevel, &toplevel_listener, window);
	snprintf(window->title, sizeof(window->title), "%s", title);
	xdg_toplevel_set_title(window->toplevel, title);
	xdg_toplevel_set_app_id(window->toplevel, app_id);
	if (fullscreen) xdg_toplevel_set_fullscreen(window->toplevel, NULL);
	wl_surface_commit(window->surface);
}

void configure_window_app(struct test_client *client,
		struct test_window *window, const char *app_id, const char *title) {
	configure_window_full(client, window, app_id, title, false);
}

void configure_window(struct test_client *client,
		struct test_window *window, const char *title) {
	configure_window_app(client, window, "tam-pane-test", title);
}

/* A client paced like Chromium and Electron: after mapping with a pre-tile
 * buffer it draws (and acks) only inside a frame callback, and acks only
 * the newest configure. Before 0.7.40 the deferred content surface got no
 * frame callbacks, so such a client never acked and only the empty fill
 * showed. */

static void paced_frame_done(void *data, struct wl_callback *cb,
		uint32_t time);

static const struct wl_callback_listener paced_frame_listener = {
	.done = paced_frame_done,
};

void paced_draw(struct paced_window *pw, int32_t w, int32_t h) {
	struct wl_buffer *b = NULL;
	if (pw->nbuffers < sizeof(pw->buffers) / sizeof(pw->buffers[0])) {
		b = create_sized_buffer(pw->client, w, h);
		if (b)
			pw->buffers[pw->nbuffers++] = b;
	}
	if (!b)
		b = pw->client->buffer;
	wl_surface_attach(pw->surface, b, 0, 0);
	wl_surface_damage(pw->surface, 0, 0, w, h);
	struct wl_callback *cb = wl_surface_frame(pw->surface);
	wl_callback_add_listener(cb, &paced_frame_listener, pw);
	pw->frame_pending = true;
	wl_surface_commit(pw->surface);
}

static void paced_frame_done(void *data, struct wl_callback *cb,
		uint32_t time) {
	(void)time;
	struct paced_window *pw = data;
	wl_callback_destroy(cb);
	pw->frame_pending = false;
	pw->frames++;
	if (pw->hold) {
		/* Keep asking for frames, as an animating client would. */
		struct wl_callback *next = wl_surface_frame(pw->surface);
		wl_callback_add_listener(next, &paced_frame_listener, pw);
		pw->frame_pending = true;
		wl_surface_commit(pw->surface);
		return;
	}
	if (!pw->pending_serial)
		return;
	xdg_surface_ack_configure(pw->xdg_surface, pw->pending_serial);
	pw->pending_serial = 0;
	paced_draw(pw, pw->width > 0 ? pw->width : 64,
		pw->height > 0 ? pw->height : 48);
}

static void paced_configure(void *data, struct xdg_surface *surface,
		uint32_t serial) {
	struct paced_window *pw = data;
	if (!pw->mapped) {
		/* First configure: map with a pre-tile buffer, like Chromium. */
		xdg_surface_ack_configure(surface, serial);
		pw->mapped = true;
		paced_draw(pw, 64, 48);
		return;
	}
	pw->pending_serial = serial; /* newest wins; acked on next frame */
	pw->configures++;
}

static void paced_toplevel_configure(void *data, struct xdg_toplevel *top,
		int32_t width, int32_t height, struct wl_array *states) {
	(void)top;
	(void)states;
	struct paced_window *pw = data;
	if (width > 0)
		pw->width = width;
	if (height > 0)
		pw->height = height;
}

static void paced_close(void *data, struct xdg_toplevel *top) {
	(void)data;
	(void)top;
}

static const struct xdg_surface_listener paced_surface_listener = {
	.configure = paced_configure,
};

static const struct xdg_toplevel_listener paced_toplevel_listener = {
	.configure = paced_toplevel_configure,
	.close = paced_close,
};

void destroy_window(struct test_window *window) {
	if (window->toplevel) xdg_toplevel_destroy(window->toplevel);
	if (window->xdg_surface) xdg_surface_destroy(window->xdg_surface);
	if (window->surface) wl_surface_destroy(window->surface);
	window->toplevel = NULL;
	window->xdg_surface = NULL;
	window->surface = NULL;
}

struct wl_buffer *native_pixels(struct test_client *client, int width,
	int height, int stride, uint32_t format, uint32_t color, uint32_t **mapping) {
	int fd = memfd_create("native-scene-pixels", MFD_CLOEXEC);
	assert(fd >= 0);
	size_t size = (size_t)stride * height;
	assert(ftruncate(fd, size) == 0);
	uint32_t *pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	assert(pixels != MAP_FAILED);
	for (size_t i = 0; i < size / sizeof(*pixels); i++)
		pixels[i] = color;
	struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, fd, size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		stride, format);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (mapping)
		*mapping = pixels;
	else
		munmap(pixels, size);
	return buffer;
}

static void native_registry(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version) {
	struct test_client *client = data;
	if (!strcmp(interface, wl_shm_interface.name))
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, wl_data_device_manager_interface.name))
		client->data_device_mgr = wl_registry_bind(registry, name, &wl_data_device_manager_interface, 3);
	else if (!strcmp(interface, zwp_primary_selection_device_manager_v1_interface.name))
		client->primary_selection_mgr = wl_registry_bind(registry, name,
			&zwp_primary_selection_device_manager_v1_interface, 1);
	else if (!strcmp(interface, zwlr_data_control_manager_v1_interface.name))
		client->wlr_data_control_mgr = wl_registry_bind(registry, name,
			&zwlr_data_control_manager_v1_interface, 2);
	else if (!strcmp(interface, ext_data_control_manager_v1_interface.name))
		client->ext_data_control_mgr = wl_registry_bind(registry, name,
			&ext_data_control_manager_v1_interface, 1);
	else if (!strcmp(interface, zwp_text_input_manager_v3_interface.name))
		client->text_input_mgr = wl_registry_bind(registry, name,
			&zwp_text_input_manager_v3_interface, 1);
	else if (!strcmp(interface, zwp_input_method_manager_v2_interface.name))
		client->input_method_mgr = wl_registry_bind(registry, name,
			&zwp_input_method_manager_v2_interface, 1);
	else if (!strcmp(interface, wp_presentation_interface.name))
		client->presentation = wl_registry_bind(registry, name, &wp_presentation_interface, version);
	else if (!strcmp(interface, ext_session_lock_manager_v1_interface.name))
		client->lock_mgr = wl_registry_bind(registry, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(interface, ext_idle_notifier_v1_interface.name))
		client->idle_notifier = wl_registry_bind(registry, name, &ext_idle_notifier_v1_interface, version);
	else if (!strcmp(interface, zwp_idle_inhibit_manager_v1_interface.name))
		client->idle_inhibit_mgr = wl_registry_bind(registry, name, &zwp_idle_inhibit_manager_v1_interface, 1);
	else if (!strcmp(interface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name))
		client->shortcuts_inhibit_mgr = wl_registry_bind(registry, name,
			&zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1);
	else if (!strcmp(interface, wp_fractional_scale_manager_v1_interface.name))
		client->fractional_manager = wl_registry_bind(registry, name,
			&wp_fractional_scale_manager_v1_interface, 1);
	else if (!strcmp(interface, wl_output_interface.name)) {
		if (client->output_count < sizeof(client->outputs) / sizeof(client->outputs[0])) {
			struct wl_output *output = wl_registry_bind(registry, name, &wl_output_interface, 1);
			client->outputs[client->output_count++] = output;
			if (!client->output)
				client->output = output;
		}
	} else if (!strcmp(interface, wl_seat_interface.name)) {
		client->seat = wl_registry_bind(registry, name, &wl_seat_interface, version < 9 ? version : 9);
		wl_seat_add_listener(client->seat, &seat_listener, client);
	} else if (!strcmp(interface, wl_compositor_interface.name))
		client->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 6 ? version : 6);
	else if (!strcmp(interface, wl_subcompositor_interface.name))
		client->subcompositor_name = name;
	else if (!strcmp(interface, xdg_wm_base_interface.name)) {
		client->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 3);
		xdg_wm_base_add_listener(client->wm_base, &wm_listener, client);
	} else if (!strcmp(interface, zwlr_layer_shell_v1_interface.name)) {
		client->layer_shell = wl_registry_bind(registry, name, &zwlr_layer_shell_v1_interface, 4);
	} else if (!strcmp(interface, zwlr_screencopy_manager_v1_interface.name)) {
		client->has_screencopy = true;
		client->screencopy_mgr = wl_registry_bind(registry, name,
			&zwlr_screencopy_manager_v1_interface, 3);
	} else if (!strcmp(interface, ext_image_copy_capture_manager_v1_interface.name)) {
		client->has_image_copy = true;
		client->image_copy_mgr = wl_registry_bind(registry, name,
			&ext_image_copy_capture_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_output_image_capture_source_manager_v1_interface.name)) {
		client->has_output_capture_src = true;
		client->output_src_mgr = wl_registry_bind(registry, name,
			&ext_output_image_capture_source_manager_v1_interface, 1);
	} else if (!strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name)) {
		client->has_toplevel_capture_src = true;
		client->toplevel_src_mgr = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwp_linux_dmabuf_v1_interface.name)) {
		client->linux_dmabuf = wl_registry_bind(registry, name,
			&zwp_linux_dmabuf_v1_interface, version < 4 ? version : 4);
	} else if (!strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
		client->has_wlr_foreign_toplevel = true;
		client->wlr_ft_mgr = wl_registry_bind(registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface, version < 3 ? version : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(
			client->wlr_ft_mgr, &ft_wlr_mgr_listener, client);
	} else if (!strcmp(interface, ext_foreign_toplevel_list_v1_interface.name)) {
		client->has_ext_foreign_toplevel = true;
		client->ext_ft_list = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(
			client->ext_ft_list, &ft_ext_list_listener, client);
	} else if (!strcmp(interface, ext_workspace_manager_v1_interface.name)) {
		client->has_ext_workspace = true;
		client->ws_mgr = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface, 1);
		ext_workspace_manager_v1_add_listener(
			client->ws_mgr, &ws_mgr_listener, client);
	} else if (!strcmp(interface, zwlr_output_manager_v1_interface.name)) {
		client->has_output_mgmt = true;
		client->output_mgr_name = name;
		client->output_mgr = wl_registry_bind(registry, name,
			&zwlr_output_manager_v1_interface, version < 4 ? version : 4);
	} else if (!strcmp(interface, zwlr_output_power_manager_v1_interface.name)) {
		client->has_output_power = true;
		client->output_power_mgr = wl_registry_bind(registry, name,
			&zwlr_output_power_manager_v1_interface, 1);
	} else if (!strcmp(interface, zwlr_gamma_control_manager_v1_interface.name)) {
		client->has_gamma_control = true;
		client->gamma_mgr = wl_registry_bind(registry, name,
			&zwlr_gamma_control_manager_v1_interface, 1);
	}
}

static void native_global_remove(void *data, struct wl_registry *registry, uint32_t name) {}

static const struct wl_registry_listener native_registry_listener = {
	.global = native_registry, .global_remove = native_global_remove,
};

void ih_client_disconnect(struct test_client *client) {
	struct wl_proxy *globals[] = {
		(struct wl_proxy *)client->registry, (struct wl_proxy *)client->shm,
		(struct wl_proxy *)client->compositor, (struct wl_proxy *)client->wm_base,
		(struct wl_proxy *)client->layer_shell, (struct wl_proxy *)client->seat,
		(struct wl_proxy *)client->keyboard, (struct wl_proxy *)client->pointer,
		(struct wl_proxy *)client->screencopy_mgr, (struct wl_proxy *)client->image_copy_mgr,
		(struct wl_proxy *)client->output_src_mgr, (struct wl_proxy *)client->toplevel_src_mgr,
		(struct wl_proxy *)client->linux_dmabuf, (struct wl_proxy *)client->fractional_manager,
		(struct wl_proxy *)client->presentation, (struct wl_proxy *)client->lock_mgr,
		(struct wl_proxy *)client->idle_notifier, (struct wl_proxy *)client->idle_inhibit_mgr,
		(struct wl_proxy *)client->shortcuts_inhibit_mgr,
		(struct wl_proxy *)client->data_device_mgr, (struct wl_proxy *)client->primary_selection_mgr,
		(struct wl_proxy *)client->wlr_data_control_mgr, (struct wl_proxy *)client->ext_data_control_mgr,
		(struct wl_proxy *)client->wlr_ft_mgr, (struct wl_proxy *)client->ext_ft_list,
		(struct wl_proxy *)client->ws_mgr, (struct wl_proxy *)client->output_mgr,
		(struct wl_proxy *)client->output_power_mgr, (struct wl_proxy *)client->gamma_mgr,
		(struct wl_proxy *)client->text_input_mgr, (struct wl_proxy *)client->input_method_mgr,
	};
	for (size_t i = 0; i < sizeof(globals) / sizeof(globals[0]); i++)
		if (globals[i])
			wl_proxy_destroy(globals[i]);
	for (size_t i = 0; i < client->output_count; i++)
		wl_proxy_destroy((struct wl_proxy *)client->outputs[i]);
	wl_display_disconnect(client->display);
}

void native_set_buffer(struct wl_surface *surface, struct wl_buffer *buffer) {
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(surface);
}

void native_popup(struct test_client *client, struct test_popup *popup,
	struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer, int offset) {
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(client->wm_base);
	xdg_positioner_set_size(pos, 16, 16);
	xdg_positioner_set_anchor_rect(pos, offset, offset, 1, 1);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	popup->client = client;
	popup->surface = wl_compositor_create_surface(client->compositor);
	popup->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base, popup->surface);
	xdg_surface_add_listener(popup->xdg_surface, &popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &popup_listener, popup);
	if (layer)
		zwlr_layer_surface_v1_get_popup(layer, popup->popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup->surface);
}

void native_popup_destroy(struct test_popup *popup) {
	xdg_popup_destroy(popup->popup);
	xdg_surface_destroy(popup->xdg_surface);
	wl_surface_destroy(popup->surface);
}


static void native_enter(void *data, struct wl_surface *surface, struct wl_output *output) {
	((struct native_membership *)data)->entered++;
}

static void native_leave(void *data, struct wl_surface *surface, struct wl_output *output) {
	((struct native_membership *)data)->left++;
}

static void native_scale(void *data, struct wl_surface *surface, int32_t scale) {
	struct native_membership *membership = data;
	membership->scale = scale;
	if (membership->before_configure && !membership->before_configure->configured)
		membership->early_scale = true;
}

static void native_fractional_scale(void *data, struct wp_fractional_scale_v1 *object,
	uint32_t scale) {
	*(uint32_t *)data = scale;
}

static const struct wp_fractional_scale_v1_listener native_fractional_listener = {
	.preferred_scale = native_fractional_scale,
};

static void native_transform(void *data, struct wl_surface *surface, uint32_t transform) {}

static const struct wl_surface_listener native_membership_listener = {
	.enter = native_enter, .leave = native_leave,
	.preferred_buffer_scale = native_scale, .preferred_buffer_transform = native_transform,
};
static void native_data_mime(void *data, struct wl_data_offer *offer, const char *mime) {}
static void native_data_action(void *data, struct wl_data_offer *offer, uint32_t action) {}
static const struct wl_data_offer_listener native_data_offer_events = {
	native_data_mime, native_data_action, native_data_action,
};
static void native_data_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
	struct native_data_client *client = data;
	assert(client->count < sizeof(client->offers) / sizeof(client->offers[0]));
	client->offers[client->count++] = offer;
	wl_data_offer_add_listener(offer, &native_data_offer_events, NULL);
}
static void native_data_enter(void *data, struct wl_data_device *device, uint32_t serial,
	struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *offer) {
	struct native_data_client *client = data;
	client->target = surface;
	client->drag = offer;
	client->enters++;
	if (offer) {
		wl_data_offer_accept(offer, serial, "text/plain");
		wl_data_offer_set_actions(offer, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
			WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	}
}
static void native_data_leave(void *data, struct wl_data_device *device) {
	((struct native_data_client *)data)->leaves++;
}
static void native_data_motion(void *data, struct wl_data_device *device,
	uint32_t time, wl_fixed_t x, wl_fixed_t y) {
	((struct native_data_client *)data)->motions++;
}
static void native_data_drop(void *data, struct wl_data_device *device) {
	((struct native_data_client *)data)->drops++;
}
static void native_data_selection(void *data, struct wl_data_device *device,
	struct wl_data_offer *offer) {
	((struct native_data_client *)data)->selection = offer;
}
static const struct wl_data_device_listener native_data_device_events = {
	native_data_offer, native_data_enter, native_data_leave, native_data_motion,
	native_data_drop, native_data_selection,
};

void native_source_target(void *data, struct wl_data_source *source, const char *mime) {}
void native_source_send(void *data, struct wl_data_source *source,
	const char *mime, int32_t fd) {
	assert(!strcmp(mime, "text/plain") && write(fd, "clip-ok", 7) == 7);
	close(fd);
}
void native_source_cancel(void *data, struct wl_data_source *source) {
	((struct native_data_client *)data)->cancelled++;
}
void native_source_drop(void *data, struct wl_data_source *source) {}
void native_source_finish(void *data, struct wl_data_source *source) {
	((struct native_data_client *)data)->finished++;
}
void native_source_action(void *data, struct wl_data_source *source, uint32_t action) {}
static const struct wl_data_source_listener native_data_source_events = {
	native_source_target, native_source_send, native_source_cancel, native_source_drop,
	native_source_finish, native_source_action,
};

struct wl_data_source *native_source(struct test_client *client,
	struct native_data_client *events, bool drag) {
	struct wl_data_source *source = wl_data_device_manager_create_data_source(client->data_device_mgr);
	wl_data_source_add_listener(source, &native_data_source_events, events);
	wl_data_source_offer(source, "text/plain");
	if (drag)
		wl_data_source_set_actions(source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
	return source;
}

static void native_primary_mime(void *data,
	struct zwp_primary_selection_offer_v1 *offer, const char *mime) {
	assert(!strcmp(mime, "text/plain"));
}
static const struct zwp_primary_selection_offer_v1_listener native_primary_offer_events = {
	.offer = native_primary_mime,
};
static void native_primary_offer(void *data, struct zwp_primary_selection_device_v1 *device,
	struct zwp_primary_selection_offer_v1 *offer) {
	zwp_primary_selection_offer_v1_add_listener(offer, &native_primary_offer_events, NULL);
}
static void native_primary_selection(void *data, struct zwp_primary_selection_device_v1 *device,
	struct zwp_primary_selection_offer_v1 *offer) {
	struct zwp_primary_selection_offer_v1 **previous = data;
	if (*previous)
		zwp_primary_selection_offer_v1_destroy(*previous);
	*previous = offer;
}
static const struct zwp_primary_selection_device_v1_listener native_primary_events = {
	.data_offer = native_primary_offer, .selection = native_primary_selection,
};

static int open_render_node(void) {
	glob_t nodes = {0};
	int fd = -1;
	if (glob("/dev/dri/renderD*", 0, NULL, &nodes) == 0)
		for (size_t i = 0; i < nodes.gl_pathc && fd < 0; i++)
			fd = open(nodes.gl_pathv[i], O_RDWR | O_CLOEXEC);
	globfree(&nodes);
	return fd;
}

struct wl_buffer *native_dmabuf_buffer(struct test_client *client, int width,
	int height, struct gbm_device **out_gbm, struct gbm_bo **out_bo) {
	int fd = open_render_node();
	assert(fd >= 0 && client->linux_dmabuf);
	struct gbm_device *gbm = gbm_create_device(fd);
	assert(gbm);
	struct gbm_bo *bo = gbm_bo_create(gbm, (uint32_t)width, (uint32_t)height,
		GBM_FORMAT_XRGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
	assert(bo);
	int bo_fd = gbm_bo_get_fd(bo);
	assert(bo_fd >= 0);
	uint32_t stride = gbm_bo_get_stride(bo);
	uint64_t modifier = gbm_bo_get_modifier(bo);
	struct zwp_linux_buffer_params_v1 *params =
		zwp_linux_dmabuf_v1_create_params(client->linux_dmabuf);
	zwp_linux_buffer_params_v1_add(params, bo_fd, 0, 0, stride,
		(uint32_t)(modifier >> 32), (uint32_t)modifier);
	struct wl_buffer *buffer = zwp_linux_buffer_params_v1_create_immed(params,
		width, height, DRM_FORMAT_XRGB8888, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(bo_fd);
	close(fd);
	*out_gbm = gbm;
	*out_bo = bo;
	return buffer;
}
int ih_probe_launched_wayland_peer(const char *role, const char *result) {
	struct test_client peer = {0};
	peer.display = wl_display_connect(NULL);
	if (!peer.display)
		return 1;
	peer.registry = wl_display_get_registry(peer.display);
	wl_registry_add_listener(peer.registry, &native_registry_listener, &peer);
	bool locker = !strcmp(role, "locker");
	bool ok = wl_display_roundtrip(peer.display) >= 0 &&
		!!peer.lock_mgr == locker && !!peer.screencopy_mgr == !locker;
	ih_client_disconnect(&peer);
	FILE *file = fopen(result, "w");
	if (!file)
		return 1;
	fputs(ok ? "pass\n" : "fail\n", file);
	return fclose(file) != 0 || !ok;
}


bool ih_client_flush(struct test_client *client) {
	return wl_display_flush(client->display) >= 0;
}

bool ih_client_poll(struct test_client *client) {
	/* Nonblocking only: wl_display_dispatch can block forever when the
	 * server floods frame callbacks (headless outputs have no vsync
	 * pacing), because the queue never stays empty. */
	while (wl_display_prepare_read(client->display) != 0) {
		if (wl_display_dispatch_pending(client->display) < 0)
			return false;
	}
	struct pollfd pfd = { .fd = wl_display_get_fd(client->display), .events = POLLIN };
	int ready = poll(&pfd, 1, 2);
	bool ok = true;
	if (ready > 0 && (pfd.revents & POLLIN)) {
		wl_display_read_events(client->display);
		ok = wl_display_dispatch_pending(client->display) >= 0;
	} else {
		wl_display_cancel_read(client->display);
		ok = wl_display_dispatch_pending(client->display) >= 0;
	}
	return ok;
}

bool ih_client_roundtrip(struct test_client *client) {
	return client && client->display && wl_display_roundtrip(client->display) >= 0;
}

bool ih_client_connect(struct test_client *client, const char *socket) {
	client->display = wl_display_connect(socket);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &registry_listener, client);
	return true;
}

bool ih_client_connect_fd(struct test_client *client, int fd) {
	client->display = wl_display_connect_to_fd(fd);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &registry_listener, client);
	return true;
}

bool ih_client_connect_native_fd(struct test_client *client, int fd) {
	client->display = wl_display_connect_to_fd(fd);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &native_registry_listener, client);
	return true;
}

bool ih_client_connect_native_socket(struct test_client *client, const char *socket) {
	client->display = wl_display_connect(socket);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &native_registry_listener, client);
	return true;
}

void ih_client_window_request_frame(struct test_window *window) {
	struct wl_callback *cb = wl_surface_frame(window->surface);
	wl_callback_add_listener(cb, &surface_frame_done_listener, NULL);
	wl_surface_commit(window->surface);
}

int ih_client_frame_done_count(void) {
	return surface_frame_done_count;
}

void ih_client_surface_attach(struct wl_surface *surface, struct wl_buffer *buffer,
	int32_t x, int32_t y) {
	wl_surface_attach(surface, buffer, x, y);
}

void ih_client_surface_commit(struct wl_surface *surface) {
	wl_surface_commit(surface);
}

void ih_client_surface_damage(struct wl_surface *surface, int32_t x, int32_t y, int32_t w, int32_t h) {
	wl_surface_damage(surface, x, y, w, h);
}

void ih_client_surface_damage_buffer(struct wl_surface *surface, int32_t x, int32_t y, int32_t w, int32_t h) {
	wl_surface_damage_buffer(surface, x, y, w, h);
}

void ih_client_surface_destroy(struct wl_surface *surface) {
	if (surface)
		wl_surface_destroy(surface);
}

void ih_client_surface_offset(struct wl_surface *surface, int32_t x, int32_t y) {
	wl_surface_offset(surface, x, y);
}

void ih_client_buffer_destroy(struct wl_buffer *buffer) {
	if (buffer)
		wl_buffer_destroy(buffer);
}

struct wl_surface *ih_client_create_surface(struct test_client *client) {
	return wl_compositor_create_surface(client->compositor);
}

void *ih_client_create_subsurface(struct test_client *client,
	struct wl_surface *child, struct wl_surface *parent) {
	if (!client->subcompositor) {
		assert(client->subcompositor_name);
		client->subcompositor = wl_registry_bind(client->registry,
			client->subcompositor_name, &wl_subcompositor_interface, 1);
		assert(client->subcompositor);
	}
	return wl_subcompositor_get_subsurface(client->subcompositor, child, parent);
}

void ih_client_subsurface_set_position(void *subsurface, int32_t x, int32_t y) {
	wl_subsurface_set_position(subsurface, x, y);
}

void ih_client_subsurface_set_desync(void *subsurface) {
	wl_subsurface_set_desync(subsurface);
}

void ih_client_subsurface_place_above(void *subsurface, void *sibling) {
	wl_subsurface_place_above(subsurface, sibling);
}

void ih_client_subsurface_place_below(void *subsurface, void *sibling) {
	wl_subsurface_place_below(subsurface, sibling);
}

void ih_client_subsurface_destroy(void *subsurface) {
	if (subsurface)
		wl_subsurface_destroy(subsurface);
}

void ih_client_membership_listen(struct test_window *window,
	struct native_membership *membership) {
	window->membership = membership;
}

void ih_client_membership_listen_surface(struct wl_surface *surface,
	struct native_membership *membership) {
	wl_surface_add_listener(surface, &native_membership_listener, membership);
}

void ih_client_display_disconnect(struct test_client *client) {
	if (client && client->display) {
		wl_display_disconnect(client->display);
		client->display = NULL;
	}
}

void ih_client_proxy_destroy(void *proxy) {
	if (proxy)
		wl_proxy_destroy(proxy);
}

struct wp_viewport *ih_client_get_viewport(struct test_client *client,
	struct wl_surface *surface) {
	return wp_viewporter_get_viewport(client->viewporter, surface);
}

static void ih_si_active(void *data, struct zwp_keyboard_shortcuts_inhibitor_v1 *inh) {
	(void)inh;
	struct test_shortcut_inhibit_state *st = data;
	st->active = true;
	st->active_count++;
}

static void ih_si_inactive(void *data, struct zwp_keyboard_shortcuts_inhibitor_v1 *inh) {
	(void)inh;
	struct test_shortcut_inhibit_state *st = data;
	st->active = false;
	st->inactive_count++;
}

static const struct zwp_keyboard_shortcuts_inhibitor_v1_listener ih_si_listener = {
	.active = ih_si_active,
	.inactive = ih_si_inactive,
};

void ih_client_shortcuts_inhibit_listen(void *inhibitor,
	struct test_shortcut_inhibit_state *st) {
	zwp_keyboard_shortcuts_inhibitor_v1_add_listener(inhibitor, &ih_si_listener, st);
}

static void ih_sync_done(void *data, struct wl_callback *cb, uint32_t time) {
	(void)time;
	struct ih_sync_state *st = data;
	st->done = true;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener ih_sync_listener = { .done = ih_sync_done };

void ih_client_sync_begin(struct test_client *client, struct ih_sync_state *st) {
	st->done = false;
	struct wl_callback *cb = wl_display_sync(client->display);
	wl_callback_add_listener(cb, &ih_sync_listener, st);
}

void *ih_client_screencopy_capture(struct test_client *client, bool cursor,
	struct test_screencopy_state *st) {
	struct zwlr_screencopy_frame_v1 *frame =
		zwlr_screencopy_manager_v1_capture_output(client->screencopy_mgr, cursor,
			client->output);
	zwlr_screencopy_frame_v1_add_listener(frame, &sc_frame_listener, st);
	return frame;
}

void ih_client_screencopy_copy(void *frame, struct wl_buffer *buffer) {
	zwlr_screencopy_frame_v1_copy(frame, buffer);
}

void ih_client_screencopy_destroy(void *frame) {
	if (frame)
		zwlr_screencopy_frame_v1_destroy(frame);
}

bool ih_shm_format_is_bgr(uint32_t format) {
	return format == WL_SHM_FORMAT_XBGR8888 || format == WL_SHM_FORMAT_ABGR8888;
}

struct wl_data_device *ih_client_data_device(struct test_client *client) {
	return wl_data_device_manager_get_data_device(client->data_device_mgr,
		client->seat);
}

void ih_client_data_device_start_drag(struct test_client *client,
	struct wl_data_source *source, struct wl_surface *origin,
	struct wl_surface *icon, uint32_t serial) {
	struct wl_data_device *device = ih_client_data_device(client);
	wl_data_device_start_drag(device, source, origin, icon, serial);
}

void ih_client_data_device_release(struct test_client *client) {
	struct wl_data_device *device = wl_data_device_manager_get_data_device(
		client->data_device_mgr, client->seat);
	wl_data_device_release(device);
}

void ih_client_pointer_set_cursor(struct test_client *client, uint32_t serial,
	struct wl_surface *surface, int32_t x, int32_t y) {
	wl_pointer_set_cursor(client->pointer, serial, surface, x, y);
}

static void ih_feedback_output(void *data, struct wp_presentation_feedback *feedback,
	struct wl_output *output) {
	(void)feedback;
	((struct native_feedback *)data)->output = output;
}

static void ih_feedback_presented(void *data, struct wp_presentation_feedback *feedback,
	uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec, uint32_t refresh,
	uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	(void)refresh;
	(void)seq_hi;
	(void)seq_lo;
	(void)flags;
	struct native_feedback *result = data;
	result->time = (struct timespec){
		.tv_sec = ((uint64_t)sec_hi << 32) | sec_lo, .tv_nsec = nsec,
	};
	result->presented++;
	wp_presentation_feedback_destroy(feedback);
}

static void ih_feedback_discarded(void *data, struct wp_presentation_feedback *feedback) {
	((struct native_feedback *)data)->discarded++;
	wp_presentation_feedback_destroy(feedback);
}

static const struct wp_presentation_feedback_listener ih_feedback_listener = {
	.sync_output = ih_feedback_output, .presented = ih_feedback_presented,
	.discarded = ih_feedback_discarded,
};

void ih_client_presentation_feedback(struct test_client *client,
	struct wl_surface *surface, struct native_feedback *feedback) {
	struct wp_presentation_feedback *fb =
		wp_presentation_feedback(client->presentation, surface);
	wp_presentation_feedback_add_listener(fb, &ih_feedback_listener, feedback);
}

void ih_client_viewport_set_destination(struct wp_viewport *viewport, int32_t w, int32_t h) {
	wp_viewport_set_destination(viewport, w, h);
}

void ih_client_viewport_destroy(struct wp_viewport *viewport) {
	if (viewport)
		wp_viewport_destroy(viewport);
}

void ih_client_create_popup(struct test_client *client, struct test_popup *popup,
	struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer,
	int32_t size, int32_t rect_x, int32_t rect_y, int32_t rect_w, int32_t rect_h) {
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(client->wm_base);
	xdg_positioner_set_size(pos, size, size);
	xdg_positioner_set_anchor_rect(pos, rect_x, rect_y, rect_w, rect_h);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	popup->client = client;
	popup->surface = wl_compositor_create_surface(client->compositor);
	popup->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base, popup->surface);
	xdg_surface_add_listener(popup->xdg_surface, &popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &popup_listener, popup);
	if (layer)
		zwlr_layer_surface_v1_get_popup(layer, popup->popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup->surface);
}

void ih_client_toplevel_destroy(struct xdg_toplevel *toplevel) {
	if (toplevel)
		xdg_toplevel_destroy(toplevel);
}

void ih_client_xdg_surface_destroy(struct xdg_surface *surface) {
	if (surface)
		xdg_surface_destroy(surface);
}

void ih_client_toplevel_set_title(struct xdg_toplevel *toplevel, const char *title) {
	xdg_toplevel_set_title(toplevel, title);
}

void *ih_client_fractional_scale(struct test_client *client, struct wl_surface *surface,
	uint32_t *fraction) {
	struct wp_fractional_scale_v1 *fs =
		wp_fractional_scale_manager_v1_get_fractional_scale(client->fractional_manager, surface);
	wp_fractional_scale_v1_add_listener(fs, &native_fractional_listener, fraction);
	return fs;
}

static void ih_lock_configure(void *data, struct ext_session_lock_surface_v1 *role,
	uint32_t serial, uint32_t width, uint32_t height) {
	struct test_lock_surf_state *state = data;
	ext_session_lock_surface_v1_ack_configure(role, serial);
	struct wl_buffer *white = native_pixels(state->client, width, height, width * 4,
		WL_SHM_FORMAT_XRGB8888, 0xffffffff, NULL);
	native_set_buffer(state->surface, white);
	wl_buffer_destroy(white);
	state->configured = true;
	state->width = width;
	state->height = height;
}

static const struct ext_session_lock_surface_v1_listener ih_lock_listener = {
	.configure = ih_lock_configure,
};

void *ih_client_session_lock(struct test_client *client, struct test_lock_state *state) {
	struct ext_session_lock_v1 *lock =
		ext_session_lock_manager_v1_lock(client->lock_mgr);
	ext_session_lock_v1_add_listener(lock, &lock_listener, state);
	return lock;
}

void *ih_client_session_lock_surface(void *lock, struct wl_surface *surface,
	struct wl_output *output, struct test_lock_surf_state *state) {
	struct ext_session_lock_surface_v1 *role =
		ext_session_lock_v1_get_lock_surface(lock, surface, output);
	ext_session_lock_surface_v1_add_listener(role, &ih_lock_listener, state);
	return role;
}

void ih_client_session_lock_destroy(void *lock) {
	if (lock)
		ext_session_lock_v1_destroy(lock);
}

void ih_client_session_lock_unlock_and_destroy(void *lock) {
	if (lock)
		ext_session_lock_v1_unlock_and_destroy(lock);
}

void *ih_client_idle_inhibit(struct test_client *client, struct wl_surface *surface) {
	return zwp_idle_inhibit_manager_v1_create_inhibitor(client->idle_inhibit_mgr, surface);
}

void *ih_client_idle_notification(struct test_client *client, uint32_t timeout,
	bool input, struct test_idle_state *state) {
	struct ext_idle_notification_v1 *notice = input ?
		ext_idle_notifier_v1_get_input_idle_notification(client->idle_notifier, timeout, client->seat) :
		ext_idle_notifier_v1_get_idle_notification(client->idle_notifier, timeout, client->seat);
	ext_idle_notification_v1_add_listener(notice, &idle_notif_listener, state);
	return notice;
}

void *ih_client_shortcuts_inhibit(struct test_client *client, struct wl_surface *surface) {
	return zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(
		client->shortcuts_inhibit_mgr, surface, client->seat);
}

void ih_client_shortcuts_inhibit_destroy(void *inhibitor) {
	if (inhibitor)
		zwp_keyboard_shortcuts_inhibitor_v1_destroy(inhibitor);
}

void ih_client_data_offer_receive(void *offer, const char *mime, int32_t fd) {
	wl_data_offer_receive(offer, mime, fd);
}

void ih_client_ext_data_offer_receive(void *offer, const char *mime, int32_t fd) {
	ext_data_control_offer_v1_receive(offer, mime, fd);
}

void ih_client_primary_offer_receive(void *offer, const char *mime, int32_t fd) {
	zwp_primary_selection_offer_v1_receive(offer, mime, fd);
}

void ih_client_data_device_listener(struct test_client *client,
	struct native_data_client *state) {
	struct wl_data_device *device = ih_client_data_device(client);
	wl_data_device_add_listener(device, &native_data_device_events, state);
}

void *ih_client_ext_data_device(struct test_client *client, struct test_ext_dc_state *state) {
	struct ext_data_control_device_v1 *device =
		ext_data_control_manager_v1_get_data_device(client->ext_data_control_mgr, client->seat);
	ext_data_control_device_v1_add_listener(device, &ext_dc_dev_listener, state);
	return device;
}

void *ih_client_wlr_data_device(struct test_client *client) {
	return zwlr_data_control_manager_v1_get_data_device(client->wlr_data_control_mgr, client->seat);
}

void *ih_client_primary_selection_device(struct test_client *client,
	struct zwp_primary_selection_offer_v1 **offer_out) {
	struct zwp_primary_selection_device_v1 *device =
		zwp_primary_selection_device_manager_v1_get_device(client->primary_selection_mgr, client->seat);
	zwp_primary_selection_device_v1_add_listener(device, &native_primary_events, offer_out);
	return device;
}

void ih_client_data_device_set_selection(struct test_client *client,
	struct wl_data_source *source, uint32_t serial) {
	struct wl_data_device *device = ih_client_data_device(client);
	wl_data_device_set_selection(device, source, serial);
}

void *ih_client_wlr_data_source(struct test_client *client, const char *mime) {
	struct zwlr_data_control_source_v1 *source =
		zwlr_data_control_manager_v1_create_data_source(client->wlr_data_control_mgr);
	zwlr_data_control_source_v1_add_listener(source, &wlr_dc_src_listener, NULL);
	zwlr_data_control_source_v1_offer(source, mime);
	return source;
}

void ih_client_wlr_set_primary_selection(void *device, void *source) {
	zwlr_data_control_device_v1_set_primary_selection(device, source);
}

void ih_client_ext_set_primary_selection(void *device, void *source) {
	ext_data_control_device_v1_set_primary_selection(device, source);
}

void ih_client_data_source_destroy(struct wl_data_source *source) {
	if (source)
		wl_data_source_destroy(source);
}

void ih_client_data_source_set_actions(struct wl_data_source *source, uint32_t actions) {
	wl_data_source_set_actions(source, actions);
}

void ih_client_data_offer_finish(void *offer) {
	wl_data_offer_finish(offer);
}

void ih_client_data_offer_set_actions(void *offer, uint32_t actions) {
	wl_data_offer_set_actions(offer, actions, actions);
}

void ih_client_data_offer_destroy(void *offer) {
	if (offer)
		wl_data_offer_destroy(offer);
}

void ih_client_ft_wlr_activate(struct test_client *client, void *handle) {
	zwlr_foreign_toplevel_handle_v1_activate(handle, client->seat);
}

void ih_client_ft_wlr_close(void *handle) {
	zwlr_foreign_toplevel_handle_v1_close(handle);
}

void ih_client_ft_wlr_set_fullscreen(void *handle, struct wl_output *output) {
	zwlr_foreign_toplevel_handle_v1_set_fullscreen(handle, output);
}

void ih_client_ft_wlr_unset_fullscreen(void *handle) {
	zwlr_foreign_toplevel_handle_v1_unset_fullscreen(handle);
}

void ih_client_ws_activate(void *handle) {
	ext_workspace_handle_v1_activate(handle);
}

void ih_client_ws_deactivate(void *handle) {
	ext_workspace_handle_v1_deactivate(handle);
}

void ih_client_ws_commit(struct test_client *client) {
	ext_workspace_manager_v1_commit(client->ws_mgr);
}

void *ih_client_bind_layer_shell(struct test_client *client, uint32_t name) {
	return wl_registry_bind(client->registry, name, &zwlr_layer_shell_v1_interface, 1);
}

void *ih_client_bind_lock_manager(struct test_client *client, uint32_t name) {
	return wl_registry_bind(client->registry, name, &ext_session_lock_manager_v1_interface, 1);
}

void *ih_client_bind_screencopy(struct test_client *client, uint32_t name) {
	return wl_registry_bind(client->registry, name, &zwlr_screencopy_manager_v1_interface, 1);
}

void *ih_client_bind_output_manager(struct test_client *client) {
	return wl_registry_bind(client->registry, client->output_mgr_name,
		&zwlr_output_manager_v1_interface, 4);
}

int ih_client_display_error(struct test_client *client) {
	return wl_display_get_error(client->display);
}

void ih_client_output_manager_listen(void *mgr, struct test_om_state *st) {
	zwlr_output_manager_v1_add_listener(mgr, &om_mgr_listener, st);
}

void *ih_client_output_configuration_create(void *mgr, uint32_t serial,
	struct test_om_cfg_state *st) {
	struct zwlr_output_configuration_v1 *cfg =
		zwlr_output_manager_v1_create_configuration(mgr, serial);
	zwlr_output_configuration_v1_add_listener(cfg, &om_cfg_listener, st);
	return cfg;
}

void *ih_client_output_configuration_enable_head(void *cfg, void *head) {
	return zwlr_output_configuration_v1_enable_head(cfg, head);
}

void ih_client_output_configuration_head_set_scale(void *ch, double scale) {
	zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(scale));
}

void ih_client_output_configuration_test(void *cfg) {
	zwlr_output_configuration_v1_test(cfg);
}

void ih_client_output_configuration_apply(void *cfg) {
	zwlr_output_configuration_v1_apply(cfg);
}

void ih_client_output_configuration_destroy(void *cfg) {
	if (cfg)
		zwlr_output_configuration_v1_destroy(cfg);
}

void *ih_client_output_power(struct test_client *client, struct wl_output *output,
	struct test_power_state *st) {
	struct zwlr_output_power_v1 *power =
		zwlr_output_power_manager_v1_get_output_power(client->output_power_mgr, output);
	zwlr_output_power_v1_add_listener(power, &power_listener, st);
	return power;
}

void ih_client_output_power_set_mode(void *power, uint32_t mode) {
	zwlr_output_power_v1_set_mode(power, mode);
}

void ih_client_output_power_destroy(void *power) {
	if (power)
		zwlr_output_power_v1_destroy(power);
}

void *ih_client_gamma_control(struct test_client *client, struct wl_output *output,
	struct test_gamma_state *st) {
	struct zwlr_gamma_control_v1 *gamma =
		zwlr_gamma_control_manager_v1_get_gamma_control(client->gamma_mgr, output);
	zwlr_gamma_control_v1_add_listener(gamma, &gamma_listener, st);
	return gamma;
}

void ih_client_gamma_set(void *gamma, int32_t fd) {
	zwlr_gamma_control_v1_set_gamma(gamma, fd);
}

void ih_client_gamma_destroy(void *gamma) {
	if (gamma)
		zwlr_gamma_control_v1_destroy(gamma);
}

void *ih_client_xdg_output(struct test_client *client, struct wl_output *output,
	struct test_xdg_out_state *st) {
	struct zxdg_output_v1 *xo =
		zxdg_output_manager_v1_get_xdg_output(client->xdg_output_mgr, output);
	zxdg_output_v1_add_listener(xo, &xdg_out_listener, st);
	return xo;
}

void ih_client_xdg_output_destroy(void *xo) {
	if (xo)
		zxdg_output_v1_destroy(xo);
}

void *ih_client_decoration(struct test_client *client, struct xdg_toplevel *toplevel,
	struct test_decor_state *st) {
	struct zxdg_toplevel_decoration_v1 *dec =
		zxdg_decoration_manager_v1_get_toplevel_decoration(client->xdg_decoration_mgr, toplevel);
	zxdg_toplevel_decoration_v1_add_listener(dec, &decor_listener, st);
	return dec;
}

void ih_client_decoration_set_mode(void *dec, uint32_t mode) {
	zxdg_toplevel_decoration_v1_set_mode(dec, mode);
}

void ih_client_decoration_destroy(void *dec) {
	if (dec)
		zxdg_toplevel_decoration_v1_destroy(dec);
}

void *ih_client_activation_token(struct test_client *client,
	struct test_act_token_state *st) {
	struct xdg_activation_token_v1 *tok =
		xdg_activation_v1_get_activation_token(client->xdg_activation);
	xdg_activation_token_v1_add_listener(tok, &act_token_listener, st);
	return tok;
}

void ih_client_activation_token_commit(void *tok) {
	xdg_activation_token_v1_commit(tok);
}

void ih_client_activation_token_set_serial(void *tok, struct test_client *client,
	uint32_t serial) {
	xdg_activation_token_v1_set_serial(tok, serial, client->seat);
}

void ih_client_activation_token_destroy(void *tok) {
	if (tok)
		xdg_activation_token_v1_destroy(tok);
}

void ih_client_activation_activate(struct test_client *client, const char *token,
	struct wl_surface *surface) {
	xdg_activation_v1_activate(client->xdg_activation, token, surface);
}

void *ih_client_cursor_shape_device(struct test_client *client, struct wl_pointer *pointer) {
	return wp_cursor_shape_manager_v1_get_pointer(client->cursor_shape_mgr, pointer);
}

void ih_client_cursor_shape_set(void *device, uint32_t serial, uint32_t shape) {
	wp_cursor_shape_device_v1_set_shape(device, serial, shape);
}

void ih_client_cursor_shape_destroy(void *device) {
	if (device)
		wp_cursor_shape_device_v1_destroy(device);
}

void *ih_client_text_input(struct test_client *client, struct test_ti_state *st) {
	struct zwp_text_input_v3 *ti =
		zwp_text_input_manager_v3_get_text_input(client->text_input_mgr, client->seat);
	zwp_text_input_v3_add_listener(ti, &ti_listener, st);
	return ti;
}

void ih_client_text_input_enable(void *ti) { zwp_text_input_v3_enable(ti); }
void ih_client_text_input_disable(void *ti) { zwp_text_input_v3_disable(ti); }
void ih_client_text_input_commit(void *ti) { zwp_text_input_v3_commit(ti); }
void ih_client_text_input_set_surrounding(void *ti, const char *text, uint32_t len, uint32_t cursor) {
	zwp_text_input_v3_set_surrounding_text(ti, text, len, cursor);
}
void ih_client_text_input_set_content_type(void *ti, uint32_t hint, uint32_t purpose) {
	zwp_text_input_v3_set_content_type(ti, hint, purpose);
}
void ih_client_text_input_set_cursor_rectangle(void *ti, int32_t x, int32_t y, int32_t w, int32_t h) {
	zwp_text_input_v3_set_cursor_rectangle(ti, x, y, w, h);
}
void ih_client_text_input_destroy(void *ti) {
	if (ti)
		zwp_text_input_v3_destroy(ti);
}

void *ih_client_input_method(struct test_client *client, struct test_im_state *st) {
	struct zwp_input_method_v2 *im =
		zwp_input_method_manager_v2_get_input_method(client->input_method_mgr, client->seat);
	zwp_input_method_v2_add_listener(im, &im_listener, st);
	return im;
}

void ih_client_im_set_preedit(void *im, const char *text, int32_t caret, int32_t len) {
	zwp_input_method_v2_set_preedit_string(im, text, caret, len);
}
void ih_client_im_commit_string(void *im, const char *text) {
	zwp_input_method_v2_commit_string(im, text);
}
void ih_client_im_commit(void *im, uint32_t serial) {
	zwp_input_method_v2_commit(im, serial);
}
void ih_client_im_delete_surrounding(void *im, uint32_t before, uint32_t after) {
	zwp_input_method_v2_delete_surrounding_text(im, before, after);
}
void *ih_client_im_get_popup_surface(void *im, struct wl_surface *surface) {
	return zwp_input_method_v2_get_input_popup_surface(im, surface);
}
void *ih_client_im_grab_keyboard(void *im, struct test_im_grab_state *st) {
	struct zwp_input_method_keyboard_grab_v2 *grab =
		zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(grab, &im_grab_listener, st);
	return grab;
}
void ih_client_im_grab_release(void *grab) {
	if (grab)
		zwp_input_method_keyboard_grab_v2_release(grab);
}
void ih_client_im_destroy(void *im) {
	if (im)
		zwp_input_method_v2_destroy(im);
}

void *ih_client_image_copy_session_output(struct test_client *client,
	struct wl_output *output, struct test_icc_session_state *st) {
	struct ext_image_capture_source_v1 *src =
		ext_output_image_capture_source_manager_v1_create_source(client->output_src_mgr, output);
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(client->image_copy_mgr, src, 0);
	ext_image_copy_capture_session_v1_add_listener(session, &icc_session_listener, st);
	ext_image_capture_source_v1_destroy(src);
	return session;
}

void *ih_client_image_copy_session_toplevel(struct test_client *client,
	void *ft_handle, struct test_icc_session_state *st) {
	struct ext_image_capture_source_v1 *src =
		ext_foreign_toplevel_image_capture_source_manager_v1_create_source(
			client->toplevel_src_mgr, ft_handle);
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(client->image_copy_mgr, src, 0);
	ext_image_copy_capture_session_v1_add_listener(session, &icc_session_listener, st);
	ext_image_capture_source_v1_destroy(src);
	return session;
}

void *ih_client_image_copy_frame(void *session, struct test_icc_frame_state *st,
	struct wl_buffer *buffer) {
	struct ext_image_copy_capture_frame_v1 *frame =
		ext_image_copy_capture_session_v1_create_frame(session);
	ext_image_copy_capture_frame_v1_add_listener(frame, &icc_frame_listener, st);
	ext_image_copy_capture_frame_v1_attach_buffer(frame, buffer);
	ext_image_copy_capture_frame_v1_capture(frame);
	return frame;
}

void ih_client_image_copy_frame_destroy(void *frame) {
	if (frame)
		ext_image_copy_capture_frame_v1_destroy(frame);
}

void ih_client_image_copy_session_destroy(void *session) {
	if (session)
		ext_image_copy_capture_session_v1_destroy(session);
}

void ih_client_wlr_data_source_destroy(void *source) {
	if (source)
		zwlr_data_control_source_v1_destroy(source);
}

static void ih_ime_rectangle(void *data, struct zwp_input_popup_surface_v2 *popup,
	int32_t x, int32_t y, int32_t width, int32_t height) {
	(void)popup;
	struct native_ime_rectangle *rect = data;
	*rect = (struct native_ime_rectangle){x, y, width, height, rect->events + 1};
}

static const struct zwp_input_popup_surface_v2_listener ih_ime_popup_listener = {
	.text_input_rectangle = ih_ime_rectangle,
};

void ih_client_im_popup_listen(void *popup, struct native_ime_rectangle *rect) {
	zwp_input_popup_surface_v2_add_listener(popup, &ih_ime_popup_listener, rect);
}

void ih_client_layer_set_anchor_size(void *layer_surface, uint32_t anchor,
	uint32_t w, uint32_t h) {
	zwlr_layer_surface_v1_set_anchor(layer_surface, anchor);
	zwlr_layer_surface_v1_set_size(layer_surface, w, h);
}

void ih_client_toplevel_set_app_id(struct xdg_toplevel *toplevel, const char *app_id) {
	xdg_toplevel_set_app_id(toplevel, app_id);
}

void ih_client_toplevel_set_fullscreen(struct xdg_toplevel *toplevel,
	struct wl_output *output) {
	xdg_toplevel_set_fullscreen(toplevel, output);
}

void ih_client_toplevel_unset_fullscreen(struct xdg_toplevel *toplevel) {
	xdg_toplevel_unset_fullscreen(toplevel);
}

void ih_client_create_popup_ex(struct test_client *client, struct test_popup *popup,
	struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer,
	int32_t w, int32_t h, int32_t rect_x, int32_t rect_y, int32_t rect_w,
	int32_t rect_h, uint32_t anchor, uint32_t gravity, uint32_t constraint) {
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(client->wm_base);
	xdg_positioner_set_size(pos, w, h);
	xdg_positioner_set_anchor_rect(pos, rect_x, rect_y, rect_w, rect_h);
	xdg_positioner_set_anchor(pos, anchor);
	xdg_positioner_set_gravity(pos, gravity);
	xdg_positioner_set_constraint_adjustment(pos, constraint);
	popup->client = client;
	popup->surface = wl_compositor_create_surface(client->compositor);
	popup->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base, popup->surface);
	xdg_surface_add_listener(popup->xdg_surface, &popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &popup_listener, popup);
	if (layer)
		zwlr_layer_surface_v1_get_popup(layer, popup->popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup->surface);
}

void ih_client_popup_reposition(struct test_popup *popup, int32_t w, int32_t h,
	uint32_t anchor, uint32_t gravity, uint32_t constraint, uint32_t token) {
	struct xdg_positioner *pos =
		xdg_wm_base_create_positioner(popup->client->wm_base);
	xdg_positioner_set_size(pos, w, h);
	xdg_positioner_set_anchor_rect(pos, 0, 0, 1, 1);
	xdg_positioner_set_anchor(pos, anchor);
	xdg_positioner_set_gravity(pos, gravity);
	xdg_positioner_set_constraint_adjustment(pos, constraint);
	xdg_popup_reposition(popup->popup, pos, token);
	xdg_positioner_destroy(pos);
}

void ih_client_security_context_listener(struct test_client *client, int listen_fd,
	int close_fd) {
	struct wp_security_context_v1 *sc =
		wp_security_context_manager_v1_create_listener(client->security_context_mgr,
			listen_fd, close_fd);
	wp_security_context_v1_set_sandbox_engine(sc, "test-sandbox");
	wp_security_context_v1_set_app_id(sc, "org.example.Sandboxed");
	wp_security_context_v1_set_instance_id(sc, "inst-1");
	wp_security_context_v1_commit(sc);
	wp_security_context_v1_destroy(sc);
}

void ih_client_output_configuration_disable_head(void *cfg, void *head) {
	zwlr_output_configuration_v1_disable_head(cfg, head);
}

void ih_client_output_manager_stop(void *mgr) {
	zwlr_output_manager_v1_stop(mgr);
}

void ih_client_wlr_set_selection(void *device, void *source) {
	zwlr_data_control_device_v1_set_selection(device, source);
}

void ih_client_create_paced_window(struct test_client *client,
	struct paced_window *pw) {
	pw->surface = wl_compositor_create_surface(client->compositor);
	pw->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base, pw->surface);
	xdg_surface_add_listener(pw->xdg_surface, &paced_surface_listener, pw);
	pw->toplevel = xdg_surface_get_toplevel(pw->xdg_surface);
	xdg_toplevel_add_listener(pw->toplevel, &paced_toplevel_listener, pw);
	xdg_toplevel_set_app_id(pw->toplevel, "frame-paced");
	wl_surface_commit(pw->surface);
}

void ih_client_im_popup_destroy(void *popup) {
	if (popup)
		zwp_input_popup_surface_v2_destroy(popup);
}
