/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise input delivery to real Wayland clients on a private compositor. */
#define _GNU_SOURCE
#include "check.h"
#include <assert.h>
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/input.h"
#include "tam-pane/idle.h"
#include "tam-pane/ipc.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/wire/lock_idle.h"
#include "presentation-time-client-protocol.h"
#include "tam-pane/presentation.h"
#include "tam-pane/output_power.h"
#include "tam-pane/security.h"
#include "tam-pane/session_lock.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include "tam-pane/headless.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/session.h"
#include "tam-pane/server.h"
#include "tam-pane/shortcuts_inhibit.h"
#include "tam-pane/spawn.h"
#include <poll.h>
#include <signal.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include "tam-pane/cursor.h"
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include "tam-pane/output_layout.h"
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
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

static const struct wlr_keyboard_impl keyboard_impl = { .name = "test" };
static const struct wlr_pointer_impl pointer_impl = { .name = "test" };

struct test_window {
	struct test_client *client;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffer; /* NULL: the client's shared 2x2 buffer */
	int32_t width, height;
	bool configured, closed;
};

struct test_ft_wlr {
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char title[64];
	char app_id[64];
	bool activated, fullscreen, output_entered, closed;
};

struct test_ft_ext {
	struct ext_foreign_toplevel_handle_v1 *handle;
	char title[64];
	char app_id[64];
	bool closed;
};

struct test_ws_item {
	struct ext_workspace_handle_v1 *handle;
	char id[64];
	char name[32];
	uint32_t state;
	bool removed;
};

struct test_client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_output *output;
	struct wl_output *outputs[8];
	size_t output_count;
	struct wl_keyboard *keyboard;
	struct wl_pointer *pointer;
	struct wl_data_device_manager *data_device_mgr;
	struct wl_surface *pointer_focus;
	double pointer_x, pointer_y;
	struct wp_presentation *presentation;
	struct wp_viewporter *viewporter;
	struct wp_fractional_scale_manager_v1 *fractional_manager;
	struct xdg_wm_base *wm_base;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wp_security_context_manager_v1 *security_context_mgr;
	struct zwlr_foreign_toplevel_manager_v1 *wlr_ft_mgr;
	struct ext_foreign_toplevel_list_v1 *ext_ft_list;
	struct ext_workspace_manager_v1 *ws_mgr;
	struct ext_session_lock_manager_v1 *lock_mgr;
	struct ext_idle_notifier_v1 *idle_notifier;
	struct zwp_idle_inhibit_manager_v1 *idle_inhibit_mgr;
	struct zwp_keyboard_shortcuts_inhibit_manager_v1 *shortcuts_inhibit_mgr;
	struct zwlr_output_power_manager_v1 *output_power_mgr;
	struct zwlr_screencopy_manager_v1 *screencopy_mgr;
	struct ext_image_copy_capture_manager_v1 *image_copy_mgr;
	struct ext_output_image_capture_source_manager_v1 *output_src_mgr;
	struct ext_foreign_toplevel_image_capture_source_manager_v1 *toplevel_src_mgr;
	struct zwp_linux_dmabuf_v1 *linux_dmabuf;
	struct zwlr_output_manager_v1 *output_mgr;
	struct zwlr_gamma_control_manager_v1 *gamma_mgr;
	struct wp_cursor_shape_manager_v1 *cursor_shape_mgr;
	struct zxdg_output_manager_v1 *xdg_output_mgr;
	struct zwp_text_input_manager_v3 *text_input_mgr;
	struct zwp_input_method_manager_v2 *input_method_mgr;
	struct xdg_activation_v1 *xdg_activation;
	struct zwp_primary_selection_device_manager_v1 *primary_selection_mgr;
	struct zwlr_data_control_manager_v1 *wlr_data_control_mgr;
	struct ext_data_control_manager_v1 *ext_data_control_mgr;
	struct zxdg_decoration_manager_v1 *xdg_decoration_mgr;
	uint32_t layer_shell_name, subcompositor_name;
	uint32_t lock_mgr_name;
	uint32_t screencopy_mgr_name;
	uint32_t output_mgr_name;
	uint32_t pointer_enter_serial;
	uint32_t keyboard_enter_serial;
	uint32_t pointer_button_serial;
	unsigned int unclassified_globals;
	bool has_viewporter, has_fractional_scale, has_presentation;
	bool has_wlr_foreign_toplevel, has_ext_foreign_toplevel;
	bool has_ext_workspace, has_ext_session_lock;
	bool has_idle_notify, has_idle_inhibit, has_shortcuts_inhibit, has_output_power;
	bool has_screencopy, has_image_copy, has_output_capture_src, has_toplevel_capture_src;
	bool has_output_mgmt, has_gamma_control, has_cursor_shape, has_xdg_output;
	bool has_text_input, has_input_method, has_xdg_activation;
	bool has_primary_selection, has_wlr_data_control, has_ext_data_control;
	bool has_xdg_decoration;
	struct test_ft_wlr ft_wlr[8];
	size_t ft_wlr_count;
	struct test_ft_ext ft_ext[8];
	size_t ft_ext_count;
	struct test_ws_item ws_items[32];
	size_t ws_count;
	size_t ws_group_count;
	struct test_window windows[3];
	struct wl_surface *keyboard_focus;
	unsigned int key_events, pointer_enters, pointer_motions, pointer_buttons;
	unsigned int keymaps, pointer_frames, pointer_axes;
	bool valid_keymap;
	uint32_t keys[8], key_states[8];
	bool slash_on_enter, caps_on_enter;
	uint32_t seen_locked;
	uint32_t depressed, key_mods[8];
	int shm_fd;
	void *shm_data;
	struct wl_buffer *buffer;
};

static void client_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_listener = { .ping = client_ping };

static struct wl_buffer *create_sized_buffer(struct test_client *client,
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
	if (client->keyboard_focus == surface) client->keyboard_focus = NULL;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	struct test_client *client = data;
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

struct test_lock_state {
	bool locked;
	bool finished;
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

struct test_lock_surf_state {
	struct test_client *client;
	struct wl_surface *surface;
	bool configured;
	uint32_t width, height;
};
static struct wl_buffer *create_sized_buffer(struct test_client *client,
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

struct test_idle_state {
	bool idled;
	bool resumed;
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

struct test_power_state {
	bool got_mode;
	uint32_t mode;
	bool failed;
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

struct test_screencopy_state {
	bool got_buffer, buffer_done, ready, failed, got_dmabuf;
	uint32_t format, width, height, stride, flags;
	uint32_t dmabuf_format, dmabuf_width, dmabuf_height;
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

struct test_icc_session_state {
	uint32_t width, height;
	uint32_t shm_format;
	bool has_shm_format, has_dmabuf_device, has_dmabuf_format, done, stopped;
	uint32_t dmabuf_format;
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

struct test_icc_frame_state {
	bool ready, failed;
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

struct test_om_head {
	struct zwlr_output_head_v1 *head;
	char name[64];
	bool enabled, finished;
	int32_t x, y;
	double scale;
};
struct test_om_state {
	struct test_om_head heads[8];
	size_t head_count;
	uint32_t serial;
	bool got_done;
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

struct test_om_cfg_state {
	bool succeeded, failed, cancelled;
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

struct test_gamma_state {
	bool got_size, failed;
	uint32_t size;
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

struct test_xdg_out_state {
	int32_t x, y, w, h;
	char name[64];
	bool done;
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

struct test_decor_state {
	uint32_t mode;
	unsigned int configures;
};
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

struct test_act_token_state {
	char token[128];
	bool done;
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

struct test_ext_dc_state {
	struct ext_data_control_offer_v1 *sel_offer;
	struct ext_data_control_offer_v1 *prim_offer;
	char last_mime[64];
	bool got_sel, got_prim;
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

struct test_ti_state {
	struct wl_surface *entered;
	unsigned int enters, leaves, dones;
	char preedit[64];
	char commit[64];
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
	snprintf(st->commit, sizeof(st->commit), "%s", text ? text : "");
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

struct test_im_state {
	bool pending_active, active, unavailable;
	unsigned int dones;
	char surrounding[64];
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

struct test_im_grab_state {
	unsigned int key_events, modifiers;
	uint32_t last_key;
	bool keymap, repeat;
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

static bool pump(struct test_client *client, struct tp_server *server) {
	if (wl_display_flush(client->display) < 0) return false;
	if (tp_server_dispatch(server, 0) < 0) return false;
	int fd = wl_display_get_fd(client->display);
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	int ready = poll(&pfd, 1, 2);
	if (ready < 0) return false;
	if (ready && (pfd.revents & POLLIN)) {
		if (wl_display_dispatch(client->display) < 0) return false;
	} else if (wl_display_dispatch_pending(client->display) < 0) {
		return false;
	}
	return true;
}

static int ipc_test_connect(const char *path) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 &&
		errno != EINPROGRESS) {
		close(fd);
		return -1;
	}
	return fd;
}

static bool ipc_test_exchange(struct test_client *tc, struct tp_server *s,
							  const char *path, const char *req, char *out,
							  size_t out_size) {
	out[0] = '\0';
	int fd = ipc_test_connect(path);
	if (fd < 0)
		return false;
	size_t rlen = strlen(req);
	size_t woff = 0, roff = 0;
	for (unsigned int i = 0; i < 60; i++) {
		while (woff < rlen) {
			ssize_t n = write(fd, req + woff, rlen - woff);
			if (n > 0)
				woff += (size_t)n;
			else
				break;
		}
		if (!pump(tc, s)) {
			close(fd);
			return false;
		}
		for (;;) {
			if (roff + 1 >= out_size)
				break;
			ssize_t n = read(fd, out + roff, out_size - 1 - roff);
			if (n > 0) {
				roff += (size_t)n;
				out[roff] = '\0';
			} else {
				break;
			}
		}
		if (strncmp(out, "ERR ", 4) == 0 && strchr(out, '\n') != NULL) {
			close(fd);
			return true;
		}
		if (strstr(out, "\nEND\n") != NULL || strcmp(out, "OK\nEND\n") == 0) {
			close(fd);
			return true;
		}
	}
	close(fd);
	return roff > 0;
}

static bool globals_ready(struct test_client *client) {
	return client->compositor && client->shm && client->seat && client->wm_base &&
		client->layer_shell && client->keyboard && client->pointer &&
		client->has_viewporter && client->has_fractional_scale;
}

struct test_layer {
	struct test_client *client;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wp_viewport *viewport;
	uint32_t width, height;
	bool configured, closed;
};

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

static void create_layer_on(struct test_client *client, struct test_layer *l,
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

static void create_layer(struct test_client *client, struct test_layer *l,
		uint32_t layer, uint32_t anchor, uint32_t w, uint32_t h,
		int32_t excl, uint32_t kb) {
	create_layer_on(client, l, NULL, layer, anchor, w, h, excl, kb);
}

static void destroy_layer(struct test_layer *l) {
	if (l->viewport)
		wp_viewport_destroy(l->viewport);
	if (l->layer_surface)
		zwlr_layer_surface_v1_destroy(l->layer_surface);
	if (l->surface)
		wl_surface_destroy(l->surface);
	memset(l, 0, sizeof(*l));
}

struct test_popup {
	struct test_client *client;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_popup *popup;
	bool configured;
	int32_t x, y, w, h; /* the last xdg_popup.configure */
	uint32_t repositioned; /* token of the last xdg_popup.repositioned */
};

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
static struct wl_buffer *create_sized_buffer_fmt(struct test_client *client,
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

static struct wl_buffer *create_sized_buffer(struct test_client *client,
		int32_t w, int32_t h) {
	return create_sized_buffer_fmt(client, w, h, WL_SHM_FORMAT_ARGB8888);
}

static int create_shm_buffer(struct test_client *client) {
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
static void configure_window_full(struct test_client *client,
		struct test_window *window, const char *app_id, const char *title,
		bool fullscreen) {
	*window = (struct test_window){ .client = client };
	window->surface = wl_compositor_create_surface(client->compositor);
	window->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		window->surface);
	xdg_surface_add_listener(window->xdg_surface, &surface_listener, window);
	window->toplevel = xdg_surface_get_toplevel(window->xdg_surface);
	xdg_toplevel_add_listener(window->toplevel, &toplevel_listener, window);
	xdg_toplevel_set_title(window->toplevel, title);
	xdg_toplevel_set_app_id(window->toplevel, app_id);
	if (fullscreen) xdg_toplevel_set_fullscreen(window->toplevel, NULL);
	wl_surface_commit(window->surface);
}

static void configure_window_app(struct test_client *client,
		struct test_window *window, const char *app_id, const char *title) {
	configure_window_full(client, window, app_id, title, false);
}

static void configure_window(struct test_client *client,
		struct test_window *window, const char *title) {
	configure_window_app(client, window, "tam-pane-test", title);
}

/* A client paced like Chromium and Electron: after mapping with a pre-tile
 * buffer it draws (and acks) only inside a frame callback, and acks only
 * the newest configure. Before 0.7.40 the deferred content surface got no
 * frame callbacks, so such a client never acked and only the empty fill
 * showed. */
struct paced_window {
	struct test_client *client;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffers[4];
	size_t nbuffers;
	int32_t width, height;
	uint32_t pending_serial;
	bool mapped, frame_pending;
	bool hold; /* test holds the ack until a later configure arrives */
	unsigned int frames, configures;
};

static void paced_frame_done(void *data, struct wl_callback *cb,
		uint32_t time);

static const struct wl_callback_listener paced_frame_listener = {
	.done = paced_frame_done,
};

static void paced_draw(struct paced_window *pw, int32_t w, int32_t h) {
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

static void destroy_window(struct test_window *window) {
	if (window->toplevel) xdg_toplevel_destroy(window->toplevel);
	if (window->xdg_surface) xdg_surface_destroy(window->xdg_surface);
	if (window->surface) wl_surface_destroy(window->surface);
	window->toplevel = NULL;
	window->xdg_surface = NULL;
	window->surface = NULL;
}

static void send_key(struct wlr_keyboard *keyboard, uint32_t code,
		uint32_t state, uint32_t time) {
	struct wlr_keyboard_key_event event = {
		.time_msec = time,
		.keycode = code,
		.update_state = true,
		.state = state,
	};
	wlr_keyboard_notify_key(keyboard, &event);
}

/* Send actual modifier/key events through the compositor keyboard path. */
static void chord_mod(struct wlr_keyboard *kb, unsigned int code, bool shift,
		bool ctrl, bool alt) {
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	if (shift) send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 51);
	if (ctrl) send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 52);
	if (alt) send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_PRESSED, 54);
	send_key(kb, code, WL_KEYBOARD_KEY_STATE_RELEASED, 55);
	if (alt) send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 56);
	if (ctrl) send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 57);
	if (shift) send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 58);
	send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 59);
}

static void chord(struct wlr_keyboard *kb, unsigned int code, bool shift,
		bool ctrl) {
	chord_mod(kb, code, shift, ctrl, false);
}

static void emit_motion(struct tp_server *s, struct wlr_pointer *pointer,
		double dx, double dy, uint32_t time) {
	struct wlr_pointer_motion_event motion = {
		.pointer = pointer,
		.time_msec = time,
		.delta_x = dx,
		.delta_y = dy,
		.unaccel_dx = dx,
		.unaccel_dy = dy,
	};
	wl_signal_emit_mutable(&s->cursor->events.motion, &motion);
}

static void emit_button(struct tp_server *s, struct wlr_pointer *pointer,
		uint32_t btn, enum wl_pointer_button_state state, uint32_t time) {
	struct wlr_pointer_button_event button = {
		.pointer = pointer,
		.time_msec = time,
		.button = btn,
		.state = state,
	};
	wl_signal_emit_mutable(&s->cursor->events.button, &button);
}

static char hook_events[32][128];
static int hook_event_count;

static void record_hook_spawn(const char *cmd) {
	if (hook_event_count < 32)
		snprintf(hook_events[hook_event_count++], sizeof(hook_events[0]), "%s",
				 cmd);
}

static bool has_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < hook_event_count; i++) {
		if (strncmp(hook_events[i], prefix, n) == 0)
			return true;
	}
	return false;
}

static int find_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < hook_event_count; i++) {
		if (strncmp(hook_events[i], prefix, n) == 0)
			return i;
	}
	return -1;
}

static unsigned int last_vt;

static bool mock_change_vt(struct tp_server *s, unsigned int vt) {
	(void)s;
	last_vt = vt;
	return true;
}

static bool key_consumed(struct tp_server *s, uint32_t code) {
	return tp_keyboard_key_consumed(s, code);
}

/* A hook feedback loop used to keep the event loop spinning forever; turn
 * that hang into a test failure. */
static void on_hang_alarm(int sig) {
	(void)sig;
	static const char msg[] = "test_input_headless: hung (event loop never "
							  "returned)\n";
	if (write(2, msg, sizeof(msg) - 1) < 0) {
	}
	_exit(1);
}

struct test_shortcut_inhibit_state {
	unsigned int active_count;
	unsigned int inactive_count;
	bool active;
};

static void test_si_active(void *data,
		struct zwp_keyboard_shortcuts_inhibitor_v1 *inh) {
	(void)inh;
	struct test_shortcut_inhibit_state *st = data;
	st->active = true;
	st->active_count++;
}

static void test_si_inactive(void *data,
		struct zwp_keyboard_shortcuts_inhibitor_v1 *inh) {
	(void)inh;
	struct test_shortcut_inhibit_state *st = data;
	st->active = false;
	st->inactive_count++;
}

static const struct zwp_keyboard_shortcuts_inhibitor_v1_listener test_si_listener = {
	.active = test_si_active,
	.inactive = test_si_inactive,
};

static void sync_done(void *data, struct wl_callback *cb, uint32_t time) {
	(void)time;
	*(bool *)data = true;
	wl_callback_destroy(cb);
}

static const struct wl_callback_listener sync_listener = { .done = sync_done };

/* Wait until the compositor has handled every request the client sent so
 * far. Input from the host reaches the nested compositor on another socket,
 * so without this a click can overtake the commits that map the bars. */
static bool client_roundtrip(struct test_client *client, struct tp_server *host) {
	bool done = false;
	struct wl_callback *cb = wl_display_sync(client->display);
	wl_callback_add_listener(cb, &sync_listener, &done);
	for (int i = 0; i < 1000 && !done; i++)
		if (!pump(client, host))
			return false;
	return done;
}

/* The parent sends real Wayland seat events to a separate nested backend.
 * Probe its scene with the same size and anchors as the dock. */
static bool nested_click(struct tp_server *host, struct wlr_pointer *pointer,
		struct test_client *client, struct wl_surface *target,
		const struct tp_rect *window, bool bottom) {
	const double x = 200.0, y = bottom ? window->h - 17.0 : 17.0;
	const unsigned int buttons = client->pointer_buttons;
	/* Wayland enter carries a position, but the nested backend updates
	 * its cursor on motion. Enter the parent surface before the click. */
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + window->h / 2.0))
		return false;
	emit_motion(host, pointer, 0, 0, 199);
	if (!tp_cursor_warp(host->cursor, &pointer->base,
			window->x + x, window->y + y))
		return false;
	emit_motion(host, pointer, 0, 0, 200);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 201);
	emit_button(host, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	wl_signal_emit_mutable(&host->cursor->events.frame, pointer);
	for (int i = 0; i < 100 && client->pointer_buttons == buttons; i++)
		if (!pump(client, host))
			return false;
	bool hit = client->pointer_focus == target &&
		client->pointer_buttons == buttons + 2 &&
		fabs(client->pointer_x - x) < 2.0 &&
		fabs(client->pointer_y - 17.0) < 2.0;
	if (!hit)
		fprintf(stderr, "nested %s: host %.1f,%.1f, target %s, "
			"client %.1f,%.1f, %u button events\n",
			bottom ? "bottom" : "top", x, y,
			client->pointer_focus == target ? "hit" : "missed",
			client->pointer_x, client->pointer_y,
			client->pointer_buttons - buttons);
	return hit;
}

static int test_nested_pointer(struct tp_server *host, struct wlr_pointer *pointer,
		const char *pane, float scale) {
	struct test_client client = { .shm_fd = -1 };
	struct test_layer bars[2] = {0};
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char parent[PATH_MAX], child[PATH_MAX], nested_runtime[PATH_MAX];
	snprintf(parent, sizeof(parent), "%s/%s", runtime, host->socket);
	snprintf(nested_runtime, sizeof(nested_runtime), "%s/nested", runtime);
	snprintf(child, sizeof(child), "%s/nested/wayland-1", runtime);
	if (mkdir(nested_runtime, 0700) != 0 ||
			!tp_monitor_set_scale(host, NULL, scale))
		goto fail;

	pid_t pid = fork();
	if (pid < 0)
		goto fail;
	if (pid == 0) {
		setenv("XDG_RUNTIME_DIR", nested_runtime, 1);
		setenv("WAYLAND_DISPLAY", parent, 1);
		unsetenv("WAYLAND_SOCKET");
		setenv("WLR_BACKENDS", "wayland", 1);
		setenv("WLR_WL_OUTPUTS", "1", 1);
		/* P6 0.7.28: unset proves the default nested path at 1.0/1.25. */
		unsetenv("TAM_PANE_NESTED");
		execl(pane, pane, "-c", "/dev/null", (char *)NULL);
		_exit(127);
	}
	struct timespec delay = { .tv_nsec = 2000000 };
	for (int i = 0; i < 1000 && !client.display; i++) {
		tp_server_dispatch(host, 0);
		client.display = wl_display_connect(child);
		if (!client.display)
			nanosleep(&delay, NULL);
	}
	if (!client.display)
		goto cleanup;
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &registry_listener, &client);
	for (int i = 0; i < 1000 && !globals_ready(&client); i++)
		if (!pump(&client, host))
			goto cleanup;
	if (!globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	for (int i = 0; i < 2; i++) {
		create_layer(&client, &bars[i], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
			ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
			ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
			(i ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM :
				ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP),
			0, 34, 34, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
		bars[i].viewport = wp_viewporter_get_viewport(client.viewporter, bars[i].surface);
	}

	struct tp_client *window = NULL;
	uint32_t old_width = 0;
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < 1000; i++) {
			if (!pump(&client, host))
				goto cleanup;
			window = tp_focused(host);
			if (window && window->content_shown && bars[0].configured && bars[1].configured &&
					bars[0].width > 0 && bars[0].width != old_width &&
					bars[0].width == bars[1].width &&
					abs((int)bars[0].width - window->content_geom.w) <= 1)
				break;
			window = NULL;
		}
		/* The bars have their configure; wait until the nested compositor
		 * has also mapped them, before the click is sent. */
		if (!window || !client_roundtrip(&client, host))
			goto cleanup;
		fprintf(stderr, "nested pointer: scale %.2f, %s, %dx%d logical\n",
			scale, pass ? "resized" : "initial",
			window->content_geom.w, window->content_geom.h);
		CHECK(nested_click(host, pointer, &client, bars[0].surface,
			&window->content_geom, false));
		CHECK(nested_click(host, pointer, &client, bars[1].surface,
			&window->content_geom, true));
		if (pass == 0) {
			old_width = bars[0].width;
			tp_client_set_floating(window, true);
			tp_client_resize_exact(window, 603, 427);
		}
	}
	goto done;

cleanup:
	CHECK(false);
done:
	if (client.display) {
		destroy_layer(&bars[0]);
		destroy_layer(&bars[1]);
		wl_display_disconnect(client.display);
	}
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0)
		close(client.shm_fd);
	kill(pid, SIGTERM);
	for (int i = 0; i < 100; i++) {
		if (waitpid(pid, NULL, WNOHANG) == pid)
			goto reaped;
		tp_server_dispatch(host, 0);
		if (host->display)
			wl_display_flush_clients(host->display);
		nanosleep(&delay, NULL);
	}
	kill(pid, SIGKILL);
	while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
reaped:
	CHECK_DONE("test_nested_pointer");

fail:
	CHECK(false);
	CHECK_DONE("test_nested_pointer");
}

static struct wlr_xdg_popup *dock_popup_at(struct tp_server *s, int x, int y)
{
	struct wlr_surface *surface = NULL;
	tp_client_at(s, x, y, &surface, NULL, NULL);
	return surface ? wlr_xdg_popup_try_from_wlr_surface(surface) : NULL;
}

static void dock_press(struct tp_server *s, struct wlr_pointer *pointer,
	int x, int y, unsigned button)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, 200);
	emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_PRESSED, 201);
}

/* Park the pointer on the bar's leading edge piece: every row variant
 * starts with one, it never matches a panel widget, and panels never cover
 * the bar, so an ephemeral popup always closes out its grace here. Pinned
 * popups stay open; closure is asserted separately. */
static bool dock_park_edge(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct tp_monitor *m, int bar_y)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + 1, bar_y);
	emit_motion(s, pointer, 0, 0, 197);
	for (int i = 0; i < 200; i++)
		if (!pump(client, s))
			return false;
	return true;
}

static bool dock_popup_focused(struct tp_server *s, struct wlr_xdg_popup *popup)
{
	return popup && popup == s->layer_popup && popup->seat &&
		s->seat->keyboard_state.focused_surface == popup->base->surface;
}

/* Hover the bar widget at (x, y) through the hover dwell and return the
 * mapped, focused grabbing panel popup, or NULL. Probes (x, inside), which
 * the panel covers. The popup must have a seat grab, keyboard focus and a
 * configured geometry: a scene node exists before its first map. */
static struct wlr_xdg_popup *dock_hover_panel(struct tp_server *s,
	struct test_client *client, struct wlr_pointer *pointer,
	int x, int y, int inside, uint32_t time)
{
	tp_cursor_warp(s->cursor, &pointer->base, x, y);
	emit_motion(s, pointer, 0, 0, time);
	struct wlr_xdg_popup *popup = NULL;
	for (int i = 0; i < 500; i++) {
		if (!pump(client, s))
			return NULL;
		struct wlr_xdg_popup *at = dock_popup_at(s, x, inside);
		if (at && at->current.geometry.width > 0 &&
		    dock_popup_focused(s, at) &&
		    pixman_region32_not_empty(
			&at->base->surface->input_region)) {
			popup = at;
			break;
		}
	}
	return popup;
}

static bool dock_layout(const char *path, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\"}\n", bottom ? "bottom" : "top");
	return fclose(file) == 0;
}

static void dock_key(struct wlr_keyboard *keyboard, uint32_t code)
{
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_PRESSED, 205);
	send_key(keyboard, code, WL_KEYBOARD_KEY_STATE_RELEASED, 206);
}

static bool dock_redrawn(struct tp_server *s, struct test_client *client,
	struct wlr_xdg_popup *popup, int x, int y, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!pump(client, s) || dock_popup_at(s, x, y) != popup)
			return false;
		if (popup->base->surface->current.seq != seq)
			return true;
	}
	return false;
}

static bool dock_overflow_layout(const char *path, bool bottom)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[",
		bottom ? "bottom" : "top");
	for (int i = 0; i < 9; i++)
		fprintf(file, "%s\"app:fixture.desktop\"", i ? "," : "");
	fputs("],\"center\":[\"fred.clock\"", file);
	for (int i = 0; i < 8; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("]}}\n", file);
	return fclose(file) == 0;
}

static struct wlr_xdg_popup *dock_open_at(struct tp_server *s,
	struct test_client *client, struct wlr_pointer *pointer,
	struct tp_monitor *m, bool bottom, int *x, int *y)
{
	*x = m->area.x + m->area.w - 20;
	*y = m->area.y + (bottom ? m->area.h - 39 : 39);
	int bar_y = m->area.y + (bottom ? m->area.h - 15 : 15);
	struct wlr_surface *surface = NULL;
	for (int i = 0; i < 200; i++) {
		tp_client_at(s, *x, bar_y, &surface, NULL, NULL);
		if (surface && tp_layer_from_surface(surface) && surface->current.width == m->area.w)
			break;
		if (!pump(client, s))
			return NULL;
	}
	if (!surface || !tp_layer_from_surface(surface) || surface->current.width != m->area.w)
		return NULL;
	dock_press(s, pointer, *x, bar_y, BTN_LEFT);
	struct wlr_xdg_popup *popup = NULL;
	for (int i = 0; i < 200 && !popup; i++) {
		if (!pump(client, s))
			break;
		popup = dock_popup_at(s, *x, *y);
	}
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	return popup;
}

static bool dock_wait_dismissal(struct tp_server *s, struct test_client *client)
{
	for (int i = 0; i < 900; i++) {
		if (!s->layer_popup && client->keyboard_focus == client->windows[0].surface)
			return true;
		if (!pump(client, s))
			break;
	}
	return false;
}

static bool dock_overflow_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard,
	struct tp_monitor *narrow, struct tp_monitor *wide, bool bottom)
{
	int x, y;
	struct wlr_xdg_popup *popup = dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup || s->seat->keyboard_state.focused_surface != popup->base->surface) {
		fprintf(stderr, "Overflow: no focused popup (mapped %d)\n", popup != NULL);
		return false;
	}
	struct tp_rect geometry = {.x = popup->current.geometry.x,
		.y = popup->current.geometry.y,
		.w = popup->current.geometry.width,
		.h = popup->current.geometry.height};
	if (geometry.x < 0 || geometry.x + geometry.w > narrow->area.w ||
	    (bottom ? geometry.y != -geometry.h : geometry.y != 34)) {
		fprintf(stderr, "Overflow: popup geometry %d,%d %dx%d\n",
			geometry.x, geometry.y, geometry.w, geometry.h);
		return false;
	}
	/* Focus runs from Go through the final pin, including offscreen rows. */
	for (int i = 0; i < 17; i++) {
		uint32_t seq = popup->base->surface->current.seq;
		dock_key(keyboard, KEY_TAB);
		if (!dock_redrawn(s, client, popup, x, y, seq)) {
			fprintf(stderr, "Overflow: Tab %d did not move focus\n", i + 1);
			return false;
		}
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fprintf(stderr, "Overflow: Escape did not restore focus\n");
		return false;
	}
	popup = dock_open_at(s, client, pointer, narrow, bottom, &x, &y);
	if (!popup) {
		fprintf(stderr, "Overflow: did not reopen\n");
		return false;
	}
	/* Enter on Go replaces the overflow contents in the same popup. */
	uint32_t seq = popup->base->surface->current.seq;
	dock_key(keyboard, KEY_ENTER);
	if (!dock_redrawn(s, client, popup, x, y, seq)) {
		fprintf(stderr, "Overflow: Go did not take keyboard input\n");
		return false;
	}
	seq = popup->base->surface->current.seq;
	dock_key(keyboard, KEY_Q);
	if (!dock_redrawn(s, client, popup, x, y, seq)) {
		fprintf(stderr, "Overflow: Go did not take keyboard input\n");
		return false;
	}

	/* Widen while the popup is open, then prove that this output and the
	 * original wide output now both give direct Go from blank space. */
	if (!tp_monitor_set_mode(s, narrow->output->name, 1600, 480, 0, NULL, 0) ||
	    !dock_wait_dismissal(s, client)) {
		fprintf(stderr, "Overflow: resize did not close the popup and return focus\n");
		return false;
	}
	struct tp_monitor *outputs[] = { narrow, wide };
	for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
		popup = dock_open_at(s, client, pointer, outputs[i], bottom, &x, &y);
		if (!popup) {
			fprintf(stderr, "Overflow: no popup on %s after widening\n",
				outputs[i]->output->name);
			return false;
		}
		seq = popup->base->surface->current.seq;
		dock_key(keyboard, KEY_Q);
		if (!dock_redrawn(s, client, popup, x, y, seq)) {
			fprintf(stderr, "Overflow: expected direct Go on %s after widening\n",
				outputs[i]->output->name);
			return false;
		}
		dock_key(keyboard, KEY_ESC);
		if (!dock_wait_dismissal(s, client))
			return false;
	}
	return tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0);
}

static struct tp_layer_surface *dock_menu_layer(struct tp_server *s)
{
	struct tp_monitor *monitor;
	wl_list_for_each(monitor, &s->monitors, link) {
		struct tp_layer_surface *layer;
		wl_list_for_each(layer, &monitor->layers, link)
			if (layer->mapped && layer->layer_surface->namespace && strcmp(layer->layer_surface->namespace,
					"org.tamlinux.dock.menu") == 0)
				return layer;
	}
	return NULL;
}

static bool dock_overlay_pixels(struct tp_layer_surface *layer)
{
	struct wlr_client_buffer *client_buffer = layer->layer_surface->surface->buffer;
	struct wlr_buffer *buffer = client_buffer ? client_buffer->source : NULL;
	void *pixels = NULL;
	uint32_t format;
	size_t stride;
	if (!buffer || !wlr_buffer_begin_data_ptr_access(buffer,
			WLR_BUFFER_DATA_PTR_ACCESS_READ, &pixels, &format, &stride))
		return false;

	const uint32_t *row = (const uint32_t *)((const char *)pixels + stride * (buffer->height / 2));
	bool ok = format == DRM_FORMAT_ARGB8888 && row[0] == 0 &&
		(row[buffer->width / 2] >> 24) == 255;
	wlr_buffer_end_data_ptr_access(buffer);
	return ok;
}

static bool dock_layer_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_layer_surface *layer, uint32_t seq)
{
	for (int i = 0; i < 200; i++) {
		if (!pump(client, s) || dock_menu_layer(s) != layer)
			return false;
		if (layer->layer_surface->surface->current.seq != seq)
			return true;
	}
	return false;
}

static void dock_chord(struct wlr_keyboard *keyboard, uint32_t mod, uint32_t key)
{
	send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
	dock_key(keyboard, key);
	send_key(keyboard, mod, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
}

static struct tp_rect dock_card_vertical_bounds(struct tp_layer_surface *layer)
{
	struct wlr_surface *surface = layer->layer_surface->surface;
	struct wlr_client_buffer *client_buffer = surface->buffer;
	struct wlr_buffer *buffer = client_buffer ? client_buffer->source : NULL;
	void *pixels = NULL;
	uint32_t format;
	size_t stride;
	if (!buffer || !wlr_buffer_begin_data_ptr_access(buffer,
			WLR_BUFFER_DATA_PTR_ACCESS_READ, &pixels, &format, &stride))
		return (struct tp_rect){0};
	int top = buffer->height, end = 0;
	if (format == DRM_FORMAT_ARGB8888) {
		for (int y = 0; y < buffer->height; y++) {
			const uint32_t *row = (const uint32_t *)((const char *)pixels + stride * y);
			if ((row[buffer->width / 2] >> 24) == 255) {
				if (top == buffer->height)
					top = y;
				end = y + 1;
			}
		}
	}
	int height = surface->current.height;
	struct tp_rect bounds = {0};
	if (end > top) {
		bounds.y = top * height / buffer->height;
		bounds.h = (end - top) * height / buffer->height;
	}
	wlr_buffer_end_data_ptr_access(buffer);
	return bounds;
}

static bool dock_start_height_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool short_output)
{
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + m->area.w / 2,
		m->area.y + m->area.h / 2);
	emit_motion(s, pointer, 0, 0, 207);
	const char *argv[] = {dock, "menu", "summon", "start", NULL};
	tp_spawn_argv(argv);
	struct tp_layer_surface *layer = NULL;
	struct tp_rect card = {0};
	for (int i = 0; i < 500; i++) {
		if (!pump(client, s))
			return false;
		layer = dock_menu_layer(s);
		if (layer && layer->layer_surface->surface->current.height == m->area.h) {
			card = dock_card_vertical_bounds(layer);
			if (card.h > 0)
				break;
		}
	}
	if (!layer || layer->mon != m || card.y < 34 ||
	    card.y + card.h > m->area.h - 34 ||
	    (short_output ? card.h < m->area.h - 70 : card.h <= 500)) {
		fprintf(stderr, "Start: unexpected card y=%d height=%d on %s (%d high)\n",
			card.y, card.h, m->output->name, m->area.h);
		return false;
	}
	if (!short_output) {
		/* A search that leaves only Bar Position must keep the card
		 * expanded. Clear it to verify the unfiltered last row. */
		const uint32_t keys[] = {KEY_B, KEY_BACKSPACE};
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			uint32_t seq = layer->layer_surface->surface->current.seq;
			dock_key(keyboard, keys[i]);
			if (!dock_layer_redrawn(s, client, layer, seq) ||
			    dock_card_vertical_bounds(layer).h != card.h)
				return false;
		}
	} else {
		/* Reverse traversal goes from search to Go Back, then wraps
		 * to Bar Position and reveals it in the scroller. */
		dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		dock_chord(keyboard, KEY_LEFTSHIFT, KEY_TAB);
		for (int i = 0; i < 20; i++)
			if (!pump(client, s))
				return false;
	}
	/* The last Settings button must now be visible at the bottom. */
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + card.y + card.h - 22;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
	/* Activating the fixture action closes the menu. */
	return dock_wait_dismissal(s, client) && !dock_menu_layer(s);
}

static bool dock_shortcut_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	for (int trial = 0; trial < 4; trial++) {
		s->selmon = m;
		int outside_x = m->area.x + 1, outside_y = m->area.y + m->area.h / 2;
		switch (trial) {
		case 0:
			dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
			break;
		case 1:
			send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 203);
			dock_press(s, pointer, outside_x, outside_y, BTN_RIGHT);
			emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			send_key(keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 207);
			break;
		case 2:
			dock_chord(keyboard, KEY_LEFTCTRL, KEY_F12);
			break;
		case 3: {
			const char *argv[] = {dock, "menu", "toggle", "quicklaunch", NULL};
			tp_spawn_argv(argv);
			break;
		}
		}
		struct tp_layer_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = dock_menu_layer(s);
			if (layer)
				break;
			if (!pump(client, s))
				return false;
		}
		if (!layer || layer->mon != m || s->layer_popup ||
		    s->seat->keyboard_state.focused_surface != layer->layer_surface->surface ||
		    m->area.h - m->usable.h != 34) {
			fprintf(stderr, "dock shortcut route %d failed to map on %s\n",
				trial, m->output->name);
			return false;
		}
		if (!dock_overlay_pixels(layer)) {
			fprintf(stderr, "dock shortcut backdrop or card has incorrect alpha\n");
			return false;
		}
		/* The fixtures give each route a matching row. A search edit and
		 * a focus move must each commit a new buffer. */
		const uint32_t queries[] = {KEY_Q, KEY_B, KEY_P, KEY_T};
		const uint32_t keys[] = {queries[trial], KEY_TAB, KEY_ENTER};
		size_t key_count = trial == 3 ? 3 : 2;
		for (size_t k = 0; k < key_count; k++) {
			uint32_t seq = layer->layer_surface->surface->current.seq;
			dock_key(keyboard, keys[k]);
			if (!dock_layer_redrawn(s, client, layer, seq)) {
				fprintf(stderr, "dock shortcut route %d did not take key %u\n", trial, keys[k]);
				return false;
			}
		}
		if (trial == 1) {
			/* Activate Go back by pointer inside the card, then dismiss outside. */
			int card_top = bottom && m->area.h > 568 ? m->area.h - 534 : 34;
			uint32_t seq = layer->layer_surface->surface->current.seq;
			dock_press(s, pointer, m->area.x + m->area.w / 2,
				m->area.y + card_top + 20, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			if (!dock_layer_redrawn(s, client, layer, seq))
				return false;
		}
		if (trial == 0) {
			dock_chord(keyboard, KEY_LEFTMETA, KEY_SPACE);
		} else if (trial == 1) {
			dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
		} else if (trial == 3 && m != previous_monitor) {
			if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
				return false;
		} else {
			dock_key(keyboard, KEY_ESC);
		}
		for (int i = 0; i < 900 && dock_menu_layer(s); i++)
			if (!pump(client, s)) return false;
		if (dock_menu_layer(s))
			return false;
		if (m == previous_monitor && !dock_wait_dismissal(s, client))
			return false;
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return dock_wait_dismissal(s, client);
}

static pid_t run_prompt_command(const char *dock, const char *verb, const char *payload)
{
	pid_t pid = fork();
	if (pid == 0) {
		execl(dock, dock, "menu", verb, payload, (char *)NULL);
		_exit(127);
	}
	return pid;
}

static bool wait_prompt_command(pid_t pid, int expected, struct tp_server *s,
	struct test_client *client)
{
	if (pid < 0)
		return false;
	for (int i = 0; i < 750; i++) {
		int status;
		pid_t exited = waitpid(pid, &status, WNOHANG);
		if (exited != 0)
			return exited == pid && WIFEXITED(status) && WEXITSTATUS(status) == expected;
		if (!pump(client, s))
			break;
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return false;
}

static bool prompt_result(const char *path, const char *expected)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;
	char result[128];
	size_t size = fread(result, 1, sizeof(result), file);
	bool ok = !ferror(file) && size == strlen(expected) && !memcmp(result, expected, size);
	fclose(file);
	return ok;
}

static bool dock_prompt_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	const char *dock, bool bottom)
{
	struct tp_client *previous = tp_focused(s);
	struct tp_monitor *previous_monitor = s->selmon;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int trial = 0; trial < 8; trial++) {
		s->selmon = m;
		char result[PATH_MAX], done[PATH_MAX], payload[PATH_MAX * 2 + 512];
		snprintf(result, sizeof(result), "%s/result-%d-%d", runtime, bottom, trial);
		snprintf(done, sizeof(done), "%s/done-%d-%d", runtime, bottom, trial);
		FILE *file = fopen(result, "w");
		if (!file || fclose(file) != 0)
			return false;
		bool select = trial == 0 || trial == 1;
		snprintf(payload, sizeof(payload),
			"{\"mode\":\"%s\",\"prompt\":\"Proof\",\"options\":["
			"\"Plain\",\"*\\tSame\\tNorth\",\"+\\tSame\\tSouth\"],"
			"\"width\":310,\"maxHeight\":132,\"selectionFile\":\"%s\",\"doneFile\":\"%s\"}",
			select ? "select" : "input", result, done);
		if (!wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client)) {
			fprintf(stderr, "dock prompt %d could not open\n", trial);
			return false;
		}
		struct tp_layer_surface *layer = NULL;
		for (int i = 0; i < 500; i++) {
			layer = dock_menu_layer(s);
			if (layer)
				break;
			if (!pump(client, s))
				return false;
		}
		if (!layer || layer->mon != m ||
		    s->seat->keyboard_state.focused_surface != layer->layer_surface->surface ||
		    m->area.h - m->usable.h != 34 || access(done, F_OK) == 0) {
			fprintf(stderr, "dock prompt %d: layer=%d output=%d focus=%d reservation=%d done=%d\n",
				trial, layer != NULL, layer && layer->mon == m,
				layer && s->seat->keyboard_state.focused_surface == layer->layer_surface->surface,
				m->area.h - m->usable.h, access(done, F_OK) == 0);
			return false;
		}
		const char *expected = "";
		switch (trial) {
		case 0:
			dock_key(keyboard, KEY_Z);
			dock_key(keyboard, KEY_ENTER);
			for (int i = 0; i < 20; i++)
				if (!pump(client, s))
					return false;
			if (!dock_menu_layer(s) || access(done, F_OK) == 0) {
				fprintf(stderr, "dock prompt: Enter closed the no-match result\n");
				return false;
			}
			dock_key(keyboard, KEY_BACKSPACE);
			dock_key(keyboard, KEY_O);
			dock_key(keyboard, KEY_DOWN);
			dock_key(keyboard, KEY_ENTER);
			expected = "Same\tSouth\n";
			break;
		case 1: {
			int y = bottom ? m->area.h - 34 - 186 : 34;
			dock_press(s, pointer, m->area.x + m->area.w / 2, m->area.y + y + 55, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			expected = "Plain\n";
			break;
		}
		case 2:
			dock_key(keyboard, KEY_SPACE);
			dock_key(keyboard, KEY_X);
			dock_key(keyboard, KEY_SPACE);
			dock_key(keyboard, KEY_ENTER);
			expected = " x \n";
			break;
		case 3:
			dock_key(keyboard, KEY_ENTER);
			expected = "\n";
			break;
		case 4:
			if (!wait_prompt_command(run_prompt_command(dock, "open", "{\"mode\":\"input\"}"),
			    1, s, client) || dock_menu_layer(s) != layer || access(done, F_OK) == 0)
				return false;
			dock_key(keyboard, KEY_X);
			dock_key(keyboard, KEY_ESC);
			break;
		case 5:
			dock_press(s, pointer, m->area.x + 1, m->area.y + m->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			break;
		case 6: {
			char next_done[PATH_MAX];
			snprintf(next_done, sizeof(next_done), "%s/replacement-done-%d", runtime, bottom);
			snprintf(payload, sizeof(payload), "{\"mode\":\"input\","
				"\"selectionFile\":\"%s/replacement-%d\",\"doneFile\":\"%s\"}",
				runtime, bottom, next_done);
			if (!wait_prompt_command(run_prompt_command(dock, "open", payload), 0, s, client) ||
			    access(done, F_OK) != 0 || access(next_done, F_OK) == 0 ||
			    !wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client) ||
			    access(next_done, F_OK) != 0)
				return false;
			break;
		}
		case 7:
			if (bottom) {
				if (!tp_monitor_set_enabled(s, m->output->name, false, NULL, 0))
					return false;
			} else if (!wait_prompt_command(run_prompt_command(dock, "close", NULL), 0, s, client)) {
				return false;
			}
			break;
		}
		for (int i = 0; i < 900 && (dock_menu_layer(s) || access(done, F_OK) != 0); i++)
			if (!pump(client, s))
				return false;
		if (dock_menu_layer(s) || !prompt_result(done, "") || !prompt_result(result, expected)) {
			fprintf(stderr, "dock prompt result failed on %s edge, trial %d\n",
				bottom ? "bottom" : "top", trial);
			return false;
		}
		if (!(bottom && trial == 7) && m == previous_monitor && !dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock prompt %d: focus did not return\n", trial);
			return false;
		}
	}
	if (m->disabled && !tp_monitor_set_enabled(s, m->output->name, true, NULL, 0))
		return false;
	tp_focus(s, previous);
	return dock_wait_dismissal(s, client);
}

static bool dock_legacy_select_trial(struct tp_server *s, struct test_client *client,
	struct wlr_keyboard *keyboard, const char *helper)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	for (int cancel = 0; cancel <= 1; cancel++) {
		char output[PATH_MAX];
		snprintf(output, sizeof(output), "%s/legacy-%d", runtime, cancel);
		pid_t pid = fork();
		if (pid < 0)
			return false;
		if (pid == 0) {
			int fd = open(output, O_CREAT | O_TRUNC | O_WRONLY, 0600);
			if (fd < 0 || dup2(fd, STDOUT_FILENO) < 0 || setenv("TMPDIR", runtime, 1) != 0)
				_exit(127);
			close(fd);
			execl(helper, helper, "Choose", "Plain", "*\tSame\tStable",
				"--", "--width", "310", "--maxheight", "88", (char *)NULL);
			_exit(127);
		}
		for (int i = 0; i < 500 && !dock_menu_layer(s); i++)
			if (!pump(client, s))
				break;
		if (dock_menu_layer(s)) {
			dock_key(keyboard, KEY_DOWN);
			dock_key(keyboard, cancel ? KEY_ESC : KEY_ENTER);
		}
		if (!wait_prompt_command(pid, cancel, s, client) ||
		    !prompt_result(output, cancel ? "" : "Same\tStable\n") ||
		    !dock_wait_dismissal(s, client))
			return false;
	}
	puts("headless: legacy tam-menu-select stdout and cancellation passed");
	return true;
}

static bool dock_write_file(const char *path, const char *text)
{
	FILE *file = fopen(path, "w");
	if (!file)
		return false;
	fputs(text, file);
	return fclose(file) == 0;
}

static uint64_t dock_bar_pixels(struct tp_server *s, struct tp_monitor *m, int y)
{
	struct wlr_surface *surface = NULL;
	tp_client_at(s, m->area.x + 20, y, &surface, NULL, NULL);
	if (!surface || !tp_layer_from_surface(surface) || !surface->buffer)
		return 0;
	struct wlr_buffer *buffer = surface->buffer->source;
	void *pixels;
	uint32_t format;
	size_t stride;
	if (!buffer || !wlr_buffer_begin_data_ptr_access(buffer,
	    WLR_BUFFER_DATA_PTR_ACCESS_READ, &pixels, &format, &stride))
		return 0;
	uint64_t hash = 1;
	for (int row = 0; row < buffer->height; row++) {
		const uint32_t *line = (const uint32_t *)((char *)pixels + stride * row);
		for (int col = 0; col < buffer->width; col++)
			hash = (hash ^ line[col]) * UINT64_C(1099511628211);
	}
	wlr_buffer_end_data_ptr_access(buffer);
	return hash;
}

static bool dock_wait_pixels(struct tp_server *s, struct test_client *client,
	struct tp_monitor *m, int y, uint64_t previous, bool same)
{
	for (int i = 0; i < 900; i++) {
		if (!pump(client, s))
			return false;
		uint64_t pixels = dock_bar_pixels(s, m, y);
		if (pixels && ((pixels == previous) == same))
			return true;
	}
	return false;
}

static struct wlr_xdg_popup *dock_passive_at(struct tp_server *s, int x, int y);

static bool dock_select_mode(struct tp_server *s, struct test_client *client,
		struct wlr_pointer *pointer, int x, int y, enum tp_desktop_mode mode) {
	for (unsigned int i = 0; i < 900 && s->desktop_mode != mode; i++) {
		if (i % 80 == 0) {
			dock_press(s, pointer, x, y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	return s->desktop_mode == mode;
}

static bool dock_widget_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	/* Leave room for Go and all workspace buttons on the fractional output. */
	if (bottom && !tp_monitor_set_mode(s, m->output->name, 560, 480, 0, NULL, 0))
		return false;
	char settings[PATH_MAX], dnd[PATH_MAX], unavailable[PATH_MAX], invalid[PATH_MAX];
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(dnd, sizeof(dnd), "%s/dock-dnd", runtime);
	snprintf(invalid, sizeof(invalid), "%s/dock-tags-invalid", runtime);
	snprintf(unavailable, sizeof(unavailable), "%s/dock-dnd-unavailable", runtime);
	unlink(dnd);
	unlink(unavailable);
	const int x = m->area.x + 72; /* First widget after Go. */
	const int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	const int outside = m->area.y + m->area.h / 2;
	char config[160];
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.workspaces\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	while (s->desktop_mode != TP_DESKTOP_SET) {
		if (!tp_desktop_cycle(s))
			return false;
	}
	if (tp_desktop_count(s) != 4 || !tp_desktop_select(m, 1, false))
		return false;
	for (unsigned int i = 0; i < 550; i++) {
		if (!pump(client, s))
			return false;
	}
	for (unsigned int i = 0; i < 900 && tp_desktop_selection(m) != tp_tag_mask(2); i++) {
		if (i % 80 == 0) {
			if (s->layer_popup)
				dock_key(keyboard, KEY_ESC);
			dock_press(s, pointer, x + 32, y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(m->desktop_index + 3) ||
	    tp_tagview_current(&other->view) != tp_tag_mask(other->desktop_index + 3)) {
		fprintf(stderr, "dock workspace: set selection %u, output masks %u and %u\n",
			tp_desktop_selection(m), tp_tagview_current(&m->view),
			tp_tagview_current(&other->view));
		return false;
	}
	CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, 203);
	struct wlr_xdg_popup *tooltip = NULL;
	for (unsigned int i = 0; i < 900 && !tooltip; i++) {
		if (!pump(client, s))
			return false;
		tooltip = dock_passive_at(s, x, y);
	}
	if (!tooltip || tooltip->current.geometry.height < 45 || s->layer_popup) {
		fputs("dock workspace: expected a multiline set preview\n", stderr);
		return false;
	}
	if (!dock_select_mode(s, client, pointer, x + 4 * 32, y, TP_DESKTOP_MIRROR) ||
	    !dock_select_mode(s, client, pointer, x + 9 * 32, y, TP_DESKTOP_OMARCHY)) {
		fputs("dock workspace: expected mode button after the numbers\n", stderr);
		return false;
	}
	const tp_tags_t other_view = tp_tagview_current(&other->view);
	const tp_tags_t old_view = tp_tagview_current(&m->view);
	unsigned tag = old_view == tp_tag_mask(1) ? 2 : 1;
	for (int i = 0; i < 900 && tp_tagview_current(&m->view) != tp_tag_mask(tag); i++) {
		if (i % 40 == 0) {
			if (s->layer_popup)
				dock_key(keyboard, KEY_ESC);
			dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		}
		if (!pump(client, s))
			return false;
	}
	if (tp_tagview_current(&m->view) != tp_tag_mask(tag) ||
	    tp_tagview_current(&other->view) != other_view || s->layer_popup) {
		fprintf(stderr, "dock workspace: tag %u on %s expected (masks %u and %u, popup %d)\n",
			tag, m->output->name, tp_tagview_current(&m->view),
			tp_tagview_current(&other->view), s->layer_popup != NULL);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 203);
	for (int i = 0; i < 200; i++)
		if (!pump(client, s)) return false;
	uint64_t selected = dock_bar_pixels(s, m, y);
	tp_desktop_select(m, tp_tags_first(old_view), false);
	if (!selected || !dock_wait_pixels(s, client, m, y, selected, false)) {
		fputs("dock workspace: restoring the original tag did not redraw the bar\n", stderr);
		return false;
	}
	for (int i = 0; i < 100; i++)
		if (!pump(client, s)) return false;
	struct tp_client *window = tp_focused(s);
	if (window && window->mon == m) {
		const tp_tags_t previous_tags = window->tags;
		uint64_t pixels = dock_bar_pixels(s, m, y);
		tp_client_set_tags(window, previous_tags | tp_tag_mask(5));
		bool changed = pixels && dock_wait_pixels(s, client, m, y, pixels, false);
		tp_client_set_tags(window, previous_tags);
		if (!changed) {
			fputs("dock workspace: external occupancy update did not reach the bar\n", stderr);
			return false;
		}
	}
	if (!dock_write_file(invalid, ""))
		return false;
	for (int i = 0; i < 700; i++)
		if (!pump(client, s)) return false;
	dock_press(s, pointer, x + (tag == 2 ? 34 : 0), y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
	for (int i = 0; i < 60; i++)
		if (!pump(client, s)) return false;
	if (tp_tagview_current(&m->view) != old_view || s->layer_popup || unlink(invalid) < 0) {
		fputs("dock workspace: invalid snapshot left a workspace enabled\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 203);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"tamlinux.indicators\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{\"items\":[\"Dnd\"]}}}") ||
	    !dock_write_file(layout, config))
		return false;
	for (int i = 0; i < 700; i++)
		if (!pump(client, s)) return false;
	uint64_t hidden = dock_bar_pixels(s, m, y);
	tp_cursor_warp(s->cursor, &pointer->base, m->area.x + m->area.w - 20, y);
	emit_motion(s, pointer, 0, 0, 204);
	if (!hidden || !dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: entering the bar did not reveal DND\n", stderr);
		return false;
	}
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	if (access(dnd, F_OK) != 0 || s->layer_popup) {
		fputs("dock indicators: revealed DND did not invoke its helper\n", stderr);
		return false;
	}
	for (int i = 0; i < 150; i++)
		if (!pump(client, s)) return false;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	for (int i = 0; i < 900 && access(dnd, F_OK) == 0; i++)
		if (!pump(client, s)) return false;
	if (access(dnd, F_OK) == 0) {
		fputs("dock indicators: second press did not clear DND\n", stderr);
		return false;
	}
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 207);
	if (!dock_wait_pixels(s, client, m, y, hidden, true)) {
		fputs("dock indicators: leaving the bar did not hide inactive DND\n", stderr);
		return false;
	}
	if (!dock_write_file(unavailable, "") ||
	    !dock_write_file(settings, "{\"version\":1,\"entries\":{\"tamlinux.indicators\":{"
		"\"alwaysShow\":true,\"indicators\":[{\"id\":\"Dnd\"}]}}}") ||
	    !dock_wait_pixels(s, client, m, y, hidden, false)) {
		fputs("dock indicators: alwaysShow did not display DND after reload\n", stderr);
		return false;
	}
	for (int i = 0; i < 150; i++)
		if (!pump(client, s)) return false;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	for (int i = 0; i < 200; i++)
		if (!pump(client, s)) return false;
	bool ok = access(dnd, F_OK) != 0 && !s->layer_popup;
	if (!ok)
		fputs("dock indicators: unavailable DND accepted a press\n", stderr);
	unlink(unavailable);
	if (!ok)
		return false;
	/* The same inactive control remains keyboard reachable when displaced. */
	struct tp_monitor *narrow = bottom ? m : other;
	if (bottom && !tp_monitor_set_mode(s, narrow->output->name, 440, 480, 0, NULL, 0))
		return false;
	FILE *file = fopen(layout, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"tamlinux.indicators\"",
		bottom ? "bottom" : "top");
	for (int i = 0; i < 12; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("],\"center\":[\"fred.clock\"]}}", file);
	if (fclose(file) != 0)
		return false;
	for (int i = 0; i < 700; i++)
		if (!pump(client, s)) return false;
	int popup_x, popup_y;
	struct wlr_xdg_popup *popup = dock_open_at(s, client, pointer, narrow, bottom,
		&popup_x, &popup_y);
	if (!popup) {
		fputs("dock indicators: Overflow did not open\n", stderr);
		return false;
	}
	uint32_t seq = popup->base->surface->current.seq;
	dock_key(keyboard, KEY_TAB);
	if (!dock_redrawn(s, client, popup, popup_x, popup_y, seq))
		return false;
	dock_key(keyboard, KEY_ENTER);
	for (int i = 0; i < 900 && access(dnd, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	ok = access(dnd, F_OK) == 0;
	if (!ok)
		fputs("dock indicators: Overflow did not activate DND by keyboard\n", stderr);
	dock_key(keyboard, KEY_ESC);
	unlink(dnd);
	unlink(settings);
	return ok && dock_wait_dismissal(s, client);
}

static void find_passive_popup_leaf(struct tp_scene_node *leaf, int lx, int ly,
	void *data)
{
	(void)lx;
	(void)ly;
	struct wlr_surface *surface = tp_scene_node_surface(leaf);
	if (!surface)
		return;
	struct wlr_xdg_popup *popup = wlr_xdg_popup_try_from_wlr_surface(surface);
	if (popup && !popup->seat)
		*(struct wlr_xdg_popup **)data = popup;
}

static struct wlr_xdg_popup *dock_passive_at(struct tp_server *s, int x, int y)
{
	struct wlr_surface *surface = NULL;
	tp_client_at(s, x, y, &surface, NULL, NULL);
	struct tp_layer_surface *bar = surface ? tp_layer_from_surface(surface) : NULL;
	struct wlr_xdg_popup *popup = NULL;
	if (bar && bar->tp_popup_tree)
		tp_scene_visit_node(bar->tp_popup_tree, 0, 0, find_passive_popup_leaf,
			&popup);
	return popup;
}

static bool version_popup_fits(struct wlr_xdg_popup *popup, struct tp_monitor *m, bool bottom)
{
	if (!popup)
		return false;
	struct tp_rect box = {.x = popup->current.geometry.x,
		.y = popup->current.geometry.y,
		.w = popup->current.geometry.width,
		.h = popup->current.geometry.height};
	return box.x >= 0 && box.x + box.w <= m->area.w &&
		(bottom ? box.y == -box.h : box.y == 34) &&
		box.h + 34 <= m->area.h &&
		pixman_region32_not_empty(&popup->base->surface->input_region);
}

static bool dock_version_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout,
	const char *notes, bool bottom)
{
	char settings[PATH_MAX], config[256];
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	snprintf(settings, sizeof(settings), "%s/tamlinux", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell", runtime);
	if (mkdir(settings, 0700) < 0 && errno != EEXIST)
		return false;
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.tamversion\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config) || !dock_write_file(notes,
	    "Tamlinux 0.7.8-a version notes\n\nFirst.\nSecond.\nThird.\nFourth.\nFifth.\nSixth.\n"))
		return false;
	int x = m->area.x + 72; /* First widget after Go. */
	int y = m->area.y + (bottom ? m->area.h - 15 : 15);
	int outside = m->area.y + m->area.h / 2;
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 219);
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	uint64_t before = dock_bar_pixels(s, m, y);
	if (!before || !dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.tamversion\":{\"milestoneVersion\":\"0.7.8\"}}}") ||
	    !dock_wait_pixels(s, client, m, y, before, false))
		return false;
	int inside = y + (bottom ? -28 : 28);
	/* Hover opens the notes panel ephemeral with focus. */
	struct wlr_xdg_popup *popup = dock_hover_panel(s, client, pointer,
		x, y, inside, 220);
	if (!version_popup_fits(popup, m, bottom) || !dock_popup_focused(s, popup)) {
		struct tp_rect box = popup ? (struct tp_rect){.x = popup->current.geometry.x, .y = popup->current.geometry.y, .w = popup->current.geometry.width, .h = popup->current.geometry.height} : (struct tp_rect){0};
		fprintf(stderr, "dock version: hover popup %d at %d,%d %dx%d, grab %d, focus %d\n",
			popup != NULL, box.x, box.y, box.w, box.h, s->layer_popup != NULL,
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
/* Mouse out closes the untouched ephemeral panel. */
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock version: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}
/* Hover again, then click inside pins it: parking out keeps it open. */
	popup = dock_hover_panel(s, client, pointer, x, y, inside, 221);
	if (!popup || !dock_popup_focused(s, popup)) {
		fputs("dock version: hover did not reopen the notes panel\n", stderr);
		return false;
	}
	dock_press(s, pointer, x, inside, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 222);
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: inside click did not pin the panel\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the pinned panel\n", stderr);
		return false;
	}
/* Right-click opens the panel permanent. */
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 223);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: right-click did not open a focused panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: right-click panel was not permanent\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	if (!dock_wait_dismissal(s, client)) {
		fputs("dock version: Escape did not close the right-click panel\n", stderr);
		return false;
	}
/* Click opens the panel permanent; an outside click closes it. */
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 224);
	popup = NULL;
	for (int i = 0; i < 400 && !popup; i++) {
		if (!pump(client, s)) return false;
		popup = dock_popup_at(s, x, inside);
	}
	if (!version_popup_fits(popup, m, bottom) || !dock_popup_focused(s, popup)) {
		fputs("dock version: click did not open a focused notes panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) return false;
	if (!dock_popup_focused(s, popup)) {
		fputs("dock version: click panel was not permanent\n", stderr);
		return false;
	}
	dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2,
		BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 225);
	for (int i = 0; i < 900 && (s->layer_popup ||
	    client->keyboard_focus != client->windows[0].surface); i++)
		if (!pump(client, s)) return false;
	if (s->layer_popup || client->keyboard_focus != client->windows[0].surface) {
		fprintf(stderr, "dock version: outside click left popup %d focus %d\n",
			s->layer_popup != NULL,
			client->keyboard_focus == client->windows[0].surface);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y)) {
		fputs("dock version: final park failed\n", stderr);
		return false;
	}

/* Reload and push the widget into Overflow. */
	FILE *file = fopen(layout, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.tamversion\"",
		bottom ? "bottom" : "top");
	for (int i = 0; i < 12; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("],\"center\":[\"fred.clock\"]}}", file);
	if (fclose(file) != 0)
		return false;
	for (int i = 0; i < 700; i++)
		if (!pump(client, s)) return false;
	if (dock_passive_at(s, x, y))
		return false;
	int px, py;
	popup = dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || s->layer_popup != popup)
		return false;
	const uint32_t keys[] = { KEY_TAB, KEY_ENTER, KEY_ENTER, KEY_ENTER };
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		uint32_t seq = popup->base->surface->current.seq;
		dock_key(keyboard, keys[i]);
		if (!dock_redrawn(s, client, popup, px, py, seq))
			return false;
	}
	dock_key(keyboard, KEY_ESC);
	return unlink(settings) == 0 && dock_wait_dismissal(s, client);
}

static bool dock_clock_cache(const char *runtime)
{
	char path[PATH_MAX], key[16], json[512];
	const char *const dirs[] = { "tamlinux", "tamlinux/clock", "tamlinux/shell" };
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(path, sizeof(path), "%s/%s", runtime, dirs[i]);
		if (mkdir(path, 0700) < 0 && errno != EEXIST)
			return false;
	}
	time_t now = time(NULL);
	struct tm day;
	if (!localtime_r(&now, &day) || !strftime(key, sizeof(key), "%F", &day))
		return false;
	snprintf(json, sizeof(json), "{\"updatedAt\":%lld,\"events\":[{"
		"\"summary\":\"Meet\",\"account\":\"Test\","
		"\"dateKey\":\"%s\",\"startTs\":%lld,\"endTs\":%lld}]}",
		(long long)now, key, (long long)now + 1200, (long long)now + 1800);
	snprintf(path, sizeof(path), "%s/tamlinux/clock/events.json", runtime);
	return dock_write_file(path, json) && chmod(path, 0600) == 0;
}

static bool dock_clock_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char settings[PATH_MAX], zone[PATH_MAX], config[256];
	snprintf(settings, sizeof(settings), "%s/tamlinux/shell/settings.json", runtime);
	snprintf(zone, sizeof(zone), "%s/clock-zone", runtime);
	unlink(zone);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"layout\":{\"center\":[\"fred.clock\"]}}",
		bottom ? "bottom" : "top");
	if (!dock_write_file(settings,
	    "{\"version\":1,\"entries\":{\"fred.clock\":{\"format\":\"HH:mm\"}}}") ||
	    !dock_write_file(layout, config))
		return false;
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	int x = m->area.x + m->area.w / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int other_y = other->area.y + (bottom ? other->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	uint64_t first = dock_bar_pixels(s, m, y), second = dock_bar_pixels(s, other, other_y);
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 231);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	if (!first || !second || !dock_wait_pixels(s, client, m, y, first, false) ||
	    !dock_wait_pixels(s, client, other, other_y, second, false) || s->layer_popup)
		return false;
	FILE *file = fopen(settings, "r");
	char content[512] = {0};
	if (!file)
		return false;
	fread(content, 1, sizeof(content) - 1, file);
	fclose(file);
	if (!strstr(content, "h:mm AP"))
		return false;

	const uint32_t gestures[] = { BTN_LEFT, BTN_MIDDLE };
	for (size_t i = 0; i < sizeof(gestures) / sizeof(gestures[0]); i++) {
		dock_press(s, pointer, x, y, gestures[i]);
		struct wlr_xdg_popup *popup = NULL;
		for (int n = 0; n < 400 && !popup; n++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		emit_button(s, pointer, gestures[i], WL_POINTER_BUTTON_STATE_RELEASED, 232);
		if (!popup || !popup->seat || s->seat->keyboard_state.focused_surface != popup->base->surface)
			return false;
		struct tp_rect geometry = {.x = popup->current.geometry.x,
			.y = popup->current.geometry.y,
			.w = popup->current.geometry.width,
			.h = popup->current.geometry.height};
		if (geometry.x < 0 || geometry.x + geometry.w > m->area.w ||
		    (bottom ? geometry.y != -geometry.h : geometry.y != 34))
			return false;
		if (i == 0) {
			uint32_t seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_ENTER);
			if (!dock_redrawn(s, client, popup, x, inside, seq)) return false;
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 233);
		} else {
			const uint32_t keys[] = { KEY_U, KEY_T, KEY_C, KEY_TAB, KEY_TAB, KEY_ENTER };
			for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
				dock_key(keyboard, keys[k]);
				for (int n = 0; n < 30; n++)
					if (!pump(client, s)) return false;
			}
			if (!dock_park_edge(s, client, pointer, m, y))
				return false;
			for (int n = 0; n < 400 && access(zone, F_OK) != 0; n++)
				if (!pump(client, s)) return false;
			if (access(zone, F_OK) != 0) return false;
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client))
			return false;
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	file = fopen(layout, "w");
	if (!file)
		return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.clock\"",
		bottom ? "bottom" : "top");
	for (int i = 0; i < 18; i++)
		fputs(",\"app:fixture.desktop\"", file);
	fputs("]}}", file);
	if (fclose(file) != 0)
		return false;
	struct tp_monitor *narrow = bottom ? m : other;
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	int px, py;
	struct wlr_xdg_popup *popup = dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || s->layer_popup != popup)
		return false;
	const uint32_t keys[] = { KEY_TAB, KEY_ENTER, KEY_ENTER, KEY_TAB };
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		uint32_t seq = popup->base->surface->current.seq;
		dock_key(keyboard, keys[i]);
		if (!dock_redrawn(s, client, popup, px, py, seq))
			return false;
	}
	dock_key(keyboard, KEY_ESC);
	return unlink(settings) == 0 && dock_wait_dismissal(s, client);
}

static bool dock_weather_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-weather-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.weather\","
		"\"layout\":{\"center\":[\"fred.weather\"]}}", bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 240);
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	/* Hover opens the forecast ephemeral with focus; mouse out closes it. */
	struct wlr_xdg_popup *hover = dock_hover_panel(s, client, pointer,
		x, y, inside, 241);
	if (!version_popup_fits(hover, m, bottom) || !dock_popup_focused(s, hover)) {
		fputs("dock weather: hover did not open a focused forecast\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock weather: mouse-out did not close the ephemeral forecast\n", stderr);
		return false;
	}

	dock_press(s, pointer, x, y, BTN_MIDDLE);
	emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 242);
	if (!pump(client, s) || s->layer_popup || access(notice, F_OK) == 0)
		return false;
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 243);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char headline[128];
	if (!file) {
		fputs("dock weather: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Fixture City, Maine 50°F\n") == 0;
	fclose(file);
	if (!correct || s->layer_popup) {
		fputs("dock weather: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 2; trial++) {
		struct wlr_xdg_popup *popup = NULL;
		dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 244);
		if (!popup || !popup->seat || s->seat->keyboard_state.focused_surface != popup->base->surface) {
			fprintf(stderr, "dock weather: forecast popup not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = {.x = popup->current.geometry.x,
			.y = popup->current.geometry.y,
			.w = popup->current.geometry.width,
			.h = popup->current.geometry.height};
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock weather: forecast bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not open\n", stderr);
				return false;
			}
			seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock weather: location editor did not dismiss\n", stderr);
				return false;
			}
			dock_key(keyboard, KEY_ESC);
		} else {
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 245);
		}
		if (!dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock weather: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	file = fopen(layout, "w");
	if (!file) return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.weather\"", bottom ? "bottom" : "top");
	for (int i = 0; i < 18; i++) fputs(",\"app:fixture.desktop\"", file);
	fputs("]}}", file);
	if (fclose(file) != 0) return false;
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	int px, py;
	struct wlr_xdg_popup *popup = dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || popup != s->layer_popup) {
		fputs("dock weather: Overflow did not open\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_TAB);
	uint32_t seq = popup->base->surface->current.seq;
	dock_key(keyboard, KEY_ENTER);
	if (!dock_redrawn(s, client, popup, px, py, seq)) {
		fputs("dock weather: forecast did not open from Overflow\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	return dock_wait_dismissal(s, client);
}

/* Native tides: passive hover, middle refresh, right-click notice, the
 * inward panel with its location editor and keyboard curve scrubbing, and
 * the same panel from Overflow. */
static bool dock_tides_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom)
{
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	char config[256], notice[PATH_MAX];
	snprintf(notice, sizeof(notice), "%s/dock-tides-notice", runtime);
	unlink(notice);
	snprintf(config, sizeof(config),
		"{\"position\":\"%s\",\"centerAnchor\":\"fred.tides\","
		"\"layout\":{\"center\":[\"fred.tides\"]}}", bottom ? "bottom" : "top");
	if (!dock_write_file(layout, config))
		return false;
	int x = m->area.x + m->area.w / 2;
	int outside = m->area.y + m->area.h / 2;
	int y = m->area.y + (bottom ? m->area.h - 12 : 12);
	int inside = y + (bottom ? -28 : 28);
	tp_cursor_warp(s->cursor, &pointer->base, x, outside);
	emit_motion(s, pointer, 0, 0, 250);
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	/* Hover opens the tides panel ephemeral with focus; mouse out closes it. */
	struct wlr_xdg_popup *hover = dock_hover_panel(s, client, pointer,
		x, y, inside, 251);
	if (!version_popup_fits(hover, m, bottom) || !dock_popup_focused(s, hover)) {
		fputs("dock tides: hover did not open a focused panel\n", stderr);
		return false;
	}
	if (!dock_park_edge(s, client, pointer, m, y) ||
	    !dock_wait_dismissal(s, client)) {
		fputs("dock tides: mouse-out did not close the ephemeral panel\n", stderr);
		return false;
	}

	dock_press(s, pointer, x, y, BTN_MIDDLE);
	emit_button(s, pointer, BTN_MIDDLE, WL_POINTER_BUTTON_STATE_RELEASED, 252);
	if (!pump(client, s) || s->layer_popup || access(notice, F_OK) == 0)
		return false;
	dock_press(s, pointer, x, y, BTN_RIGHT);
	emit_button(s, pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 253);
	if (!dock_park_edge(s, client, pointer, m, y))
		return false;
	for (int i = 0; i < 400 && access(notice, F_OK) != 0; i++)
		if (!pump(client, s)) return false;
	FILE *file = fopen(notice, "r");
	char title[64], headline[128];
	if (!file) {
		fputs("dock tides: right-click did not notify\n", stderr);
		return false;
	}
	bool correct = fgets(title, sizeof(title), file) && strcmp(title, "Tides\n") == 0 &&
		fgets(headline, sizeof(headline), file) &&
		strcmp(headline, "Tides for Fixture Bay, Maine\n") == 0;
	fclose(file);
	if (!correct || s->layer_popup) {
		fputs("dock tides: unexpected notification or popup\n", stderr);
		return false;
	}

	for (int trial = 0; trial < 2; trial++) {
		struct wlr_xdg_popup *popup = NULL;
		dock_press(s, pointer, x, y, BTN_LEFT);
		for (int i = 0; i < 400 && !popup; i++) {
			if (!pump(client, s)) return false;
			popup = dock_popup_at(s, x, inside);
		}
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 254);
		if (!popup || !popup->seat || s->seat->keyboard_state.focused_surface != popup->base->surface) {
			fprintf(stderr, "dock tides: panel not focused (%d)\n", popup != NULL);
			return false;
		}
		struct tp_rect bounds = {.x = popup->current.geometry.x,
			.y = popup->current.geometry.y,
			.w = popup->current.geometry.width,
			.h = popup->current.geometry.height};
		if (bounds.x < 0 || bounds.x + bounds.w > m->area.w ||
		    (bottom ? bounds.y != -bounds.h : bounds.y != 34)) {
			fprintf(stderr, "dock tides: panel bounds %d,%d %dx%d\n",
				bounds.x, bounds.y, bounds.w, bounds.h);
			return false;
		}
		if (trial == 0) {
			uint32_t seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_ENTER); /* Open the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not open\n", stderr);
				return false;
			}
			seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_ESC); /* Cancel the location editor. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: location editor did not dismiss\n", stderr);
				return false;
			}
			/* Location, Units, Refresh, Notify, then the curve. */
			for (int i = 0; i < 4; i++)
				dock_key(keyboard, KEY_TAB);
			for (int i = 0; i < 50; i++)
				if (!pump(client, s)) return false;
			seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_RIGHT); /* Scrub the curve forward. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not scrub by keyboard\n", stderr);
				return false;
			}
			seq = popup->base->surface->current.seq;
			dock_key(keyboard, KEY_HOME); /* Back to now. */
			if (!dock_redrawn(s, client, popup, x, inside, seq)) {
				fputs("dock tides: curve did not return to now\n", stderr);
				return false;
			}
			dock_key(keyboard, KEY_ESC);
		} else {
			dock_press(s, pointer, other->area.x + 10, other->area.y + other->area.h / 2, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 255);
		}
		if (!dock_wait_dismissal(s, client)) {
			fprintf(stderr, "dock tides: dismissal %d did not return focus\n", trial);
			return false;
		}
		if (!dock_park_edge(s, client, pointer, m, y))
			return false;
	}

	file = fopen(layout, "w");
	if (!file) return false;
	fprintf(file, "{\"position\":\"%s\",\"layout\":{\"left\":[\"fred.tides\"", bottom ? "bottom" : "top");
	for (int i = 0; i < 18; i++) fputs(",\"app:fixture.desktop\"", file);
	fputs("]}}", file);
	if (fclose(file) != 0) return false;
	for (int i = 0; i < 650; i++)
		if (!pump(client, s)) return false;
	int px, py;
	struct wlr_xdg_popup *popup = dock_open_at(s, client, pointer, narrow, bottom, &px, &py);
	if (!popup || popup != s->layer_popup) {
		fputs("dock tides: Overflow did not open\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_TAB);
	uint32_t seq = popup->base->surface->current.seq;
	dock_key(keyboard, KEY_ENTER);
	if (!dock_redrawn(s, client, popup, px, py, seq)) {
		fputs("dock tides: panel did not open from Overflow\n", stderr);
		return false;
	}
	dock_key(keyboard, KEY_ESC);
	return dock_wait_dismissal(s, client);
}

static bool go_test_failed(int line)
{
	fprintf(stderr, "Go seat check failed at line %d\n", line);
	return false;
}

static bool dock_go_hover_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard,
	struct tp_monitor *m, bool bottom)
{
	int x = m->area.x + 20;
	int bar = m->area.y + (bottom ? m->area.h - 16 : 16);
	int inside = m->area.y + (bottom ? m->area.h - 36 : 36);
	for (int pin = 0; pin < 3; pin++) {
		struct wlr_xdg_popup *popup =
			dock_hover_panel(s, client, pointer, x, bar, inside, 210);
		if (!popup)
			return go_test_failed(__LINE__);
		tp_cursor_warp(s->cursor, &pointer->base, x, inside);
		emit_motion(s, pointer, 0, 0, 211);
		for (int i = 0; i < 90; i++)
			if (!pump(client, s))
				return go_test_failed(__LINE__);
		if (!dock_popup_focused(s, popup))
			return go_test_failed(__LINE__);
		if (pin == 1) {
			dock_press(s, pointer, x, inside, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 212);
		}
		if (pin == 2)
			dock_key(keyboard, KEY_G);
		if (!dock_park_edge(s, client, pointer, m, bar))
			return go_test_failed(__LINE__);
		if (pin) {
			if (!dock_popup_focused(s, popup))
				return go_test_failed(__LINE__);
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client))
			return go_test_failed(__LINE__);
	}
	return true;
}

static bool dock_desktop_open(struct tp_server *s)
{
	return s->focused_layer && !strcmp(s->focused_layer->layer_surface->namespace,
		"org.tamlinux.dock.go");
}

static bool dock_desktop_trial(struct tp_server *s, struct test_client *client,
	struct wlr_pointer *pointer, struct wlr_keyboard *keyboard,
	struct tp_monitor *primary, struct tp_monitor *empty, bool bottom_bar)
{
	int x = empty->area.x + empty->area.w - 4;
	int y = empty->area.y + empty->area.h / 2;
	struct tp_client *app = tp_focused(s);
	if (!app || app->mon != primary)
		return go_test_failed(__LINE__);
	int app_x, app_y;
	if (!app->tp_content ||
		!tp_scene_node_coords(app->tp_content, &app_x, &app_y))
		return go_test_failed(__LINE__);
	/* The test toplevel attaches a 2×2 buffer. */
	app_x++;
	app_y++;
	struct wlr_surface *hit = NULL;
	tp_client_at(s, app_x, app_y, &hit, NULL, NULL);
	if (hit != tp_client_surface(app))
		return go_test_failed(__LINE__);
	for (int trial = 0; trial < 2; trial++) {
		dock_press(s, pointer, x, y, BTN_LEFT);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 202);
		/* Moving immediately must not retarget Go to the primary output. */
		tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
		emit_motion(s, pointer, 0, 0, 203);
		for (int i = 0; i < 400 && !dock_desktop_open(s); i++)
			if (!pump(client, s))
				return go_test_failed(__LINE__);
		if (!dock_desktop_open(s) || s->focused_layer->mon != empty)
			return go_test_failed(__LINE__);
		if (trial == 0) {
			/* The short display compresses Go to the usable height. */
			int inside = empty->area.y + empty->area.h - (bottom_bar ? 36 : 2);
			/* The initial layer configure uses the work area. Wait for the
			 * full-output configure after the non-reserving zone applies. */
			struct wlr_surface *surface = s->focused_layer->layer_surface->surface;
			for (int i = 0; i < 200 && surface->current.height != empty->area.h; i++)
				if (!pump(client, s))
					return go_test_failed(__LINE__);
			if (surface->current.height != empty->area.h)
				return go_test_failed(__LINE__);
			dock_press(s, pointer, x, inside, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
			for (int i = 0; i < 30; i++)
				if (!pump(client, s))
					return go_test_failed(__LINE__);
			if (!dock_desktop_open(s))
				return go_test_failed(__LINE__);
			unsigned buttons = client->pointer_buttons;
			dock_press(s, pointer, app_x, app_y, BTN_LEFT);
			emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 205);
			if (!dock_wait_dismissal(s, client) || client->pointer_buttons != buttons)
				return go_test_failed(__LINE__);
		} else {
			/* Exclusive layer focus selects its output when it maps.
			 * Move back to the app output before testing focus return. */
			tp_cursor_warp(s->cursor, &pointer->base, app_x, app_y);
			emit_motion(s, pointer, 0, 0, 207);
			dock_key(keyboard, KEY_ESC);
		}
		if (!dock_wait_dismissal(s, client) || dock_desktop_open(s))
			return go_test_failed(__LINE__);
	}
	dock_press(s, pointer, app_x, app_y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 206);
	for (int i = 0; i < 80; i++)
		if (!pump(client, s))
			return go_test_failed(__LINE__);
	if (dock_desktop_open(s))
		return go_test_failed(__LINE__);

	/* Go fits below the original click on the wide display and shifts left
	 * at the right edge. Probe just inside and just above the expected card. */
	x = primary->area.x + primary->area.w - 4;
	y = primary->area.y + 100;
	dock_press(s, pointer, x, y, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 208);
	for (int i = 0; i < 400; i++) {
		if (dock_desktop_open(s) &&
		    s->focused_layer->layer_surface->surface->current.height == primary->area.h)
			break;
		if (!pump(client, s))
			return go_test_failed(__LINE__);
	}
	if (!dock_desktop_open(s) || s->focused_layer->mon != primary)
		return go_test_failed(__LINE__);
	dock_press(s, pointer, x, y + 499, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 209);
	for (int i = 0; i < 30; i++)
		if (!pump(client, s))
			return go_test_failed(__LINE__);
	if (!dock_desktop_open(s))
		return go_test_failed(__LINE__);
	dock_press(s, pointer, x, y - 1, BTN_LEFT);
	emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 210);
	return dock_wait_dismissal(s, client) && !dock_desktop_open(s);
}

static int test_dock_popup(struct tp_server *s, struct wlr_pointer *pointer,
	struct wlr_keyboard *keyboard, const char *dock, const char *menu, const char *preview)
{
	struct test_client client = { .shm_fd = -1 };
	struct tp_monitor *primary = s->selmon;
	pid_t child = -1;
	int result = 1;

	client.display = wl_display_connect(NULL);
	if (!client.display || !primary)
		goto cleanup;
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &registry_listener, &client);
	for (int i = 0; i < 200 && !globals_ready(&client); i++)
		if (!pump(&client, s)) goto cleanup;
	if (!globals_ready(&client) || create_shm_buffer(&client) < 0)
		goto cleanup;
	configure_window(&client, &client.windows[0], "before-go");
	for (int i = 0; i < 200 && !client.keyboard_focus; i++)
		if (!pump(&client, s)) goto cleanup;
	if (client.keyboard_focus != client.windows[0].surface)
		goto cleanup;

	struct wlr_output *output = tp_headless_add_output(primary->output->backend, 440, 480);
	if (!output || !output->data || !tp_monitor_set_scale(s, output->name, 1.25))
		goto cleanup;
	struct tp_monitor *narrow = output->data;
	const char *runtime = getenv("XDG_RUNTIME_DIR");
	if (preview) {
		char path[PATH_MAX * 2];
		const char *slash = strrchr(dock, '/');
		if (!slash || snprintf(path, sizeof(path), "%.*s:%s",
				(int)(slash - dock), dock, getenv("PATH")) >= (int)sizeof(path) ||
		    setenv("PATH", path, 1) != 0 ||
		    !tp_lua_load_file(s->lua, preview, true, &s->settings, &s->settings))
			goto cleanup;
	}
	const char *weather_fixture = getenv("TAM_DOCK_WEATHER_FIXTURE");
	const char *tides_fixture = getenv("TAM_DOCK_TIDES_FIXTURE");
	const char *fixtures[] = {weather_fixture, tides_fixture};
	for (size_t f = 0; f < sizeof(fixtures) / sizeof(fixtures[0]); f++) {
		if (!fixtures[f])
			continue;
		pid_t seed = fork();
		if (seed == 0) {
			execl(fixtures[f], fixtures[f], runtime, (char *)NULL);
			_exit(127);
		}
		int status;
		if (seed < 0 || waitpid(seed, &status, 0) != seed || !WIFEXITED(status) || WEXITSTATUS(status))
			goto cleanup;
	}
	char layout[PATH_MAX], hidden[PATH_MAX], version_notes[PATH_MAX];
	snprintf(version_notes, sizeof(version_notes), "%s/dock-version-notes", runtime);
	snprintf(layout, sizeof(layout), "%s/dock-layout.json", runtime);
	const char *dirs[] = {".local", ".local/state", ".local/state/tamlinux",
		".local/state/tamlinux/toggles"};
	for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
		snprintf(hidden, sizeof(hidden), "%s/%s", runtime, dirs[i]);
		if (mkdir(hidden, 0700) < 0 && errno != EEXIST)
			goto cleanup;
	}
	snprintf(hidden, sizeof(hidden), "%s/.local/state/tamlinux/toggles/bar-off", runtime);
	char desktop[PATH_MAX];
	snprintf(desktop, sizeof(desktop), "%s/applications", runtime);
	if (mkdir(desktop, 0700) < 0 && errno != EEXIST)
		goto cleanup;
	snprintf(desktop, sizeof(desktop), "%s/applications/fixture.desktop", runtime);
	FILE *entry = fopen(desktop, "w");
	if (!entry)
		goto cleanup;
	fputs("[Desktop Entry]\nType=Application\nName=P\nExec=/usr/bin/true\n", entry);
	if (fclose(entry) != 0)
		goto cleanup;
	if (getenv("TAM_DOCK_TEST_TIMEZONE") && !dock_clock_cache(runtime))
		goto cleanup;
	for (int bottom = 0; bottom < 2; bottom++) {
		struct tp_monitor *m = bottom ? narrow : primary;
		if (!dock_layout(layout, bottom))
			goto cleanup;
		child = fork();
		if (child == 0) {
			sigset_t mask;
			sigemptyset(&mask);
			sigprocmask(SIG_SETMASK, &mask, NULL);
			setenv("HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CONFIG_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_DATA_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("XDG_CACHE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			setenv("TAMLINUX_CLOCK_OFFLINE", "1", 1);
			setenv("TAMLINUX_WEATHER_OFFLINE", "1", 1);
			setenv("TAMLINUX_TIDES_OFFLINE", "1", 1);
			const char *weather_bin = getenv("TAM_DOCK_WEATHER_BIN");
			if ((weather_fixture || tides_fixture) && weather_bin) {
				setenv("TAMLINUX_BIN", weather_bin, 1);
				setenv("XDG_STATE_HOME", getenv("XDG_RUNTIME_DIR"), 1);
			}
			setenv("TAMLINUX_BAR_EXCLUSIVE", "1", 1);
			setenv("TAMLINUX_BAR_LAYOUT", layout, 1);
			if (getenv("TAM_DOCK_VERSION_PROOF")) {
				setenv("TAMLINUX_VERSION", "0.7.8-a", 1);
				setenv("TAMLINUX_VERSION_NOTES", version_notes, 1);
			}
			unsetenv("TAMLINUX_OUTPUT");
			if (preview)
				execl(dock, dock, "--menu", menu, "--menu-control", (char *)NULL);
			else
				execl(dock, dock, "--menu", menu, (char *)NULL);
			_exit(127);
		}
		if (child < 0)
			goto cleanup;
		for (int i = 0; i < 200 && m->area.h - m->usable.h != 34; i++)
			if (!pump(&client, s)) goto cleanup;
		if (m->area.h - m->usable.h != 34)
			goto cleanup;
		if (!dock_go_hover_trial(s, &client, pointer, keyboard, m, bottom) ||
		    !dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, bottom)) {
			fprintf(stderr, "headless: Go entry points failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		for (int trial = 0; trial < (bottom ? 7 : 5); trial++) {
			int bar_y = m->area.y + (bottom ? m->area.h - 10 : 10);
			int popup_y = m->area.y + (bottom ? m->area.h - 39 : 39);
			bool right = trial % 2;
			int x = m->area.x + (right ? m->area.w - 2 : 1);
			unsigned button = right ? BTN_RIGHT : BTN_LEFT;
			dock_press(s, pointer, x, bar_y, button);
			struct wlr_xdg_popup *popup = NULL;
			for (int i = 0; i < 200 && !popup; i++) {
				if (!pump(&client, s)) goto cleanup;
				popup = dock_popup_at(s, x, popup_y);
			}
			emit_button(s, pointer, button, WL_POINTER_BUTTON_STATE_RELEASED, 202);
			if (!popup || !popup->seat || s->seat->keyboard_state.focused_surface !=
					popup->base->surface) {
				fprintf(stderr, "Go %s: popup %d, grab %d, keyboard focus %d\n",
					bottom ? "bottom" : "top", popup != NULL, popup && popup->seat,
					popup && s->seat->keyboard_state.focused_surface == popup->base->surface);
				goto cleanup;
			}
			struct tp_rect box = {.x = popup->current.geometry.x,
				.y = popup->current.geometry.y,
				.w = popup->current.geometry.width,
				.h = popup->current.geometry.height};
			if (box.x < 0 || box.x + box.w > m->area.w ||
			    (bottom ? box.y != -box.h : box.y != 34) ||
			    box.h + 34 > m->area.h)
				goto cleanup;
			switch (trial) {
			case 0: {
				const uint32_t keys[] = {KEY_Q, KEY_TAB, KEY_ENTER};
				for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
					uint32_t seq = popup->base->surface->current.seq;
					dock_key(keyboard, keys[i]);
					if (!dock_redrawn(s, &client, popup, x, popup_y, seq)) {
						fprintf(stderr, "Go: key %u did not redraw the popup\n", keys[i]);
						goto cleanup;
					}
				}
				uint32_t seq = popup->base->surface->current.seq;
				dock_press(s, pointer, m->area.x + box.x + 20,
					(bottom ? m->area.y + m->area.h - 34 - box.h :
					 m->area.y + 34) + 24, BTN_LEFT);
				emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				if (!dock_redrawn(s, &client, popup, x, popup_y, seq))
					goto cleanup;
				dock_key(keyboard, KEY_ESC);
				break;
			}
			case 1:
			case 2: {
				/* Hit another client, then a bar on the other output. */
				struct tp_monitor *other = bottom ? primary : narrow;
				int outside_x = trial == 2 ? other->area.x + 1 :
					primary->area.x + primary->area.w / 2;
				int outside_y = trial == 2 ? other->area.y +
					(bottom ? other->area.h - 10 : 10) :
					primary->area.y + primary->area.h / 2;
				dock_press(s, pointer, outside_x, outside_y, BTN_LEFT);
				emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 204);
				break;
			}
			case 3: {
				int fd = open(hidden, O_CREAT | O_WRONLY, 0600);
				if (fd < 0)
					goto cleanup;
				close(fd);
				break;
			}
			case 4:
				if (!dock_layout(layout, !bottom))
					goto cleanup;
				break;
			case 5:
				destroy_window(&client.windows[0]);
				for (int i = 0; i < 15; i++)
					if (!pump(&client, s)) goto cleanup;
				if (!tp_monitor_set_enabled(s, output->name, false, NULL, 0))
					goto cleanup;
				break;
			case 6:
				dock_key(keyboard, KEY_ESC);
				break;
			}
			for (int i = 0; i < 900 && (s->layer_popup ||
			     client.keyboard_focus != client.windows[0].surface); i++)
				if (!pump(&client, s)) goto cleanup;
			if (client.keyboard_focus != client.windows[0].surface || s->layer_popup ||
			    dock_popup_at(s, x, popup_y) != NULL) {
				fprintf(stderr, "Go %s trial %d: dismissal or focus restoration failed "
					"(grab %d, focus %d, reservation %d)\n",
					bottom ? "bottom" : "top", trial, s->layer_popup != NULL,
					client.keyboard_focus == client.windows[0].surface,
					m->area.h - m->usable.h);
				goto cleanup;
			}
			if (trial == 3) {
				if (!dock_desktop_trial(s, &client, pointer, keyboard, primary, narrow, false) ||
				    unlink(hidden) < 0)
					goto cleanup;
			}
			if (trial == 4 && !dock_layout(layout, bottom))
				goto cleanup;
			if (trial == 5 && bottom &&
			    !tp_monitor_set_enabled(s, output->name, true, NULL, 0))
				goto cleanup;
			if (trial >= 3 && trial <= 5) {
				for (int i = 0; i < 900; i++) {
					if ((bottom ? m->area.h - m->usable.h == 34 &&
					     m->usable.y == m->area.y :
					     m->usable.y - m->area.y == 34))
						break;
					if (!pump(&client, s)) goto cleanup;
				}
			}
		}
		if (bottom) {
			configure_window(&client, &client.windows[0], "before-overflow");
			for (int i = 0; i < 200 && !client.keyboard_focus; i++)
				if (!pump(&client, s)) goto cleanup;
		}
		if (preview && !dock_shortcut_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock shortcut proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF") &&
		    !dock_start_height_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: Start menu height proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (preview && getenv("TAM_DOCK_PROMPT_PROOF") &&
		    !dock_prompt_trial(s, &client, pointer, keyboard, m, dock, bottom)) {
			fprintf(stderr, "headless: dock prompt proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		const char *helper = getenv("TAM_DOCK_SELECT_HELPER");
		if (!bottom && preview && helper &&
		    !dock_legacy_select_trial(s, &client, keyboard, helper)) {
			fputs("headless: legacy tam-menu-select proof failed\n", stderr);
			goto cleanup;
		}
		if (!dock_overflow_layout(layout, bottom))
			goto cleanup;
		/* Allow the dock's one-second config refresh to see the fixture. */
		for (int i = 0; i < 650; i++)
			if (!pump(&client, s)) goto cleanup;
		if (!dock_overflow_trial(s, &client, pointer, keyboard, narrow, primary, bottom)) {
			fprintf(stderr, "headless: dock overflow failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_WIDGET_PROOF") &&
		    !dock_widget_trial(s, &client, pointer, keyboard, m,
		        bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock widget proof failed on %s edge\n",
				bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_VERSION_PROOF") &&
		    !dock_version_trial(s, &client, pointer, keyboard, m, narrow,
		bottom ? primary : narrow, layout, version_notes, bottom)) {
			fprintf(stderr, "headless: dock version proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (getenv("TAM_DOCK_TEST_TIMEZONE") &&
		    !dock_clock_trial(s, &client, pointer, keyboard, m,
			bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock clock proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (weather_fixture && !dock_weather_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock weather proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		if (tides_fixture && !dock_tides_trial(s, &client, pointer, keyboard, m,
		    narrow, bottom ? primary : narrow, layout, bottom)) {
			fprintf(stderr, "headless: dock tides proof failed on %s edge\n", bottom ? "bottom" : "top");
			goto cleanup;
		}
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
		child = -1;
		for (int i = 0; i < 200 && m->area.h != m->usable.h; i++)
			if (!pump(&client, s)) goto cleanup;
	}
	if (getenv("TAM_DOCK_TEST_TIMEZONE"))
		puts("headless: dock clock gestures and Overflow on both edges");
	if (weather_fixture)
		puts("headless: dock weather hover, gestures and Overflow on both edges");
	if (tides_fixture)
		puts("headless: dock tides hover, gestures, curve keys and Overflow on both edges");
	puts("headless: Go and Overflow take input and return focus on both edges");
	if (preview)
		puts("headless: dock shortcut routes take input on both edges");
	if (preview && getenv("TAM_DOCK_START_HEIGHT_PROOF"))
		puts("headless: Start menu fits tall and short outputs");
	if (preview && getenv("TAM_DOCK_PROMPT_PROOF"))
		puts("headless: dock select and input return results and cancel on both edges");
	if (getenv("TAM_DOCK_WIDGET_PROOF"))
		puts("headless: workspaces and indicator hover on both edges");
	if (getenv("TAM_DOCK_VERSION_PROOF"))
		puts("headless: dock version hover, notes and Overflow on both edges");
	result = 0;
cleanup:
	if (child > 0) {
		kill(child, SIGTERM);
		waitpid(child, NULL, 0);
	}
	if (client.display)
		wl_display_disconnect(client.display);
	if (result)
		fprintf(stderr, "headless: Go popup proof failed\n");
	return result;
}

static int test_desktop_selector(struct tp_server *s, struct wlr_keyboard *keyboard,
		struct wlr_pointer *pointer) {
	struct test_client tc = { .shm_fd = -1 };
	tc.display = wl_display_connect(NULL);
	if (!tc.display)
		return 1;
	tc.registry = wl_display_get_registry(tc.display);
	wl_registry_add_listener(tc.registry, &registry_listener, &tc);
	for (unsigned int i = 0; i < 1000 && !globals_ready(&tc); i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	if (!globals_ready(&tc) || create_shm_buffer(&tc) < 0)
		goto fail;

	struct tp_monitor *left = s->selmon;
	char sock[PATH_MAX], reply[4096], cmd[256];
	if (!tp_ipc_socket_path(sock, sizeof(sock), getenv("XDG_RUNTIME_DIR"), s->socket))
		goto fail;
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "desktop\t-\t9\t1\t"));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(strncmp(reply, "ERR", 3) == 0);

	struct wlr_output *output = tp_headless_add_output(left->output->backend, 800, 640);
	if (!output || !output->data)
		goto fail;
	struct tp_monitor *center = output->data;
	CHECK(s->desktop_mode == TP_DESKTOP_SET && tp_desktop_count(s) == 4);
	for (unsigned int i = 1; i <= 4; i++) {
		CHECK(tp_desktop_select(center, i, false));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 2 - 1));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 2));
	}
	CHECK(!tp_desktop_select(left, 5, false));
	CHECK(!tp_desktop_tag(left, 9, false));

	struct wlr_output *third = tp_headless_add_output(left->output->backend, 960, 600);
	if (!third || !third->data)
		goto fail;
	struct tp_monitor *right = third->data;
	CHECK(tp_desktop_count(s) == 3);
	for (unsigned int i = 1; i <= 3; i++) {
		snprintf(cmd, sizeof(cmd), "desktop select %u %s\n", i, right->output->name);
		CHECK(ipc_test_exchange(&tc, s, sock, cmd, reply, sizeof(reply)));
		CHECK(!strncmp(reply, "OK", 2));
		CHECK(tp_tagview_current(&left->view) == tp_tag_mask(i * 3 - 2));
		CHECK(tp_tagview_current(&center->view) == tp_tag_mask(i * 3 - 1));
		CHECK(tp_tagview_current(&right->view) == tp_tag_mask(i * 3));
	}
	chord(keyboard, KEY_2, false, false);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&center->view) == tp_tag_mask(5));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(6));

	struct test_window nine;
	configure_window(&tc, &nine, "The ninth tag");
	struct wp_viewport *viewport = wp_viewporter_get_viewport(tc.viewporter, nine.surface);
	wp_viewport_set_destination(viewport, 240, 180);
	for (unsigned int i = 0; i < 1000 && wl_list_empty(&s->clients); i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	struct tp_client *c = tp_focused(s);
	if (!c)
		goto fail;
	CHECK(c->tags == tp_tag_mask(4));
	tp_client_set_tags(c, tp_tag_mask(9));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t256\t\tThe ninth tag"));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop cycle\n", reply, sizeof(reply)));
	CHECK(s->desktop_mode == TP_DESKTOP_MIRROR && tp_desktop_count(s) == 9);
	CHECK(tp_desktop_select(right, 9, false));
	CHECK(tp_monitor_set_scale(s, right->output->name, 1.25f));
	for (unsigned int i = 0; i < 20; i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	struct tp_monitor *outputs[] = { left, center, right };
	for (unsigned int i = 0; i < 3; i++) {
		struct tp_monitor *m = outputs[i];
		CHECK(tp_client_visible_on(c, m));
		struct tp_rect box = tp_presentation_geometry(c, m);
		CHECK(box.w > 0 && box.h > 0);
		double x = box.x + 24, y = box.y + 24;
		uint8_t rgb[3] = {0};
		CHECK(tp_capture_sample_pixel(s, (int)x, (int)y, rgb, NULL, 0));
		CHECK(rgb[0] > 240 && rgb[1] > 240 && rgb[2] > 240);
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		emit_motion(s, pointer, 0, 0, 100);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 101);
		emit_button(s, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 102);
		for (unsigned int j = 0; j < 5; j++) {
			if (!pump(&tc, s))
				goto fail;
		}
		CHECK(tp_focused(s) == c && c->mon == m);
		CHECK(tc.keyboard_focus == nine.surface);
		CHECK(tc.pointer_focus == nine.surface);
	}
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_OMARCHY);
	struct tp_server restored = {0};
	tp_desktop_init(&restored);
	CHECK(restored.desktop_mode == TP_DESKTOP_OMARCHY);
	tp_client_set_tags(c, tp_tag_mask(3));
	CHECK(tp_desktop_select(left, 3, false));
	CHECK(tp_desktop_select(center, 3, false));
	CHECK(tp_desktop_select(right, 7, false));
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w > 0);
	CHECK(tp_presentation_geometry(c, center).w > 0);
	CHECK(!tp_client_visible_on(c, right));
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(7));
	struct test_popup popup = { .client = &tc };
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(tc.wm_base);
	xdg_positioner_set_size(pos, 2, 2);
	xdg_positioner_set_anchor_rect(pos, 24, 24, 2, 2);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	popup.surface = wl_compositor_create_surface(tc.compositor);
	popup.xdg_surface = xdg_wm_base_get_xdg_surface(tc.wm_base, popup.surface);
	xdg_surface_add_listener(popup.xdg_surface, &popup_surface_listener, &popup);
	popup.popup = xdg_surface_get_popup(popup.xdg_surface, nine.xdg_surface, pos);
	xdg_popup_add_listener(popup.popup, &popup_listener, &popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(popup.surface);
	for (unsigned int i = 0; i < 20; i++) {
		if (!pump(&tc, s))
			goto fail;
	}
	CHECK(popup.configured);
	if (popup.configured) {
		struct tp_monitor *copy = c->mon == left ? center : left;
		struct tp_rect canonical = c->geom;
		struct tp_rect projected = tp_presentation_geometry(c, copy);
		double sx = (double)projected.w / canonical.w;
		double sy = (double)projected.h / canonical.h;
		double x = projected.x + (c->content_geom.x - canonical.x + popup.x + 1) * sx;
		double y = projected.y + (c->content_geom.y - canonical.y + popup.y + 1) * sy;
		CHECK(tp_cursor_warp(s->cursor, &pointer->base, x, y));
		emit_motion(s, pointer, 0, 0, 103);
		CHECK(client_roundtrip(&tc, s));
		CHECK(tc.pointer_focus == popup.surface);
	}
	xdg_popup_destroy(popup.popup);
	xdg_surface_destroy(popup.xdg_surface);
	wl_surface_destroy(popup.surface);

	tp_client_set_fullscreen(c, true);
	tp_arrange_flush(s);
	CHECK(tp_presentation_geometry(c, left).w == left->area.w);
	CHECK(tp_presentation_geometry(c, center).w == center->area.w);
	xdg_toplevel_set_title(nine.toplevel, "Renamed shared window");
	CHECK(client_roundtrip(&tc, s));
	CHECK(ipc_test_exchange(&tc, s, sock, "desktop\n", reply, sizeof(reply)));
	CHECK(strstr(reply, "window\t4\t\tRenamed shared window"));
	wp_viewport_destroy(viewport);
	destroy_window(&nine);
	CHECK(client_roundtrip(&tc, s));
	CHECK(wl_list_empty(&s->clients) && wl_list_empty(&s->presentations));
	CHECK(tp_desktop_cycle(s));
	CHECK(s->desktop_mode == TP_DESKTOP_SET);
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(4));
	CHECK(tp_output_power_set(s, third, false));
	CHECK(tp_desktop_count(s) == 3);
	CHECK(tp_output_power_set(s, third, true));
	CHECK(tp_output_layout_add(s->output_layout, third, -960, 0));
	CHECK(tp_desktop_output(s, 0) == right);
	CHECK(tp_tagview_current(&right->view) == tp_tag_mask(4));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(5));

	wlr_output_destroy(third);
	CHECK(tp_desktop_count(s) == 4);
	wlr_output_destroy(output);
	CHECK(tp_desktop_count(s) == 9);
	CHECK(s->desktop_mode == TP_DESKTOP_SET);
	CHECK(tp_desktop_select(left, 9, false));
	CHECK(tp_tagview_current(&left->view) == tp_tag_mask(9));
	wl_display_disconnect(tc.display);
	munmap(tc.shm_data, 16);
	close(tc.shm_fd);
	puts("headless: desktop selector, shared windows, and display count");
	CHECK_DONE("test_desktop_selector");
fail:
	wl_display_disconnect(tc.display);
	if (tc.shm_data && tc.shm_data != MAP_FAILED)
		munmap(tc.shm_data, 16);
	if (tc.shm_fd >= 0)
		close(tc.shm_fd);
	return 1;
}

static struct wl_buffer *native_pixels(struct test_client *client, int width,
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

static uint32_t native_capture_pixel_with_cursor(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y, bool cursor) {
	struct test_screencopy_state shot = {0};
	struct zwlr_screencopy_frame_v1 *frame =
		zwlr_screencopy_manager_v1_capture_output(capture->screencopy_mgr, cursor,
			capture->output);
	zwlr_screencopy_frame_v1_add_listener(frame, &sc_frame_listener, &shot);
	assert(client_roundtrip(capture, server));
	assert(shot.buffer_done && x < shot.width && y < shot.height);
	bool bgr = shot.format == WL_SHM_FORMAT_XBGR8888 || shot.format == WL_SHM_FORMAT_ABGR8888;
	assert(bgr || shot.format == WL_SHM_FORMAT_XRGB8888 ||
		shot.format == WL_SHM_FORMAT_ARGB8888);
	uint32_t *pixels;
	struct wl_buffer *buffer = native_pixels(capture, shot.width, shot.height,
		shot.stride, shot.format, 0, &pixels);
	zwlr_screencopy_frame_v1_copy(frame, buffer);
	wlr_output_schedule_frame(server->selmon->output);
	for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
		assert(pump(capture, server));
	assert(shot.ready);
	if (shot.flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT)
		y = shot.height - y - 1;
	uint32_t pixel = pixels[y * (shot.stride / 4) + x] & 0xffffff;
	munmap(pixels, (size_t)shot.stride * shot.height);
	wl_buffer_destroy(buffer);
	zwlr_screencopy_frame_v1_destroy(frame);
	return bgr ? ((pixel & 0xff) << 16) | (pixel & 0xff00) | (pixel >> 16) : pixel;
}

static uint32_t native_capture_pixel(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y) {
	return native_capture_pixel_with_cursor(server, capture, x, y, false);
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

static void native_disconnect(struct test_client *client) {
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

static void native_set_buffer(struct wl_surface *surface, struct wl_buffer *buffer) {
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
	wl_surface_commit(surface);
}

static void native_popup(struct test_client *client, struct test_popup *popup,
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

static void native_popup_destroy(struct test_popup *popup) {
	xdg_popup_destroy(popup->popup);
	xdg_surface_destroy(popup->xdg_surface);
	wl_surface_destroy(popup->surface);
}

struct native_membership {
	unsigned entered, left;
	int32_t scale;
	struct test_window *before_configure;
	bool early_scale;
};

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

static void test_native_seat(struct tp_server *server, struct test_client *native,
	struct test_client *public, struct wl_surface *surface, struct wl_buffer *cursor_buffer,
	struct wlr_keyboard *keyboard, struct wlr_pointer *pointer) {
	CHECK(native->valid_keymap && native->keymaps == 1);
	tp_keyboards_apply_settings(server);
	assert(client_roundtrip(native, server));
	CHECK(native->valid_keymap && native->keymaps == 2);
	struct tp_monitor *monitor = server->selmon;
	assert(tp_cursor_warp(server->cursor, &pointer->base, monitor->area.x + 8, monitor->area.y + 8));
	emit_motion(server, pointer, 1, 1, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(client_roundtrip(native, server));
	assert(client_roundtrip(public, server));
	CHECK(native->pointer_focus == surface && native->keyboard_focus == surface);
	CHECK(native->key_events == 2 && native->keys[0] == KEY_A);
	CHECK(public->key_events == 0 && public->pointer_buttons == 0);
	server->change_vt = mock_change_vt;
	last_vt = 0;
	send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 14);
	send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 15);
	send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 16);
	send_key(keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 17);
	send_key(keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 18);
	send_key(keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 19);
	server->change_vt = NULL;
	assert(client_roundtrip(native, server));
	CHECK(last_vt == 2 && native->key_events == 6);
	struct wl_surface *cursor = wl_compositor_create_surface(native->compositor);
	wl_pointer_set_cursor(native->pointer, native->pointer_enter_serial, cursor, 2, 2);
	native_set_buffer(cursor, cursor_buffer);
	assert(client_roundtrip(native, server));
	struct tp_rect cursor_box;
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 7 && cursor_box.y == 7 && cursor_box.w == 16 && cursor_box.h == 16);
	CHECK(native_capture_pixel_with_cursor(server, public, 7, 7, true) == 0x0000ff);
	CHECK(native_capture_pixel_with_cursor(server, public, 6, 6, true) == 0xff0000);
	wl_surface_offset(cursor, 1, 0);
	wl_surface_commit(cursor);
	assert(client_roundtrip(native, server));
	assert(tp_cursor_output_box(server->cursor, monitor->output, &cursor_box));
	CHECK(cursor_box.x == 8 && cursor_box.y == 7);
	wl_surface_destroy(cursor);
	assert(client_roundtrip(native, server));
	struct wlr_pointer_axis_event axis = {
		.pointer = pointer, .time_msec = 14, .source = WL_POINTER_AXIS_SOURCE_WHEEL,
		.orientation = WL_POINTER_AXIS_VERTICAL_SCROLL, .delta = 15, .delta_discrete = 120,
	};
	wl_signal_emit_mutable(&server->cursor->events.axis, &axis);
	wl_signal_emit_mutable(&server->cursor->events.frame, pointer);
	emit_motion(server, pointer, 100, 100, 15);
	assert(client_roundtrip(native, server));
	CHECK(native->pointer_focus == surface && native->pointer_x > 64);
	CHECK(native->pointer_axes == 1 && native->pointer_frames > 1);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 16);
	assert(client_roundtrip(native, server));
	CHECK(!native->pointer_focus && native->pointer_buttons == 2);
}

struct held_present {
	struct wl_listener listener;
	struct tp_monitor *monitor;
	struct wlr_output_event_present event;
	bool ready;
};

static void hold_present(struct wl_listener *listener, void *data) {
	struct held_present *held = wl_container_of(listener, held, listener);
	held->event = *(struct wlr_output_event_present *)data;
	held->ready = true;
}

static void hold_output(struct held_present *held, struct tp_monitor *monitor) {
	*held = (struct held_present){.monitor = monitor, .listener.notify = hold_present};
	wl_list_remove(&monitor->present.link);
	wl_signal_add(&monitor->output->events.present, &held->listener);
}

static void restore_output(struct held_present *held) {
	wl_list_remove(&held->listener.link);
	wl_signal_add(&held->monitor->output->events.present, &held->monitor->present);
}

struct native_feedback {
	struct wl_output *output;
	struct timespec time;
	unsigned presented, discarded;
};

static void feedback_output(void *data, struct wp_presentation_feedback *feedback,
	struct wl_output *output) {
	((struct native_feedback *)data)->output = output;
}

static void feedback_presented(void *data, struct wp_presentation_feedback *feedback,
	uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec, uint32_t refresh,
	uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	struct native_feedback *result = data;
	result->time = (struct timespec){
		.tv_sec = ((uint64_t)sec_hi << 32) | sec_lo, .tv_nsec = nsec,
	};
	result->presented++;
	wp_presentation_feedback_destroy(feedback);
}

static void feedback_discarded(void *data, struct wp_presentation_feedback *feedback) {
	((struct native_feedback *)data)->discarded++;
	wp_presentation_feedback_destroy(feedback);
}

static const struct wp_presentation_feedback_listener native_feedback_listener = {
	.sync_output = feedback_output, .presented = feedback_presented,
	.discarded = feedback_discarded,
};

static void native_connect(struct test_client *client, struct tp_server *server,
	unsigned roles, bool public) {
	if (server->native_public && !roles) {
		client->display = wl_display_connect(server->socket);
	} else {
		int pair[2];
		assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
		if (public) {
			struct wl_client *grant = wl_client_create(server->display, pair[0]);
			assert(grant && tp_security_add_capture_client(server, grant));
			if (roles & TP_WIRE_ROLE_LOCKER)
				tp_security_set_locker_client(server, grant);
		} else {
			assert(tp_server_adopt_native_peer(server, pair[0], roles));
		}
		client->display = wl_display_connect_to_fd(pair[1]);
	}
	assert(client->display);
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &native_registry_listener, client);
	assert(client_roundtrip(client, server));
}

static void wait_held(struct test_client *client, struct tp_server *server,
	struct held_present *held) {
	for (unsigned i = 0; i < 200 && !held->ready; i++) {
		usleep(1000);
		assert(client_roundtrip(client, server));
	}
	assert(held->ready);
}

static void native_lock_configure(void *data, struct ext_session_lock_surface_v1 *role,
	uint32_t serial, uint32_t width, uint32_t height) {
	struct test_lock_surf_state *state = data;
	ext_session_lock_surface_v1_ack_configure(role, serial);
	struct wl_buffer *white = native_pixels(state->client, width, height, width * 4,
		WL_SHM_FORMAT_XRGB8888, 0xffffffff, NULL);
	native_set_buffer(state->surface, white);
	wl_buffer_destroy(white);
	state->configured = true;
}

static const struct ext_session_lock_surface_v1_listener native_lock_listener = {
	.configure = native_lock_configure,
};

static int test_native_lock_idle(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client native = {0}, locker = {0}, public = {0};
	struct tp_monitor *primary = server->selmon;
	native_connect(&native, server, 0, false);
	native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	native_connect(&public, server, TP_WIRE_ROLE_LOCKER, true);
	CHECK(!native.lock_mgr && locker.lock_mgr && public.lock_mgr);
	assert(native.presentation && native.idle_notifier && native.idle_inhibit_mgr &&
		native.shortcuts_inhibit_mgr);
	struct test_window window;
	configure_window(&native, &window, "Native present");
	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	window.buffer = red;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured && client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0xff0000);

	struct held_present first;
	struct native_feedback shown = {0}, dropped = {0};
	hold_output(&first, primary);
	wp_presentation_feedback_add_listener(
		wp_presentation_feedback(native.presentation, window.surface),
		&native_feedback_listener, &shown);
	wl_surface_commit(window.surface);
	wait_held(&native, server, &first);
	CHECK(!shown.presented && !shown.discarded);
	struct wlr_output_event_present stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	assert(client_roundtrip(&native, server));
	CHECK(!shown.presented && !shown.discarded);
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&native, server));
	CHECK(shown.presented == 1 && shown.output == native.output &&
		shown.time.tv_sec == first.event.when.tv_sec &&
		shown.time.tv_nsec == first.event.when.tv_nsec);
	first.ready = false;
	wp_presentation_feedback_add_listener(
		wp_presentation_feedback(native.presentation, window.surface),
		&native_feedback_listener, &dropped);
	wl_surface_commit(window.surface);
	wait_held(&native, server, &first);
	first.event.presented = false;
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&native, server));
	CHECK(!dropped.presented && dropped.discarded == 1);
	restore_output(&first);

	struct zwp_idle_inhibitor_v1 *inhibitor =
		zwp_idle_inhibit_manager_v1_create_inhibitor(native.idle_inhibit_mgr, window.surface);
	struct test_idle_state normal = {0}, input = {0};
	struct ext_idle_notification_v1 *notice =
		ext_idle_notifier_v1_get_idle_notification(native.idle_notifier, 0, native.seat);
	struct ext_idle_notification_v1 *raw =
		ext_idle_notifier_v1_get_input_idle_notification(native.idle_notifier, 0, native.seat);
	ext_idle_notification_v1_add_listener(notice, &idle_notif_listener, &normal);
	ext_idle_notification_v1_add_listener(raw, &idle_notif_listener, &input);
	assert(client_roundtrip(&native, server));
	CHECK(server->idle_inhibited && !normal.idled && input.idled);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	emit_motion(server, pointer, 1, 1, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 12);
	struct test_shortcut_inhibit_state shortcut = {0};
	struct zwp_keyboard_shortcuts_inhibitor_v1 *shortcut_object =
		zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(
			native.shortcuts_inhibit_mgr, window.surface, native.seat);
	zwp_keyboard_shortcuts_inhibitor_v1_add_listener(
		shortcut_object, &test_si_listener, &shortcut);
	assert(client_roundtrip(&native, server));
	CHECK(input.resumed && !normal.resumed && shortcut.active &&
		tp_native_shortcuts_inhibited(server));
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-shortcut",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 13);
	CHECK(!key_consumed(server, KEY_F9));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 14);
	assert(client_roundtrip(&native, server));
	CHECK(native.key_events == 2 && native.keys[0] == KEY_F9);
	native.key_events = 0;

	struct wlr_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra && client_roundtrip(&locker, server));
	struct tp_monitor *other = extra->data;
	struct held_present second;
	hold_output(&first, primary);
	hold_output(&second, other);
	struct test_lock_state state = {0}, denied = {0};
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(locker.lock_mgr);
	ext_session_lock_v1_add_listener(lock, &lock_listener, &state);
	wait_held(&locker, server, &first);
	wait_held(&locker, server, &second);
	CHECK(server->locked && !state.locked);
	struct ext_session_lock_v1 *rival = ext_session_lock_manager_v1_lock(public.lock_mgr);
	ext_session_lock_v1_add_listener(rival, &lock_listener, &denied);
	assert(client_roundtrip(&public, server));
	CHECK(denied.finished && !denied.locked);
	ext_session_lock_v1_destroy(rival);
	stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	other->present.notify(&other->present, &second.event);
	assert(client_roundtrip(&locker, server));
	CHECK(!state.locked);
	primary->present.notify(&primary->present, &first.event);
	assert(client_roundtrip(&locker, server));
	CHECK(state.locked);
	restore_output(&first);
	restore_output(&second);
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0);
	assert(client_roundtrip(&native, server));
	CHECK(normal.idled && !server->idle_inhibited && !tp_native_shortcuts_inhibited(server));
	CHECK(!native.keyboard_focus && !native.pointer_focus);

	/* Only the acknowledged native locker receives input. */
	struct wl_surface *surface = wl_compositor_create_surface(locker.compositor);
	struct ext_session_lock_surface_v1 *role = ext_session_lock_v1_get_lock_surface(
		lock, surface, locker.output);
	struct test_lock_surf_state configured = {.client = &locker, .surface = surface};
	ext_session_lock_surface_v1_add_listener(role, &native_lock_listener, &configured);
	assert(client_roundtrip(&locker, server));
	assert(client_roundtrip(&locker, server));
	CHECK(configured.configured && tp_native_lock_surface_count(server) == 1);
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0xffffff);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	assert(client_roundtrip(&locker, server));
	CHECK(locker.keyboard_focus == surface && locker.key_events == 2);
	assert(client_roundtrip(&native, server));
	CHECK(native.key_events == 0 && normal.resumed);

	wl_proxy_destroy((struct wl_proxy *)role);
	wl_proxy_destroy((struct wl_proxy *)surface);
	wl_proxy_destroy((struct wl_proxy *)lock);
	native_disconnect(&locker);
	assert(client_roundtrip(&native, server));
	CHECK(server->locked && !tp_native_lock_has_owner(server));
	CHECK(native_capture_pixel(server, &public, 4, 4) == 0);

	locker = (struct test_client){0};
	native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	hold_output(&second, other);
	state = (struct test_lock_state){0};
	lock = ext_session_lock_manager_v1_lock(locker.lock_mgr);
	ext_session_lock_v1_add_listener(lock, &lock_listener, &state);
	wait_held(&locker, server, &second);
	CHECK(!state.locked);
	CHECK(tp_output_power_set(server, extra, false));
	assert(client_roundtrip(&locker, server));
	second.ready = false;
	CHECK(tp_output_power_set(server, extra, true));
	uint32_t power_commit = extra->commit_seq;
	for (unsigned i = 0; i < 200 &&
			(!second.ready || second.event.commit_seq == power_commit); i++) {
		usleep(1000);
		assert(client_roundtrip(&locker, server));
	}
	CHECK(second.ready && second.event.commit_seq != power_commit &&
		second.event.presented && server->locked);
	restore_output(&second);
	wlr_output_destroy(extra);
	for (unsigned i = 0; i < 200 && !state.locked; i++) {
		usleep(1000);
		assert(client_roundtrip(&locker, server));
	}
	CHECK(state.locked);
	ext_session_lock_v1_unlock_and_destroy(lock);
	assert(client_roundtrip(&locker, server));
	CHECK(!server->locked && native_capture_pixel(server, &public, 4, 4) == 0xff0000);
	assert(client_roundtrip(&native, server));
	CHECK(server->idle_inhibited);

	zwp_keyboard_shortcuts_inhibitor_v1_destroy(shortcut_object);
	zwp_idle_inhibitor_v1_destroy(inhibitor);
	ext_idle_notification_v1_destroy(notice);
	ext_idle_notification_v1_destroy(raw);
	wl_buffer_destroy(red);
	xdg_toplevel_destroy(window.toplevel);
	xdg_surface_destroy(window.xdg_surface);
	wl_surface_destroy(window.surface);
	native_disconnect(&native);
	native_disconnect(&locker);
	native_disconnect(&public);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_lock_idle");
}

struct native_data_client {
	struct wl_data_offer *offers[16], *selection, *drag;
	struct wl_surface *target;
	unsigned count, enters, leaves, motions, drops, cancelled, finished;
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

static void native_source_target(void *data, struct wl_data_source *source, const char *mime) {}
static void native_source_send(void *data, struct wl_data_source *source,
	const char *mime, int32_t fd) {
	assert(!strcmp(mime, "text/plain") && write(fd, "clip-ok", 7) == 7);
	close(fd);
}
static void native_source_cancel(void *data, struct wl_data_source *source) {
	((struct native_data_client *)data)->cancelled++;
}
static void native_source_drop(void *data, struct wl_data_source *source) {}
static void native_source_finish(void *data, struct wl_data_source *source) {
	((struct native_data_client *)data)->finished++;
}
static void native_source_action(void *data, struct wl_data_source *source, uint32_t action) {}
static const struct wl_data_source_listener native_data_source_events = {
	native_source_target, native_source_send, native_source_cancel, native_source_drop,
	native_source_finish, native_source_action,
};

static struct wl_data_source *native_source(struct test_client *client,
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

static void native_data_transfer(struct tp_server *server, struct test_client *source,
	struct test_client *target, struct wl_data_offer *core,
	struct ext_data_control_offer_v1 *control,
	struct zwp_primary_selection_offer_v1 *primary) {
	int fd[2];
	assert(pipe2(fd, O_CLOEXEC | O_NONBLOCK) == 0);
	if (core)
		wl_data_offer_receive(core, "text/plain", fd[1]);
	else if (control)
		ext_data_control_offer_v1_receive(control, "text/plain", fd[1]);
	else
		zwp_primary_selection_offer_v1_receive(primary, "text/plain", fd[1]);
	close(fd[1]);
	assert(client_roundtrip(target, server));
	assert(client_roundtrip(source, server));
	char bytes[7];
	CHECK(read(fd[0], bytes, sizeof(bytes)) == 7 && memcmp(bytes, "clip-ok", 7) == 0);
	close(fd[0]);
}

static void native_data_move(struct tp_server *s, struct wlr_pointer *pointer,
	int x, int y) {
	assert(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	emit_motion(s, pointer, 0, 0, (uint32_t)tam_monotonic_ms());
}

static void native_data_button(struct tp_server *s, struct wlr_pointer *pointer, bool down) {
	emit_button(s, pointer, BTN_LEFT, down ? WL_POINTER_BUTTON_STATE_PRESSED :
		WL_POINTER_BUTTON_STATE_RELEASED, (uint32_t)tam_monotonic_ms());
}

static int test_native_data(struct tp_server *s, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client a = {0}, b = {0}, public = {0};
	struct native_data_client origin = {0}, target = {0};
	native_connect(&a, s, 0, false);
	native_connect(&b, s, 0, false);
	native_connect(&public, s, 0, true);
	assert(a.data_device_mgr && b.data_device_mgr && b.primary_selection_mgr &&
		b.ext_data_control_mgr && a.wlr_data_control_mgr);

	struct wl_data_device *source_device =
		wl_data_device_manager_get_data_device(a.data_device_mgr, a.seat);
	struct wl_data_device *target_device =
		wl_data_device_manager_get_data_device(b.data_device_mgr, b.seat);
	wl_data_device_add_listener(source_device, &native_data_device_events, &origin);
	wl_data_device_add_listener(target_device, &native_data_device_events, &target);
	struct ext_data_control_device_v1 *ext =
		ext_data_control_manager_v1_get_data_device(b.ext_data_control_mgr, b.seat);
	struct zwlr_data_control_device_v1 *wlr =
		zwlr_data_control_manager_v1_get_data_device(a.wlr_data_control_mgr, a.seat);
	struct test_ext_dc_state control = {0};
	ext_data_control_device_v1_add_listener(ext, &ext_dc_dev_listener, &control);

	struct zwp_primary_selection_device_v1 *primary_device =
		zwp_primary_selection_device_manager_v1_get_device(b.primary_selection_mgr, b.seat);
	struct zwp_primary_selection_offer_v1 *primary_offer = NULL;
	zwp_primary_selection_device_v1_add_listener(primary_device, &native_primary_events, &primary_offer);

	a.buffer = native_pixels(&a, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	b.buffer = native_pixels(&b, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	public.buffer = native_pixels(&public, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffffff00, NULL);
	enum { TOP = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, LEFT = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		RIGHT = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
		ON_DEMAND = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND };
	struct test_layer left, right, middle;
	create_layer(&a, &left, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | LEFT, 64, 64, 0, ON_DEMAND);
	create_layer(&b, &right, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | RIGHT, 64, 64, 0, ON_DEMAND);
	create_layer(&public, &middle, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP, 64, 64, 0, ON_DEMAND);
	for (int i = 0; i < 3; i++) {
		assert(client_roundtrip(&a, s) && client_roundtrip(&b, s) &&
			client_roundtrip(&public, s));
	}
	assert(left.configured && right.configured && middle.configured);
	struct tp_rect output = s->selmon->area;
	int ax = output.x + 8, bx = output.x + output.w - 48;
	int mx = output.x + output.w / 2, y = output.y + 8;

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface && a.pointer_button_serial);
	struct wl_data_source *clip = native_source(&a, &origin, false);
	wl_data_device_set_selection(source_device, clip, a.pointer_button_serial + 512);
	assert(client_roundtrip(&a, s));
	CHECK(!origin.selection);
	wl_data_device_set_selection(source_device, clip, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(origin.selection);
	native_data_button(s, pointer, false);

	struct zwlr_data_control_source_v1 *primary =
		zwlr_data_control_manager_v1_create_data_source(a.wlr_data_control_mgr);
	zwlr_data_control_source_v1_add_listener(primary, &wlr_dc_src_listener, NULL);
	zwlr_data_control_source_v1_offer(primary, "text/plain");
	zwlr_data_control_device_v1_set_primary_selection(wlr, primary);
	assert(client_roundtrip(&a, s) && client_roundtrip(&b, s));
	CHECK(control.sel_offer && control.prim_offer);
	assert(control.prim_offer);
	native_data_transfer(s, &a, &b, NULL, control.prim_offer, NULL);
	CHECK(!primary_offer);

	native_data_move(s, pointer, bx, y);
	native_data_button(s, pointer, true);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s) && client_roundtrip(&b, s));
	CHECK(!a.keyboard_focus && target.selection && b.keyboard_focus == right.surface);
	assert(target.selection);
	native_data_transfer(s, &a, &b, target.selection, NULL, NULL);
	assert(primary_offer);
	native_data_transfer(s, &a, &b, NULL, NULL, primary_offer);
	ext_data_control_device_v1_set_primary_selection(ext, NULL);
	assert(client_roundtrip(&b, s));
	CHECK(!control.prim_offer && !primary_offer);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	struct wl_data_source *drag = native_source(&a, &origin, true);
	struct wl_surface *icon = wl_compositor_create_surface(a.compositor);
	struct wl_buffer *green = native_pixels(&a, 16, 16, 64, WL_SHM_FORMAT_XRGB8888,
		0xff00ff00, NULL);
	wl_data_device_start_drag(source_device, drag, left.surface, icon, a.pointer_button_serial);
	wl_surface_offset(icon, 2, 0);
	native_set_buffer(icon, green);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s) && origin.enters == 1);
	CHECK(native_capture_pixel(s, &public, ax + 2, y) == 0x00ff00);
	native_data_move(s, pointer, mx, y);
	assert(client_roundtrip(&a, s) && client_roundtrip(&public, s));
	CHECK(origin.leaves == 1 && !public.pointer_focus);
	CHECK(native_capture_pixel(s, &public, mx + 2, y) == 0x00ff00);
	native_data_move(s, pointer, bx, y);
	native_data_move(s, pointer, bx + 1, y);
	assert(client_roundtrip(&b, s) && client_roundtrip(&b, s));
	CHECK(target.enters == 1 && target.target == right.surface && target.motions == 1);
	CHECK(native_capture_pixel(s, &public, bx + 3, y) == 0x00ff00);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&b, s));
	CHECK(!tp_native_drag_active(s) && target.drops == 1 && target.leaves == 1);
	CHECK(b.pointer_focus == right.surface);
	CHECK(native_capture_pixel(s, &public, bx + 3, y) == 0x0000ff);
	assert(target.drag);
	native_data_transfer(s, &a, &b, target.drag, NULL, NULL);
	wl_data_offer_finish(target.drag);
	assert(client_roundtrip(&b, s) && client_roundtrip(&a, s));
	CHECK(origin.finished == 1);
	wl_data_source_destroy(drag);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	drag = native_source(&a, &origin, true);
	wl_data_device_start_drag(source_device, drag, left.surface, icon, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	tp_session_lock_set_native(s, true);
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s) && origin.cancelled == 1);
	CHECK(native_capture_pixel(s, &public, ax, y) == 0);
	tp_session_lock_set_native(s, false);
	wl_data_source_destroy(drag);

	native_data_button(s, pointer, true);
	assert(client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface);
	drag = native_source(&a, &origin, true);
	wl_data_device_start_drag(source_device, drag, left.surface, NULL, a.pointer_button_serial);
	assert(client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	wl_data_source_destroy(drag);
	assert(client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s));
	native_data_button(s, pointer, false);
	assert(client_roundtrip(&a, s));
	CHECK(a.pointer_focus == left.surface && target.drops == 1);

	wl_surface_destroy(icon);
	wl_buffer_destroy(green);
	wl_data_source_destroy(clip);
	zwlr_data_control_source_v1_destroy(primary);
	zwlr_data_control_device_v1_destroy(wlr);
	if (control.sel_offer)
		ext_data_control_offer_v1_destroy(control.sel_offer);
	ext_data_control_device_v1_destroy(ext);
	zwp_primary_selection_device_v1_destroy(primary_device);
	for (unsigned i = 0; i < origin.count; i++)
		wl_data_offer_destroy(origin.offers[i]);
	for (unsigned i = 0; i < target.count; i++)
		wl_data_offer_destroy(target.offers[i]);
	wl_data_device_release(source_device);
	wl_data_device_release(target_device);
	destroy_layer(&left);
	destroy_layer(&right);
	destroy_layer(&middle);
	wl_buffer_destroy(a.buffer);
	wl_buffer_destroy(b.buffer);
	wl_buffer_destroy(public.buffer);
	native_disconnect(&a);
	native_disconnect(&b);
	native_disconnect(&public);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_native_data");
}

static int test_native_desktop(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client app = {0}, bar = {0};
	struct tp_monitor *primary = server->selmon;
	native_connect(&app, server, 0, false);
	native_connect(&bar, server, 0, false);
	CHECK(bar.has_wlr_foreign_toplevel && bar.has_ext_foreign_toplevel &&
		bar.has_ext_workspace);
	assert(bar.wlr_ft_mgr && bar.ext_ft_list && bar.ws_mgr && bar.seat && bar.output);
	assert(client_roundtrip(&bar, server));
	CHECK(bar.ws_group_count >= 1);
	CHECK(bar.ws_count == TP_TAG_COUNT);
	char id1[96], id2[96];
	snprintf(id1, sizeof(id1), "%s:1", primary->output->name);
	snprintf(id2, sizeof(id2), "%s:2", primary->output->name);
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	for (size_t i = 0; i < bar.ws_count; i++) {
		if (!strcmp(bar.ws_items[i].id, id1))
			ws1 = &bar.ws_items[i];
		else if (!strcmp(bar.ws_items[i].id, id2))
			ws2 = &bar.ws_items[i];
	}
	assert(ws1 && ws2);
	CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
	CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) == 0);

	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window_app(&app, &window, "dock-app", "Dock Window");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&app, server));
	assert(window.configured);
	assert(client_roundtrip(&app, server) && client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr_count == 1 && bar.ft_ext_count == 1);
	CHECK(!strcmp(bar.ft_wlr[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_wlr[0].app_id, "dock-app"));
	CHECK(!strcmp(bar.ft_ext[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_ext[0].app_id, "dock-app"));
	CHECK(bar.ft_wlr[0].output_entered);

	zwlr_foreign_toplevel_handle_v1_activate(bar.ft_wlr[0].handle, bar.seat);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	for (unsigned i = 0; i < 100 && app.keyboard_focus != window.surface; i++)
		assert(pump(&app, server));
	CHECK(bar.ft_wlr[0].activated);
	CHECK(app.keyboard_focus == window.surface);

	zwlr_foreign_toplevel_handle_v1_set_fullscreen(bar.ft_wlr[0].handle, bar.output);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].fullscreen);

	zwlr_foreign_toplevel_handle_v1_unset_fullscreen(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server) &&
		client_roundtrip(&bar, server));
	CHECK(!bar.ft_wlr[0].fullscreen);

	ext_workspace_handle_v1_deactivate(ws1->handle);
	ext_workspace_handle_v1_activate(ws2->handle);
	ext_workspace_manager_v1_commit(bar.ws_mgr);
	assert(client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(2));
	CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
	CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) == 0);

	ext_workspace_handle_v1_deactivate(ws2->handle);
	ext_workspace_handle_v1_activate(ws1->handle);
	ext_workspace_manager_v1_commit(bar.ws_mgr);
	assert(client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(1));

	tp_session_lock_set_native(server, true);
	assert(client_roundtrip(&bar, server));
	zwlr_foreign_toplevel_handle_v1_close(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));
	CHECK(!window.closed && !bar.ft_wlr[0].closed);
	tp_session_lock_set_native(server, false);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));

	zwlr_foreign_toplevel_handle_v1_close(bar.ft_wlr[0].handle);
	assert(client_roundtrip(&bar, server) && client_roundtrip(&app, server));
	CHECK(window.closed);
	xdg_toplevel_destroy(window.toplevel);
	xdg_surface_destroy(window.xdg_surface);
	wl_surface_destroy(window.surface);
	assert(client_roundtrip(&app, server) && client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].closed);
	CHECK(bar.ft_ext[0].closed);

	(void)pointer;
	wl_buffer_destroy(app.buffer);
	native_disconnect(&app);
	native_disconnect(&bar);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_desktop");
}

static int open_render_node(void) {
	glob_t nodes = {0};
	int fd = -1;
	if (glob("/dev/dri/renderD*", 0, NULL, &nodes) == 0)
		for (size_t i = 0; i < nodes.gl_pathc && fd < 0; i++)
			fd = open(nodes.gl_pathv[i], O_RDWR | O_CLOEXEC);
	globfree(&nodes);
	return fd;
}

static struct wl_buffer *native_dmabuf_buffer(struct test_client *client, int width,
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

static int test_native_capture(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client ordinary = {0}, capture = {0}, app = {0};
	native_connect(&ordinary, server, 0, false);
	CHECK(!ordinary.has_screencopy && !ordinary.has_image_copy &&
		!ordinary.has_output_capture_src && !ordinary.has_toplevel_capture_src);

	native_connect(&capture, server, TP_WIRE_ROLE_CAPTURE, false);
	CHECK(capture.has_screencopy && capture.has_image_copy &&
		capture.has_output_capture_src && capture.has_toplevel_capture_src);
	assert(capture.screencopy_mgr && capture.image_copy_mgr &&
		capture.output_src_mgr && capture.toplevel_src_mgr && capture.output);
	/* linux_dmabuf is advertised only when the renderer exposes DRM
	 * formats. Headless SHM sessions without a render node skip the
	 * DMA-BUF copy path below and still prove role grants + SHM. */
	bool have_dmabuf = capture.linux_dmabuf != NULL;

	native_connect(&app, server, 0, false);
	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window(&app, &window, "Native capture");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&app, server));
	assert(window.configured);
	if (window.width > 64 && window.height > 64) {
		/* Replace the seed buffer with a full-size red fill so
		 * chrome-first content clears and screencopy hits client pixels. */
		struct wl_buffer *fill = native_pixels(&app, window.width, window.height,
			window.width * 4, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
		window.buffer = fill;
		wl_surface_attach(window.surface, fill, 0, 0);
		wl_surface_damage(window.surface, 0, 0, window.width, window.height);
		wl_surface_commit(window.surface);
	}
	for (unsigned i = 0; i < 40; i++) {
		wlr_output_schedule_frame(server->selmon->output);
		assert(client_roundtrip(&app, server) && client_roundtrip(&capture, server));
	}
	CHECK(capture.ft_ext_count >= 1);

	/* Output SHM screencopy returns the red window pixel when the
	 * renderer can read back through DRM. SHM-only headless sessions
	 * still exercise the capture grant and frame path above. */
	{
		assert(wl_list_length(&server->clients) == 1);
		struct tp_client *mapped = wl_container_of(server->clients.next, mapped, link);
		/* Sample inside the client buffer, after the tiling gaps. */
		unsigned x = (unsigned)(mapped->content_geom.x - server->selmon->area.x + 4);
		unsigned y = (unsigned)(mapped->content_geom.y - server->selmon->area.y + 4);
		uint32_t got = native_capture_pixel(server, &capture, x, y);
		if (have_dmabuf)
			CHECK(got == 0xff0000);
		else if (got != 0xff0000)
			fprintf(stderr,
				"native-capture: SHM-only renderer pixel 0x%06x (colour check skipped)\n",
				got);
	}

	if (have_dmabuf) {
		/* Screencopy advertises a DMA-BUF target and completes a GPU copy. */
		struct test_screencopy_state shot = {0};
		struct zwlr_screencopy_frame_v1 *frame =
			zwlr_screencopy_manager_v1_capture_output(capture.screencopy_mgr, 0,
				capture.output);
		zwlr_screencopy_frame_v1_add_listener(frame, &sc_frame_listener, &shot);
		assert(client_roundtrip(&capture, server));
		CHECK(shot.buffer_done && shot.got_dmabuf);
		CHECK(shot.dmabuf_format == DRM_FORMAT_XRGB8888);
		struct gbm_device *gbm = NULL;
		struct gbm_bo *bo = NULL;
		struct wl_buffer *dma = native_dmabuf_buffer(&capture, (int)shot.dmabuf_width,
			(int)shot.dmabuf_height, &gbm, &bo);
		zwlr_screencopy_frame_v1_copy(frame, dma);
		wlr_output_schedule_frame(server->selmon->output);
		for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
			assert(pump(&capture, server));
		CHECK(shot.ready && !shot.failed);
		zwlr_screencopy_frame_v1_destroy(frame);
		wl_buffer_destroy(dma);
		gbm_bo_destroy(bo);
		gbm_device_destroy(gbm);
	}

	/* Window source SHM session returns the mapped toplevel pixels. */
	struct test_icc_session_state sess = {0};
	struct ext_image_capture_source_v1 *source =
		ext_foreign_toplevel_image_capture_source_manager_v1_create_source(
			capture.toplevel_src_mgr, capture.ft_ext[0].handle);
	struct ext_image_copy_capture_session_v1 *session =
		ext_image_copy_capture_manager_v1_create_session(capture.image_copy_mgr,
			source, 0);
	ext_image_copy_capture_session_v1_add_listener(session, &icc_session_listener, &sess);
	ext_image_capture_source_v1_destroy(source);
	for (unsigned i = 0; i < 20 && !sess.done; i++)
		assert(client_roundtrip(&capture, server));
	CHECK(sess.done && sess.has_shm_format && sess.width == 64 && sess.height == 64);
	if (have_dmabuf)
		CHECK(sess.has_dmabuf_device && sess.has_dmabuf_format);

	uint32_t *pixels = NULL;
	struct wl_buffer *shm = native_pixels(&capture, (int)sess.width, (int)sess.height,
		(int)sess.width * 4, sess.shm_format, 0, &pixels);
	struct test_icc_frame_state fst = {0};
	struct ext_image_copy_capture_frame_v1 *icc_frame =
		ext_image_copy_capture_session_v1_create_frame(session);
	ext_image_copy_capture_frame_v1_add_listener(icc_frame, &icc_frame_listener, &fst);
	ext_image_copy_capture_frame_v1_attach_buffer(icc_frame, shm);
	ext_image_copy_capture_frame_v1_capture(icc_frame);
	wlr_output_schedule_frame(server->selmon->output);
	for (int i = 0; i < 100 && !fst.ready && !fst.failed; i++)
		assert(pump(&capture, server));
	CHECK(fst.ready && !fst.failed);
	CHECK((pixels[0] & 0xffffff) == 0xff0000);
	munmap(pixels, (size_t)sess.width * sess.height * 4);
	ext_image_copy_capture_frame_v1_destroy(icc_frame);
	wl_buffer_destroy(shm);
	ext_image_copy_capture_session_v1_destroy(session);

	(void)pointer;
	wl_buffer_destroy(app.buffer);
	xdg_toplevel_destroy(window.toplevel);
	xdg_surface_destroy(window.xdg_surface);
	wl_surface_destroy(window.surface);
	native_disconnect(&app);
	native_disconnect(&capture);
	native_disconnect(&ordinary);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_capture");
}

static int test_native_output_control(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client client = {0};
	struct tp_monitor *primary = server->selmon;
	assert(primary && primary->output);
	native_connect(&client, server, 0, false);
	CHECK(client.has_output_mgmt && client.has_output_power && client.has_gamma_control);
	assert(client.output_mgr && client.output_power_mgr && client.gamma_mgr && client.output);

	struct test_om_state omst = {0};
	zwlr_output_manager_v1_add_listener(client.output_mgr, &om_mgr_listener, &omst);
	for (unsigned i = 0; i < 20 && !omst.got_done; i++)
		assert(client_roundtrip(&client, server));
	CHECK(omst.got_done && omst.head_count >= 1);
	CHECK(!strcmp(omst.heads[0].name, primary->output->name));
	CHECK(omst.heads[0].enabled);

	struct zwlr_output_configuration_v1 *tcfg =
		zwlr_output_manager_v1_create_configuration(client.output_mgr, omst.serial);
	struct test_om_cfg_state tcst = {0};
	zwlr_output_configuration_v1_add_listener(tcfg, &om_cfg_listener, &tcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		struct zwlr_output_configuration_head_v1 *ch =
			zwlr_output_configuration_v1_enable_head(tcfg, omst.heads[i].head);
		if (i == 0)
			zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(2.0));
	}
	zwlr_output_configuration_v1_test(tcfg);
	for (unsigned i = 0; i < 20 && !tcst.succeeded && !tcst.failed && !tcst.cancelled; i++)
		assert(client_roundtrip(&client, server));
	CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
	zwlr_output_configuration_v1_destroy(tcfg);

	struct zwlr_output_configuration_v1 *acfg =
		zwlr_output_manager_v1_create_configuration(client.output_mgr, omst.serial);
	struct test_om_cfg_state acst = {0};
	zwlr_output_configuration_v1_add_listener(acfg, &om_cfg_listener, &acst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		struct zwlr_output_configuration_head_v1 *ch =
			zwlr_output_configuration_v1_enable_head(acfg, omst.heads[i].head);
		if (i == 0)
			zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(1.5));
	}
	omst.got_done = false;
	zwlr_output_configuration_v1_apply(acfg);
	for (unsigned i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
		assert(client_roundtrip(&client, server));
	CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
	CHECK(primary->output->scale > 1.49f && primary->output->scale < 1.51f);
	zwlr_output_configuration_v1_destroy(acfg);

	struct zwlr_output_configuration_v1 *rcfg =
		zwlr_output_manager_v1_create_configuration(client.output_mgr, omst.serial);
	struct test_om_cfg_state rcst = {0};
	zwlr_output_configuration_v1_add_listener(rcfg, &om_cfg_listener, &rcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		struct zwlr_output_configuration_head_v1 *ch =
			zwlr_output_configuration_v1_enable_head(rcfg, omst.heads[i].head);
		if (i == 0)
			zwlr_output_configuration_head_v1_set_scale(ch, wl_fixed_from_double(1.0));
	}
	omst.got_done = false;
	zwlr_output_configuration_v1_apply(rcfg);
	for (unsigned i = 0; i < 25 && (!rcst.succeeded || !omst.got_done); i++)
		assert(client_roundtrip(&client, server));
	CHECK(rcst.succeeded);
	CHECK(primary->output->scale > 0.99f && primary->output->scale < 1.01f);
	zwlr_output_configuration_v1_destroy(rcfg);

	struct test_power_state pst = {0};
	struct zwlr_output_power_v1 *power =
		zwlr_output_power_manager_v1_get_output_power(client.output_power_mgr, client.output);
	zwlr_output_power_v1_add_listener(power, &power_listener, &pst);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && !pst.failed);
	CHECK(pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
	pst.got_mode = false;
	zwlr_output_power_v1_set_mode(power, ZWLR_OUTPUT_POWER_V1_MODE_OFF);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_OFF);
	CHECK(!primary->output->enabled);
	pst.got_mode = false;
	zwlr_output_power_v1_set_mode(power, ZWLR_OUTPUT_POWER_V1_MODE_ON);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
	CHECK(primary->output->enabled);
	zwlr_output_power_v1_destroy(power);

	struct test_gamma_state gst = {0};
	struct zwlr_gamma_control_v1 *gamma =
		zwlr_gamma_control_manager_v1_get_gamma_control(client.gamma_mgr, client.output);
	zwlr_gamma_control_v1_add_listener(gamma, &gamma_listener, &gst);
	for (unsigned i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
		assert(client_roundtrip(&client, server));
	CHECK(gst.got_size && !gst.failed && gst.size >= 2);
	size_t bytes = (size_t)gst.size * 3 * sizeof(uint16_t);
	uint16_t *table = calloc(gst.size * 3, sizeof(uint16_t));
	assert(table);
	for (uint32_t i = 0; i < gst.size; i++) {
		uint16_t v = (uint16_t)((i * 65535u) / (gst.size - 1));
		table[i] = v;
		table[gst.size + i] = v;
		table[2 * gst.size + i] = v / 2;
	}
	int fd = memfd_create("native-gamma", MFD_CLOEXEC);
	assert(fd >= 0 && write(fd, table, bytes) == (ssize_t)bytes);
	lseek(fd, 0, SEEK_SET);
	zwlr_gamma_control_v1_set_gamma(gamma, fd);
	close(fd);
	assert(client_roundtrip(&client, server));
	/* A worker thread reads the table and wakes the loop through its
	 * eventfd; the protocol has no success event, so block on the loop
	 * until the ramp lands. The timeout only bounds a hang on failure. */
	for (unsigned i = 0; i < 50 && !primary->native_client_gamma && !gst.failed; i++)
		assert(tp_server_dispatch(server, 100) >= 0);
	CHECK(primary->native_client_gamma != NULL && !gst.failed);
	/* Destroy restores the host baseline through set_gamma(NULL). */
	zwlr_gamma_control_v1_destroy(gamma);
	for (unsigned i = 0; i < 10; i++)
		assert(client_roundtrip(&client, server));
	CHECK(primary->native_client_gamma == NULL);
	free(table);

	(void)pointer;
	native_disconnect(&client);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_output_control");
}

struct native_ime_rectangle {
	int32_t x, y, width, height;
	unsigned events;
};

static void native_ime_rectangle(void *data, struct zwp_input_popup_surface_v2 *popup,
	int32_t x, int32_t y, int32_t width, int32_t height) {
	(void)popup;
	struct native_ime_rectangle *rect = data;
	*rect = (struct native_ime_rectangle){x, y, width, height, rect->events + 1};
}

static const struct zwp_input_popup_surface_v2_listener native_ime_popup_listener = {
	.text_input_rectangle = native_ime_rectangle,
};

static int test_native_ime(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client editor = {0}, method = {0}, public = {0};
	native_connect(&editor, server, 0, false);
	native_connect(&method, server, 0, false);
	native_connect(&public, server, TP_WIRE_ROLE_LOCKER, true);
	assert(editor.text_input_mgr && method.input_method_mgr && public.lock_mgr);

	struct test_window window;
	configure_window(&editor, &window, "Native IME editor");
	window.buffer = native_pixels(&editor, 64, 64, 256, WL_SHM_FORMAT_XRGB8888,
		0xffff0000, NULL);
	struct test_ti_state text = {0};
	struct zwp_text_input_v3 *ti =
		zwp_text_input_manager_v3_get_text_input(editor.text_input_mgr, editor.seat);
	zwp_text_input_v3_add_listener(ti, &ti_listener, &text);
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&editor, server));
	assert(client_roundtrip(&editor, server));
	assert(tp_cursor_warp(server->cursor, &pointer->base, 4, 4));
	tp_native_pointer_button(server, 10, BTN_LEFT, true);
	tp_native_pointer_button(server, 11, BTN_LEFT, false);
	assert(client_roundtrip(&editor, server));
	CHECK(window.configured && text.entered == window.surface);

	struct test_im_state input = {0};
	struct zwp_input_method_v2 *im =
		zwp_input_method_manager_v2_get_input_method(method.input_method_mgr, method.seat);
	zwp_input_method_v2_add_listener(im, &im_listener, &input);
	assert(client_roundtrip(&method, server));
	zwp_text_input_v3_enable(ti);
	zwp_text_input_v3_set_surrounding_text(ti, "hello", 5, 5);
	zwp_text_input_v3_set_cursor_rectangle(ti, 10, 10, 2, 4);
	zwp_text_input_v3_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	CHECK(input.active && strcmp(input.surrounding, "hello") == 0);
	zwp_input_method_v2_set_preedit_string(im, "nihao", 0, 5);
	zwp_input_method_v2_commit_string(im, "ok");
	zwp_input_method_v2_commit(im, input.dones);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(!strcmp(text.preedit, "nihao") && !strcmp(text.commit, "ok") && text.dones);

	struct wl_surface *surface = wl_compositor_create_surface(method.compositor);
	struct zwp_input_popup_surface_v2 *popup =
		zwp_input_method_v2_get_input_popup_surface(im, surface);
	struct native_ime_rectangle rect = {0};
	zwp_input_popup_surface_v2_add_listener(popup, &native_ime_popup_listener, &rect);
	struct wl_buffer *candidate = native_pixels(&method, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	native_set_buffer(surface, candidate);
	assert(client_roundtrip(&method, server));
	CHECK(rect.events && rect.x == 0 && rect.y == -4 && rect.width == 2);
	CHECK(native_capture_pixel(server, &public, 12, 16) == 0x00ff00);
	tp_cursor_warp(server->cursor, NULL, 12, 16);
	tp_pointer_refocus_now(server);
	tp_native_pointer_button(server, 20, BTN_LEFT, true);
	tp_native_pointer_button(server, 21, BTN_LEFT, false);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(method.pointer_focus == surface && text.entered == window.surface && !text.leaves);

	zwp_text_input_v3_set_cursor_rectangle(ti, 1250, 700, 2, 4);
	zwp_text_input_v3_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
	CHECK(rect.x == 0 && rect.y == -4);
	const char *output_name = server->selmon->output->name;
	assert(tp_monitor_set_mode(server, output_name, 1240, 690, 0, NULL, 0));
	for (unsigned i = 0; i < 10 && rect.x == 0; i++)
		assert(client_roundtrip(&method, server));
	CHECK(rect.x == 26 && rect.y == 26);
	assert(tp_monitor_set_mode(server, output_name, 1280, 720, 0, NULL, 0));
	zwp_text_input_v3_set_cursor_rectangle(ti, 10, 10, 2, 4);
	zwp_text_input_v3_commit(ti);
	assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));

	struct test_im_grab_state keys = {0};
	struct zwp_input_method_keyboard_grab_v2 *grab = zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(grab, &im_grab_listener, &keys);
	assert(client_roundtrip(&method, server));
	CHECK(keys.keymap && keys.repeat && keys.modifiers);
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-ime-test",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	assert(client_roundtrip(&method, server));
	CHECK(!keys.key_events);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 32);
	assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
	CHECK(keys.key_events == 1 && keys.last_key == KEY_A && !editor.key_events);

	struct test_client *lockers[] = {&public, NULL};
	struct test_client native_locker = {0};
	native_connect(&native_locker, server, TP_WIRE_ROLE_LOCKER, false);
	lockers[1] = &native_locker;
	for (size_t i = 0; i < sizeof(lockers) / sizeof(lockers[0]); i++) {
		struct test_client *locker = lockers[i];
		struct test_lock_state locked = {0};
		struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(locker->lock_mgr);
		ext_session_lock_v1_add_listener(lock, &lock_listener, &locked);
		struct wl_surface *cover = wl_compositor_create_surface(locker->compositor);
		struct ext_session_lock_surface_v1 *role =
			ext_session_lock_v1_get_lock_surface(lock, cover, locker->output);
		struct test_lock_surf_state state = {.client = locker, .surface = cover};
		ext_session_lock_surface_v1_add_listener(role, &native_lock_listener, &state);
		for (unsigned j = 0; j < 200 && (!locked.locked || !state.configured); j++) {
			assert(client_roundtrip(locker, server));
			usleep(1000);
		}
		assert(locked.locked && state.configured);
		for (unsigned j = 0; j < 10 && locker->keyboard_focus != cover; j++)
			assert(client_roundtrip(locker, server));
		assert(client_roundtrip(&method, server) && client_roundtrip(&editor, server));
		CHECK(!input.active && !text.entered);
		unsigned ime_keys = keys.key_events;
		if (!i) {
			CHECK(ime_keys == 2 && keys.last_key == KEY_A);
			send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 40);
		}
		send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
		send_key(keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
		assert(client_roundtrip(locker, server) && client_roundtrip(&method, server));
		CHECK(locker->keyboard_focus == cover && locker->key_events == 2);
		CHECK(keys.key_events == ime_keys);
		ext_session_lock_surface_v1_destroy(role);
		wl_surface_destroy(cover);
		ext_session_lock_v1_unlock_and_destroy(lock);
		assert(client_roundtrip(locker, server));
		assert(client_roundtrip(&editor, server));
		CHECK(text.entered == window.surface && !server->locked);
		zwp_text_input_v3_enable(ti);
		zwp_text_input_v3_set_cursor_rectangle(ti, 10, 10, 2, 4);
		zwp_text_input_v3_commit(ti);
		assert(client_roundtrip(&editor, server) && client_roundtrip(&method, server));
		CHECK(input.active);
	}

	zwp_input_popup_surface_v2_destroy(popup);
	assert(client_roundtrip(&method, server));
	CHECK(native_capture_pixel(server, &public, 12, 16) == 0xff0000);

	struct test_window public_window;
	configure_window(&public, &public_window, "Public keyboard handoff");
	public_window.buffer = native_pixels(&public, 320, 240, 1280,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	for (unsigned i = 0; i < 20 && !public_window.configured; i++)
		assert(client_roundtrip(&public, server));
	assert(public_window.configured && client_roundtrip(&public, server));

	unsigned ime_keys = keys.key_events;
	send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	assert(client_roundtrip(&method, server));
	CHECK(keys.key_events == ime_keys + 1 && keys.last_key == KEY_SLASH);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 200, 200));
	CHECK(!tp_native_pointer_button(server, 51, BTN_LEFT, true));
	assert(client_roundtrip(&public, server) && client_roundtrip(&method, server));
	CHECK(public.keyboard_focus == public_window.surface && !public.slash_on_enter);
	CHECK(keys.key_events == ime_keys + 2 && !input.active);
	unsigned public_keys = public.key_events;
	send_key(keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 52);
	assert(client_roundtrip(&public, server));
	CHECK(public.key_events == public_keys);
	send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	send_key(keyboard, KEY_C, WL_KEYBOARD_KEY_STATE_RELEASED, 54);
	assert(client_roundtrip(&public, server) && client_roundtrip(&method, server));
	CHECK(public.key_events == public_keys + 2 && keys.key_events == ime_keys + 2);

	xdg_toplevel_destroy(public_window.toplevel);
	xdg_surface_destroy(public_window.xdg_surface);
	wl_surface_destroy(public_window.surface);
	wl_buffer_destroy(public_window.buffer);
	zwp_input_method_keyboard_grab_v2_release(grab);
	wl_surface_destroy(surface);
	wl_buffer_destroy(candidate);
	zwp_input_method_v2_destroy(im);
	zwp_text_input_v3_destroy(ti);
	xdg_toplevel_destroy(window.toplevel);
	xdg_surface_destroy(window.xdg_surface);
	wl_surface_destroy(window.surface);
	wl_buffer_destroy(window.buffer);
	native_disconnect(&native_locker);
	native_disconnect(&editor);
	native_disconnect(&method);
	native_disconnect(&public);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_ime");
}

static int test_native_scene(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client native = {.shm_fd = -1}, capture = {0};
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	native.display = wl_display_connect_to_fd(pair[1]);
	assert(native.display);
	native.registry = wl_display_get_registry(native.display);
	wl_registry_add_listener(native.registry, &native_registry_listener, &native);
	assert(client_roundtrip(&native, server));
	assert(native.shm && native.compositor && native.wm_base && native.layer_shell);
	CHECK(!native.has_screencopy);
	assert(native.subcompositor_name);
	struct wl_subcompositor *subcompositor = wl_registry_bind(native.registry,
		native.subcompositor_name, &wl_subcompositor_interface, 1);

	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	struct wl_client *grant = wl_client_create(server->display, pair[0]);
	assert(grant && tp_security_add_capture_client(server, grant));
	capture.display = wl_display_connect_to_fd(pair[1]);
	assert(capture.display);
	capture.registry = wl_display_get_registry(capture.display);
	wl_registry_add_listener(capture.registry, &native_registry_listener, &capture);
	assert(client_roundtrip(&capture, server));
	assert(capture.screencopy_mgr && capture.output && capture.shm);
	uint32_t background = native_capture_pixel(server, &capture, 4, 4);

	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct wl_buffer *green = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff00ff00, NULL);
	struct wl_buffer *blue = native_pixels(&native, 16, 16, 64,
		WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	struct test_window window;
	configure_window(&native, &window, "Native scene");
	window.buffer = red;
	struct native_membership membership = {0};
	wl_surface_add_listener(window.surface, &native_membership_listener, &membership);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	assert(client_roundtrip(&native, server));
	CHECK(membership.entered == 1);
	struct tp_monitor *primary = server->selmon;
	assert(tp_output_layout_add(server->output_layout, primary->output, 0, 0));
	struct wlr_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra);
	assert(tp_output_layout_add(server->output_layout, extra, 40, 0));
	assert(tp_monitor_set_scale(server, extra->name, 1.25f));
	assert(client_roundtrip(&native, server));
	assert(client_roundtrip(&native, server));
	for (unsigned i = 0; i < 10 && membership.entered < 2; i++)
		assert(client_roundtrip(&native, server));
	CHECK(native.output_count == 2);
	CHECK(membership.entered == 2);
	CHECK(membership.scale == 2);
	assert(tp_output_layout_add(server->output_layout, extra, 64, 0));
	for (unsigned i = 0; i < 10 && (!membership.left || membership.scale != 1); i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.left == 1 && membership.scale == 1);
	assert(tp_output_layout_add(server->output_layout, extra, 48, 0));
	for (unsigned i = 0; i < 10 && membership.entered < 3; i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.entered == 3 && membership.scale == 2);
	wlr_output_destroy(extra);
	for (unsigned i = 0; i < 10 && (membership.left < 2 || membership.scale != 1); i++)
		assert(client_roundtrip(&native, server));
	CHECK(membership.left == 2 && membership.scale == 1);
	test_native_seat(server, &native, &capture, window.surface, blue, keyboard, pointer);

	struct wl_surface *child = wl_compositor_create_surface(native.compositor);
	struct native_membership child_membership = {0};
	wl_surface_add_listener(child, &native_membership_listener, &child_membership);
	struct wl_subsurface *sub = wl_subcompositor_get_subsurface(subcompositor,
		child, window.surface);
	wl_subsurface_set_position(sub, 2, 2);
	native_set_buffer(child, blue);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	CHECK(child_membership.entered == 0);
	wl_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	assert(client_roundtrip(&native, server));
	CHECK(child_membership.entered == 1);
	wl_subsurface_place_below(sub, window.surface);
	wl_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	wl_subsurface_place_above(sub, window.surface);
	wl_surface_commit(window.surface);
	wl_subsurface_set_desync(sub);
	native_set_buffer(child, green);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	wl_subsurface_destroy(sub);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	/* A parked SHM leaf outlives the renderer that uploaded it. */
	wl_signal_emit_mutable(&server->renderer->events.lost, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(server->renderer_recoveries == 1);
	wl_surface_destroy(child);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	child = wl_compositor_create_surface(native.compositor);
	sub = wl_subcompositor_get_subsurface(subcompositor, child, window.surface);
	native_set_buffer(child, blue);
	wl_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	wl_subsurface_destroy(sub);
	wl_surface_destroy(child);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	native.buffer = blue;
	struct test_popup popup = {0}, nested = {0};
	native_popup(&native, &popup, window.xdg_surface, NULL, 20);
	for (int i = 0; i < 20 && !popup.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(popup.configured);
	assert(client_roundtrip(&native, server));
	native.buffer = green;
	native_popup(&native, &nested, popup.xdg_surface, NULL, 2);
	for (int i = 0; i < 20 && !nested.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(nested.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 20, 20) == 0x0000ff);
	CHECK(native_capture_pixel(server, &capture, 24, 24) == 0x00ff00);
	native_set_buffer(window.surface, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(!native.keyboard_focus);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(native_capture_pixel(server, &capture, 24, 24) == background);
	native_popup_destroy(&nested);
	native_popup_destroy(&popup);
	window.configured = false;
	wl_surface_commit(window.surface);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	struct test_layer layer;
	native.buffer = green;
	const uint32_t anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
	create_layer(&native, &layer, ZWLR_LAYER_SHELL_V1_LAYER_TOP, anchor,
		16, 16, 16, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(layer.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	CHECK(native_capture_pixel(server, &capture, 4, 20) == 0xff0000);
	struct test_popup panel_popup = {0};
	native.buffer = blue;
	native_popup(&native, &panel_popup, NULL, layer.layer_surface, 2);
	for (int i = 0; i < 20 && !panel_popup.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(panel_popup.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x0000ff);
	native_set_buffer(layer.surface, NULL);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	native_popup_destroy(&panel_popup);
	layer.configured = false;
	native.buffer = green;
	zwlr_layer_surface_v1_set_anchor(layer.layer_surface, anchor);
	zwlr_layer_surface_v1_set_size(layer.layer_surface, 16, 16);
	wl_surface_commit(layer.surface);
	for (int i = 0; i < 20 && !layer.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(layer.configured);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0x00ff00);
	destroy_layer(&layer);
	assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);

	/* R5 finding 1: a child borrows its parent's keyboard owner. Destroy
	 * the parent while the child surface survives (the child is parked),
	 * then drain the deferred sync, which reads every owner. ASan reports
	 * a use-after-free here if the borrowed owner is not cleared. */
	struct test_window doomed;
	configure_window(&native, &doomed, "Native doomed parent");
	doomed.buffer = blue;
	for (int i = 0; i < 20 && !doomed.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(doomed.configured);
	struct wl_surface *orphan = wl_compositor_create_surface(native.compositor);
	struct wl_subsurface *orphan_sub = wl_subcompositor_get_subsurface(subcompositor,
		orphan, doomed.surface);
	native_set_buffer(orphan, green);
	wl_surface_commit(doomed.surface);
	assert(client_roundtrip(&native, server));
	xdg_toplevel_destroy(doomed.toplevel);
	xdg_surface_destroy(doomed.xdg_surface);
	wl_surface_destroy(doomed.surface);
	for (int i = 0; i < 5; i++)
		assert(client_roundtrip(&native, server));
	native_set_buffer(orphan, blue);
	for (int i = 0; i < 5; i++)
		assert(client_roundtrip(&native, server));
	CHECK(native_capture_pixel(server, &capture, 4, 4) == 0xff0000);
	wl_subsurface_destroy(orphan_sub);
	wl_surface_destroy(orphan);
	assert(client_roundtrip(&native, server));

	wl_buffer_destroy(red);
	wl_buffer_destroy(green);
	wl_buffer_destroy(blue);
	/* Disconnect with a mapped role and applied child, then check for stale pixels. */
	child = wl_compositor_create_surface(native.compositor);
	sub = wl_subcompositor_get_subsurface(subcompositor, child, window.surface);
	wl_surface_commit(window.surface);
	assert(client_roundtrip(&native, server));
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	emit_motion(server, pointer, 1, 1, 30);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 31);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 32);
	assert(client_roundtrip(&native, server));
	CHECK(native.pointer_focus == window.surface && native.keyboard_focus == window.surface);
	wl_proxy_destroy((struct wl_proxy *)sub);
	wl_proxy_destroy((struct wl_proxy *)subcompositor);
	wl_proxy_destroy((struct wl_proxy *)child);
	wl_proxy_destroy((struct wl_proxy *)window.toplevel);
	wl_proxy_destroy((struct wl_proxy *)window.xdg_surface);
	wl_proxy_destroy((struct wl_proxy *)window.surface);
	native_disconnect(&native);
	CHECK(native_capture_pixel(server, &capture, 4, 4) == background);
	CHECK(!tp_native_has_keyboard_focus(server));
	native_disconnect(&capture);

	tp_server_finish_native_scene(server);
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_server_adopt_native_scene(server, pair[0]));
	native = (struct test_client){.display = wl_display_connect_to_fd(pair[1])};
	assert(native.display);
	native.registry = wl_display_get_registry(native.display);
	wl_registry_add_listener(native.registry, &native_registry_listener, &native);
	assert(client_roundtrip(&native, server));
	assert(tp_monitor_set_scale(server, server->selmon->output->name, 1.25f));
	assert(client_roundtrip(&native, server));
	configure_window(&native, &window, "Native scene shutdown");
	struct native_membership initial = {.before_configure = &window};
	wl_surface_add_listener(window.surface, &native_membership_listener, &initial);
	assert(native.fractional_manager);
	uint32_t fraction = 0;
	struct wp_fractional_scale_v1 *fractional =
		wp_fractional_scale_manager_v1_get_fractional_scale(native.fractional_manager, window.surface);
	wp_fractional_scale_v1_add_listener(fractional, &native_fractional_listener, &fraction);
	for (int i = 0; i < 20 && !window.configured; i++)
		assert(client_roundtrip(&native, server));
	assert(window.configured && client_roundtrip(&native, server));
	CHECK(initial.early_scale && initial.scale == 2 && fraction == 150);
	wp_fractional_scale_v1_destroy(fractional);
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	wl_proxy_destroy((struct wl_proxy *)window.buffer);
	wl_proxy_destroy((struct wl_proxy *)window.toplevel);
	wl_proxy_destroy((struct wl_proxy *)window.xdg_surface);
	wl_proxy_destroy((struct wl_proxy *)window.surface);
	native_disconnect(&native);
	CHECK_DONE("test_native_scene");
}

static int probe_launched_wayland_peer(const char *role, const char *result) {
	struct test_client peer = {0};
	peer.display = wl_display_connect(NULL);
	if (!peer.display)
		return 1;
	peer.registry = wl_display_get_registry(peer.display);
	wl_registry_add_listener(peer.registry, &native_registry_listener, &peer);
	bool locker = !strcmp(role, "locker");
	bool ok = wl_display_roundtrip(peer.display) >= 0 &&
		!!peer.lock_mgr == locker && !!peer.screencopy_mgr == !locker;
	native_disconnect(&peer);
	FILE *file = fopen(result, "w");
	if (!file)
		return 1;
	fputs(ok ? "pass\n" : "fail\n", file);
	return fclose(file) != 0 || !ok;
}

static bool wait_for_launch_probe(struct tp_server *server, const char *path) {
	for (int i = 0; i < 400; i++) {
		tp_server_dispatch(server, 5);
		FILE *file = fopen(path, "r");
		if (!file)
			continue;
		char result[16];
		bool read = fgets(result, sizeof(result), file) != NULL;
		fclose(file);
		if (read)
			return !strcmp(result, "pass\n");
	}
	return false;
}

static int test_native_public(struct tp_server *server, struct wlr_keyboard *keyboard,
	struct wlr_pointer *pointer) {
	struct test_client client = {.shm_fd = -1};
	client.display = wl_display_connect(NULL);
	assert(client.display);
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &native_registry_listener, &client);
	assert(client_roundtrip(&client, server));
	CHECK(client.compositor && client.wm_base && client.shm);
	CHECK(!server->legacy_loop_watched && !server->compositor && !server->xdg_shell);
	CHECK(!keyboard->keymap);
	struct wlr_keyboard second_keyboard;
	wlr_keyboard_init(&second_keyboard, &keyboard_impl, "second native keyboard");
	tp_keyboard_add(server, &second_keyboard.base);
	send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	send_key(&second_keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 1);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	send_key(keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 2);
	CHECK(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT);
	wlr_keyboard_finish(&second_keyboard);
	CHECK(!(server->tam_kb_state.depressed & TAM_KEYMAP_MOD_SHIFT));
	CHECK(!client.lock_mgr && !client.screencopy_mgr);
	char locker_result[PATH_MAX], capture_result[PATH_MAX];
	snprintf(locker_result, sizeof(locker_result), "%s/locker-result", getenv("XDG_RUNTIME_DIR"));
	snprintf(capture_result, sizeof(capture_result), "%s/capture-result", getenv("XDG_RUNTIME_DIR"));
	const char *locker[] = {"/proc/self/exe", "--probe-wayland-peer", "locker", locker_result, NULL};
	const char *capture[] = {"/proc/self/exe", "--probe-wayland-peer", "capture", capture_result, NULL};
	CHECK(tp_session_lock_launch_argv(server, locker));
	CHECK(!tp_session_lock_launch_argv(server, locker));
	tp_capture_launch_argv(server, capture);
	CHECK(wait_for_launch_probe(server, locker_result));
	CHECK(wait_for_launch_probe(server, capture_result));
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(!tp_native_locker_running(server));

	struct test_window first, second;
	configure_window_app(&client, &first, "native.first", "Native first");
	configure_window_app(&client, &second, "native.second", "Native second");
	first.buffer = create_sized_buffer(&client, 96, 72);
	second.buffer = create_sized_buffer(&client, 96, 72);
	for (int i = 0; i < 12; i++)
		assert(client_roundtrip(&client, server));
	CHECK(wl_list_length(&server->clients) == 2);
	struct tp_client *a = NULL, *b = NULL, *c;
	wl_list_for_each(c, &server->clients, link) {
		if (!strcmp(tp_client_app_id(c), "native.first"))
			a = c;
		if (!strcmp(tp_client_app_id(c), "native.second"))
			b = c;
	}
	assert(a && b && a->mon && b->mon);
	CHECK(a->id != b->id && tp_client_by_id(server, a->id) == a);
	assert(b->content_shown);
	int before_frames = surface_frame_done_count;
	/* A visible surface still gets a frame for a commit without damage. */
	wl_callback_add_listener(wl_surface_frame(second.surface),
		&surface_frame_done_listener, NULL);
	wl_surface_commit(second.surface);
	for (int i = 0; i < 50 && surface_frame_done_count == before_frames; i++) {
		assert(client_roundtrip(&client, server));
		usleep(2000);
	}
	CHECK(surface_frame_done_count == before_frames + 1);
	struct tp_rect overlap;
	CHECK(!tp_rect_intersection(&overlap, &a->geom, &b->geom));
	tp_focus(server, a);
	CHECK(tp_focused(server) == a);
	char response[4096];
	CHECK(ipc_test_exchange(&client, server, getenv("TAM_PANE_SOCKET"),
		"windows\n", response, sizeof(response)));
	CHECK(strstr(response, "native.first") && strstr(response, "native.second"));
	tp_client_set_tags(a, tp_tag_mask(2));
	assert(client_roundtrip(&client, server));
	CHECK(!tp_client_scene_is_enabled(a) && tp_client_scene_is_enabled(b));
	uint64_t id = a->id;
	wl_surface_attach(first.surface, NULL, 0, 0);
	wl_surface_commit(first.surface);
	assert(client_roundtrip(&client, server));
	CHECK(!tp_client_by_id(server, id));
	first.configured = false;
	xdg_toplevel_set_app_id(first.toplevel, "native.first");
	wl_surface_commit(first.surface);
	for (int i = 0; i < 6; i++)
		assert(client_roundtrip(&client, server));
	CHECK(tp_client_by_id(server, id) == a);

	struct tp_monitor *primary = b->mon;
	struct wlr_output *extra = tp_headless_add_output(primary->output->backend, 640, 480);
	struct tp_monitor *secondary = extra ? extra->data : NULL;
	assert(secondary);
	tp_focus(server, b);
	assert(client_roundtrip(&client, server));
	CHECK(client.keyboard_focus == second.surface);
	/* Clicking empty output space leaves the active window able to type. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 10);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 11);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 12);
	send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	assert(client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	CHECK(client.key_events == 2 && client.keys[0] == KEY_A);
	server->settings.focus_follows_mouse = true;
	emit_motion(server, pointer, 0, 0, 14);
	CHECK(!tp_focused(server));
	for (int i = 0; i < 8 && client.keyboard_focus; i++)
		assert(client_roundtrip(&client, server));
	CHECK(!client.keyboard_focus);
	assert(tp_cursor_warp(server->cursor, &pointer->base, b->geom.x + 10, b->geom.y + 10));
	emit_motion(server, pointer, 0, 0, 15);
	assert(client_roundtrip(&client, server));
	CHECK(tp_focused(server) == b && client.keyboard_focus == second.surface);
	server->settings.focus_follows_mouse = false;
	server->selmon = primary;
	CHECK(create_shm_buffer(&client) == 0);
	struct test_layer panel;
	create_layer_on(&client, &panel, client.outputs[0], ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT, 0, 30, 30,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	for (int i = 0; i < 8; i++)
		assert(client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y + 30);
	CHECK(secondary->usable.y == secondary->area.y);
	/* A click on a layer surface is not a desktop click; the dock closes
	 * its Go menu on desktop.click. Empty space still is one (B48). */
	char hook_cfg[PATH_MAX];
	snprintf(hook_cfg, sizeof(hook_cfg), "%s/desktop-click.lua", getenv("XDG_RUNTIME_DIR"));
	FILE *hf = fopen(hook_cfg, "wb");
	assert(hf);
	fputs("tp.on('desktop.click', function() tp.spawn('desktop-click') end)\n", hf);
	fclose(hf);
	CHECK(tp_lua_load_file(server->lua, hook_cfg, true, &server->settings,
		&server->settings));
	unlink(hook_cfg);
	tp_lua_set_spawn_fn(server->lua, record_hook_spawn);
	hook_event_count = 0;
	/* The panel centers its 2x2 buffer in the top strip. */
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		primary->area.x + (primary->area.w - 2) / 2 + 1, primary->area.y + 1));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 20);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 21);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, server));
	CHECK(!has_hook_event("desktop-click"));
	assert(tp_cursor_warp(server->cursor, &pointer->base,
		secondary->area.x + 20, secondary->area.y + 20));
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 22);
	emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 23);
	for (int i = 0; i < 4; i++)
		assert(client_roundtrip(&client, server));
	CHECK(has_hook_event("desktop-click"));
	destroy_layer(&panel);
	assert(client_roundtrip(&client, server));
	assert(client_roundtrip(&client, server));
	CHECK(primary->usable.y == primary->area.y);
	wl_buffer_destroy(client.buffer);
	munmap(client.shm_data, 16);
	close(client.shm_fd);

	native_disconnect(&client);
	for (int i = 0; i < 8; i++)
		tp_server_dispatch(server, 0);
	CHECK(wl_list_empty(&server->clients));
	wlr_pointer_finish(pointer);
	wlr_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_public");
}

static struct xkb_keymap *compile_fixture_keymap(struct tp_server *s) {
	struct tam_keymap_error err;
	size_t need = 0;
	if (tam_keymap_to_xkb_v1(&s->tam_keymap, NULL, 0, &need, &err) !=
		TAM_KEYMAP_OK) {
		tam_log_error("tam-keymap: XKB_V1 size failed: %s", err.message);
		return NULL;
	}
	char *xkb_text = malloc(need + 1u);
	if (!xkb_text)
		return NULL;
	if (tam_keymap_to_xkb_v1(&s->tam_keymap, xkb_text, need + 1u, NULL, &err) !=
		TAM_KEYMAP_OK) {
		tam_log_error("tam-keymap: XKB_V1 serialize failed: %s", err.message);
		free(xkb_text);
		return NULL;
	}
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!ctx) {
		free(xkb_text);
		return NULL;
	}
	struct xkb_keymap *keymap = xkb_keymap_new_from_string(
		ctx, xkb_text, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	free(xkb_text);
	xkb_context_unref(ctx);
	if (!keymap)
		tam_log_error("tam-keymap: xkb_keymap_new_from_string rejected XKB_V1");
	return keymap;
}

static bool apply_fixture_keymap(struct tp_server *s) {
	struct xkb_keymap *keymap = compile_fixture_keymap(s);
	if (!keymap)
		return false;
	if (s->kb_group)
		wlr_keyboard_set_keymap(&s->kb_group->keyboard, keymap);
	struct tp_keyboard *keyboard;
	wl_list_for_each(keyboard, &s->keyboards, link)
		wlr_keyboard_set_keymap(keyboard->wlr, keymap);
	xkb_keymap_unref(keymap);
	return true;
}

int main(int argc, char **argv) {
	if (argc == 4 && !strcmp(argv[1], "--probe-wayland-peer"))
		return probe_launched_wayland_peer(argv[2], argv[3]);
	struct tp_server server = {0};
	struct wlr_keyboard keyboard;
	struct wlr_pointer pointer;
	struct test_client client = { .shm_fd = -1 };
	tp_settings_defaults(&server.settings);
	/* Native public for probes that already run on the public socket.
	 * Other native_* cases still adopt a private peer through the
	 * legacy fixture until their host wiring is public-ready. */
	bool public_probe = argc == 2 && !strcmp(argv[1], "--native-public");
	bool native_public = public_probe || argc == 3 || (argc == 2 &&
		(!strcmp(argv[1], "--desktop-selector") ||
		 !strcmp(argv[1], "--native-desktop") ||
		 !strcmp(argv[1], "--native-output-control") ||
		 !strcmp(argv[1], "--native-capture")));
	if (!native_public)
		server.fixture_apply_keymap = apply_fixture_keymap;
	if (!(native_public ? tp_server_init(&server) : tp_server_init_legacy_fixture(&server)) ||
		!tp_server_start(&server)) {
		fprintf(stderr, "headless input: compositor setup failed\n");
		tp_server_finish(&server);
		return 1;
	}
	wlr_keyboard_init(&keyboard, &keyboard_impl, "test keyboard");
	tp_keyboard_add(&server, &keyboard.base);
	wlr_pointer_init(&pointer, &pointer_impl, "test pointer");
	tp_pointer_add(&server, &pointer.base);
	tp_input_update_caps(&server);
	if (public_probe)
		return test_native_public(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-lock-idle") == 0)
		return test_native_lock_idle(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-data") == 0)
		return test_native_data(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-desktop") == 0)
		return test_native_desktop(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-output-control") == 0)
		return test_native_output_control(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-capture") == 0)
		return test_native_capture(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-ime") == 0)
		return test_native_ime(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--native-scene") == 0)
		return test_native_scene(&server, &keyboard, &pointer);
	if (argc == 2 && strcmp(argv[1], "--desktop-selector") == 0) {
		int status = test_desktop_selector(&server, &keyboard, &pointer);
		wlr_pointer_finish(&pointer);
		wlr_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if ((argc == 4 || argc == 5) && strcmp(argv[1], "--dock") == 0) {
		int status = test_dock_popup(&server, &pointer, &keyboard, argv[2], argv[3],
			argc == 5 ? argv[4] : NULL);
		wlr_pointer_finish(&pointer);
		wlr_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	if (argc == 3) {
		int status = test_nested_pointer(&server, &pointer, argv[1],
			(float)atof(argv[2]));
		wlr_pointer_finish(&pointer);
		wlr_keyboard_finish(&keyboard);
		tp_server_finish(&server);
		return status;
	}
	client.display = wl_display_connect(NULL);
	if (!client.display) {
		fprintf(stderr, "headless input: cannot connect test client\n");
		goto fail;
	}
	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &registry_listener, &client);
	for (unsigned int i = 0; i < 1000 && !globals_ready(&client); i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(globals_ready(&client));
	if (!globals_ready(&client) || create_shm_buffer(&client) < 0) goto fail;
	/* presentation-time is offered (B6). Without it GTK 4 times frames
	 * from the output's refresh, and a nested output's refresh is 0:
	 * GTK divides by it and crashes. Before 0.1.14 it was missing. */
	CHECK(client.has_presentation);
	configure_window(&client, &client.windows[0], "input-one");
	for (unsigned int i = 0; i < 1000 && !client.windows[0].configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.windows[0].configured);
	if (!client.windows[0].configured) goto fail;
	for (unsigned int i = 0; i < 1000 && wl_list_empty(&server.clients); i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(!wl_list_empty(&server.clients));
	CHECK(client.windows[0].width > 0 && client.windows[0].height > 0);
	struct tp_client *split_target = tp_focused(&server);
	if (!split_target) goto fail;

	/* Surface protocol delivery: enter, preferred scale, and frame-done.
	 * Under TAM_PANE_NODES=tam scene_node owns these; under wlr,
	 * wlr_scene_surface does. Enter must land on enable/arrange (0.7.35),
	 * not only after the first present — otherwise clients like Chromium
	 * paint at scale 1 then resize. */
	{
		CHECK(split_target->toplevel && split_target->toplevel->base);
		struct wlr_surface *ws = split_target->toplevel->base->surface;
		struct tp_monitor *mon = server.selmon;
		CHECK(mon && mon->output);
		tp_arrange_flush(&server);
		for (unsigned int i = 0; i < 20 && wl_list_empty(&ws->current_outputs);
			i++) {
			if (!pump(&client, &server))
				goto fail;
		}
		CHECK(!wl_list_empty(&ws->current_outputs));
		bool on_sel = false;
		struct wlr_surface_output *so;
		wl_list_for_each(so, &ws->current_outputs, link) {
			if (so->output == mon->output)
				on_sel = true;
		}
		CHECK(on_sel);
		/* preferred_buffer_scale needs wl_compositor v6; this client binds
		 * at most v4, so scale is delivered only via fractional-scale. */

		surface_frame_done_count = 0;
		struct wl_callback *fcb =
			wl_surface_frame(client.windows[0].surface);
		CHECK(fcb != NULL);
		wl_callback_add_listener(fcb, &surface_frame_done_listener, NULL);
		wl_surface_commit(client.windows[0].surface);
		for (unsigned int i = 0; i < 60 && surface_frame_done_count == 0; i++) {
			wlr_output_schedule_frame(mon->output);
			if (!pump(&client, &server))
				goto fail;
		}
		CHECK(surface_frame_done_count >= 1);
	}
	tp_arrange_flush(&server);
	struct tp_rect target_box = split_target->geom;
	CHECK(target_box.w > target_box.h);
	CHECK(tp_cursor_warp(server.cursor, &pointer.base,
		target_box.x + target_box.w / 2.0 - 8.0,
		target_box.y + target_box.h / 2.0));

	/* The test xdg-surface configure handler attaches its first buffer. */
	client.windows[1].surface = wl_compositor_create_surface(client.compositor);
	client.windows[1].client = &client;
	client.windows[1].xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base,
		client.windows[1].surface);
	xdg_surface_add_listener(client.windows[1].xdg_surface,
		&surface_listener, &client.windows[1]);
	client.windows[1].toplevel = xdg_surface_get_toplevel(client.windows[1].xdg_surface);
	xdg_toplevel_add_listener(client.windows[1].toplevel, &toplevel_listener,
		&client.windows[1]);
	xdg_toplevel_set_title(client.windows[1].toplevel, "input-two");
	wl_surface_commit(client.windows[1].surface);
	for (unsigned int i = 0; i < 1000 && !client.windows[1].configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.windows[1].configured);
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	CHECK(client.windows[1].width > 0 && client.windows[1].height > 0);

	/* The two tiles now stand tall. Split the new right-hand tile from
	 * just above its midpoint, where the next window should land below. */
	tp_arrange_flush(&server);
	struct tp_client *right_tile = tp_focused(&server);
	if (!right_tile || right_tile == split_target) goto fail;
	CHECK(right_tile->geom.x > split_target->geom.x);
	target_box = right_tile->geom;
	CHECK(target_box.h > target_box.w);
	CHECK(tp_cursor_warp(server.cursor, &pointer.base,
		target_box.x + target_box.w / 2.0,
		target_box.y + target_box.h / 2.0 - 8.0));
	configure_window(&client, &client.windows[2], "split-below-center");
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	tp_arrange_flush(&server);
	struct tp_client *bottom_tile = tp_focused(&server);
	if (!bottom_tile || bottom_tile == right_tile) goto fail;
	CHECK(bottom_tile->geom.x == right_tile->geom.x &&
		bottom_tile->geom.y > right_tile->geom.y);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	tp_focus(&server, right_tile);

	/* Meta+j cycles focus. The binding's J press and release must both stay
	 * inside the compositor, while the ordinary X pair reaches the client. */
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 10);
	send_key(&keyboard, 36, WL_KEYBOARD_KEY_STATE_PRESSED, 11);
	send_key(&keyboard, 36, WL_KEYBOARD_KEY_STATE_RELEASED, 12);
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 13);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == client.windows[0].surface);
	CHECK(client.key_events == 2);
	CHECK(client.keys[0] == 125 &&
		client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[1] == 125 &&
		client.key_states[1] == WL_KEYBOARD_KEY_STATE_RELEASED);
	send_key(&keyboard, 45, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	send_key(&keyboard, 45, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 4);
	CHECK(client.keys[2] == 45 &&
		client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[3] == 45 &&
		client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);

	/* CapsLock pairs disappear from client input, including across focus. */
	client.key_events = 0;
	client.seen_locked = 0;
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 30);
	tp_focus(&server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == client.windows[1].surface);
	CHECK(!client.caps_on_enter && !(client.seen_locked & WLR_MODIFIER_CAPS));
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 31);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 32);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 33);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 34);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 35);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 2 && client.keys[0] == KEY_A);
	CHECK(client.key_mods[0] == 0 && !(client.seen_locked & WLR_MODIFIER_CAPS));

	client.key_events = 0;
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 36);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 37);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 38);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 39);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 41);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 0);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_PRESSED, 42);
	send_key(&keyboard, KEY_CAPSLOCK, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 44);
	send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 45);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 6);
	CHECK(client.keys[0] == KEY_LEFTMETA && client.keys[3] == KEY_LEFTMETA);
	CHECK(client.keys[1] == KEY_A && client.keys[2] == KEY_A);
	CHECK(client.key_mods[1] == WLR_MODIFIER_LOGO);
	CHECK(client.keys[4] == KEY_A && client.key_mods[4] == 0);
	CHECK(!(client.seen_locked & WLR_MODIFIER_CAPS));
	tp_focus(&server, split_target);

	/* Dispatch a terminal paste while the physical macro modifiers are
	 * still held. The synthetic key and real releases must stay distinct. */
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 22);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 23);
	CHECK(tp_keyboard_send_key(&server, TP_MOD_CTRL | TP_MOD_SHIFT, XKB_KEY_v));
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 4);
	CHECK(client.keys[2] == KEY_V &&
		client.key_states[2] == WL_KEYBOARD_KEY_STATE_PRESSED);
	CHECK(client.keys[3] == KEY_V &&
		client.key_states[3] == WL_KEYBOARD_KEY_STATE_RELEASED);
	CHECK(client.key_mods[2] == (WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT));
	CHECK(client.key_mods[3] == client.key_mods[2]);
	CHECK(client.depressed == (WLR_MODIFIER_LOGO | WLR_MODIFIER_ALT));
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 24);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 25);
	send_key(&keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_PRESSED, 26);
	send_key(&keyboard, KEY_X, WL_KEYBOARD_KEY_STATE_RELEASED, 27);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 8 && client.depressed == 0);
	CHECK(client.keys[6] == KEY_X && client.key_mods[6] == 0);

	/* Macro-style release bindings keep the whole physical key pair and
	 * send exactly one paste pair, regardless of modifier release order. */
	const char macro_binds[] =
		"tp.bind('Meta+Alt+slash', tp.dsp.send_key('Ctrl+Shift+v'), { release = true })\n"
		"tp.bind('F9', function() tp.spawn('dictation-start') end)\n"
		"tp.bind('F9', function() tp.spawn('dictation-stop') end, { release = true })";
	CHECK(tp_lua_exec_string(server.lua, macro_binds, sizeof(macro_binds) - 1,
							 "macro-binds", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	for (int modifiers_first = 0; modifiers_first < 2; modifiers_first++) {
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 60);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 61);
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 62);
		CHECK(key_consumed(&server, KEY_SLASH));
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.key_events == 2);
		if (modifiers_first) {
			tp_focus(&server, right_tile);
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(client.keyboard_focus == client.windows[1].surface);
			CHECK(!client.slash_on_enter);
		} else {
			send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 63);
		}
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 64);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 65);
		if (modifiers_first)
			send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 66);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		int paste = modifiers_first ? 4 : 2;
		CHECK(client.key_events == 6 && client.depressed == 0);
		CHECK(client.keys[paste] == KEY_V &&
			  client.key_states[paste] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(client.keys[paste + 1] == KEY_V &&
			  client.key_states[paste + 1] == WL_KEYBOARD_KEY_STATE_RELEASED);
		CHECK(client.key_mods[paste] == (WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT));
		CHECK(!key_consumed(&server, KEY_SLASH));
	}
	tp_focus(&server, split_target);

	/* Terminal-aware Meta+v using tp.focused_window(): sends Ctrl+Shift+v
	 * when focused on tam-last and Ctrl+v when focused on chromium. */
	const char clip_binds[] =
		"tp.bind('Meta+v', function()\n"
		"  local w = tp.focused_window()\n"
		"  if w and w.app_id == 'tam-last' then\n"
		"    tp.dsp.send_key('Ctrl+Shift+v')()\n"
		"  else\n"
		"    tp.dsp.send_key('Ctrl+v')()\n"
		"  end\n"
		"end)\n";
	CHECK(tp_lua_exec_string(server.lua, clip_binds, sizeof(clip_binds) - 1,
							 "clip-binds", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	xdg_toplevel_set_app_id(client.windows[0].toplevel, "tam-last");
	xdg_toplevel_set_app_id(client.windows[1].toplevel, "chromium");
	wl_display_flush(client.display);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Focus tam-last -> Meta+v synthesizes Ctrl+Shift+v. */
	tp_focus(&server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 100);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 102);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 103);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events >= 3);
	CHECK(client.keys[1] == KEY_V &&
		  client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  client.key_mods[1] == (WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT));

	/* Focus chromium -> Meta+v synthesizes Ctrl+v. */
	tp_focus(&server, right_tile);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	client.key_events = 0;
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 104);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_PRESSED, 105);
	send_key(&keyboard, KEY_V, WL_KEYBOARD_KEY_STATE_RELEASED, 106);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 107);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events >= 3);
	CHECK(client.keys[1] == KEY_V &&
		  client.key_states[1] == WL_KEYBOARD_KEY_STATE_PRESSED &&
		  client.key_mods[1] == WLR_MODIFIER_CTRL);

	xdg_toplevel_set_app_id(client.windows[0].toplevel, "tam-pane-test");
	xdg_toplevel_set_app_id(client.windows[1].toplevel, "tam-pane-test");
	wl_display_flush(client.display);
	const char restore_meta_v[] = "tp.bind('Meta+v', tp.dsp.toggle_float())\n";
	CHECK(tp_lua_exec_string(server.lua, restore_meta_v,
							 sizeof(restore_meta_v) - 1, "restore-meta-v",
							 100000, 100, &server.settings, &server.settings,
							 NULL, 0));
	tp_focus(&server, split_target);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Both plain slash and slash pressed before the modifiers pass through. */
	for (int late_modifiers = 0; late_modifiers < 2; late_modifiers++) {
		client.key_events = 0;
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_PRESSED, 67);
		if (late_modifiers) {
			send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 68);
			send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 69);
		}
		send_key(&keyboard, KEY_SLASH, WL_KEYBOARD_KEY_STATE_RELEASED, 70);
		if (late_modifiers) {
			send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 71);
			send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 72);
		}
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		int release = late_modifiers ? 3 : 1;
		CHECK(client.key_events == (late_modifiers ? 6u : 2u));
		CHECK(client.keys[0] == KEY_SLASH &&
			  client.key_states[0] == WL_KEYBOARD_KEY_STATE_PRESSED);
		CHECK(client.keys[release] == KEY_SLASH &&
			  client.key_states[release] == WL_KEYBOARD_KEY_STATE_RELEASED);
	}

	tp_lua_set_spawn_fn(server.lua, record_hook_spawn);
	hook_event_count = 0;
	client.key_events = 0;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 73);
	CHECK(hook_event_count == 1 && has_hook_event("dictation-start"));
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 74);
	CHECK(hook_event_count == 2 && has_hook_event("dictation-stop"));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.key_events == 0);

	/* The pointer starts over the headless output. Motion and a button must
	 * be delivered to the surface underneath it. */
	struct tp_client *first = wl_container_of(server.clients.next, first, link);
	double target_x = first->geom.x + 0.25, target_y = first->geom.y + 0.25;
	tp_cursor_warp(server.cursor, &pointer.base, target_x, target_y);
	struct wlr_pointer_motion_event motion = {
		.pointer = &pointer,
		.time_msec = 30,
		.delta_x = 0,
		.delta_y = 0,
		.unaccel_dx = 0,
		.unaccel_dy = 0,
	};
	wl_signal_emit_mutable(&server.cursor->events.motion, &motion);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	motion.time_msec++;
	motion.delta_x = motion.delta_y = 0.25;
	motion.unaccel_dx = motion.unaccel_dy = 0.25;
	wl_signal_emit_mutable(&server.cursor->events.motion, &motion);
	struct wlr_pointer_button_event button = {
		.pointer = &pointer,
		.time_msec = 31,
		.button = BTN_LEFT,
		.state = WL_POINTER_BUTTON_STATE_PRESSED,
	};
	wl_signal_emit_mutable(&server.cursor->events.button, &button);
	button.time_msec++;
	button.state = WL_POINTER_BUTTON_STATE_RELEASED;
	wl_signal_emit_mutable(&server.cursor->events.button, &button);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_enters > 0);
	CHECK(client.pointer_motions > 0);
	CHECK(client.pointer_buttons == 2);

	/* Chromium uses start_drag even for dragging within one window. As a
	 * client, request a data drag using the serial from a held left button. */
	if (!client.data_device_mgr || !client.pointer_focus)
		goto fail;
	struct wl_data_device *device =
		wl_data_device_manager_get_data_device(client.data_device_mgr, client.seat);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 33);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	uint32_t drag_serial = client.pointer_button_serial;
	CHECK(drag_serial != 0);
	wl_data_device_start_drag(device, NULL, client.pointer_focus, NULL, drag_serial);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.seat->drag != NULL && wlr_seat_pointer_has_grab(server.seat));
	emit_motion(&server, &pointer, 1, 1, 34);
	CHECK(server.seat->drag && server.seat->drag->focus != NULL);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 35);
	CHECK(server.seat->drag == NULL && !wlr_seat_pointer_has_grab(server.seat));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	wl_data_device_release(device);
	if (!pump(&client, &server)) goto fail;

	/* Exercise all tag bindings, including shifted digit symbol handling. */
	struct tp_client *a = tp_focused(&server);
	struct tp_client *b;
	wl_list_for_each(b, &server.clients, link) if (b != a) break;
	struct tp_monitor *m = a->mon;
	for (unsigned int n = 1; n <= TP_TAG_COUNT; n++) {
		chord(&keyboard, KEY_1 + n - 1, true, false);
		CHECK(a->tags == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + n - 1, false, false);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		tp_focus(&server, a);
		chord(&keyboard, KEY_1 + n - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n)); /* cannot remove last tag */
		unsigned int other = n == TP_TAG_COUNT ? 1 : n + 1;
		chord(&keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == (tp_tag_mask(n) | tp_tag_mask(other)));
		chord(&keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tags_count(tp_tagview_current(&m->view)) == 2);
		chord(&keyboard, KEY_1 + other - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + n - 1, false, true);
		CHECK(tp_tagview_current(&m->view) == tp_tag_mask(n));
		chord(&keyboard, KEY_1 + other - 1, true, true);
		CHECK(a->tags == tp_tag_mask(n));
	}
	/* The same shared window must not overwrite another tag's memory. */
	tp_client_set_tags(a, tp_tag_mask(1) | tp_tag_mask(2));
	tp_client_set_tags(b, tp_tag_mask(1) | tp_tag_mask(2));
	chord(&keyboard, KEY_1, false, false);
	tp_focus(&server, a);
	chord(&keyboard, KEY_2, false, false);
	tp_focus(&server, b);
	chord(&keyboard, KEY_1, false, false);
	CHECK(tp_focused(&server) == a);
	chord(&keyboard, KEY_TAB, false, false);
	CHECK(tp_focused(&server) == b);
	chord(&keyboard, KEY_1, false, true);
	tp_focus(&server, a); /* combined slot */
	chord(&keyboard, KEY_2, false, false);
	tp_focus(&server, b);
	chord(&keyboard, KEY_1, false, true);
	CHECK(tp_focused(&server) == a);
	tp_client_set_tags(a, tp_tag_mask(9));
	tp_server_dispatch(&server, 0);
	CHECK(tp_focused(&server) == b);
	CHECK(m->focus[1] != a && m->focus[2] != a && m->focus[0] != a);
	CHECK(!tp_client_scene_is_enabled(a));
	chord(&keyboard, KEY_8, false, false);
	CHECK(tp_focused(&server) == NULL);
	chord(&keyboard, KEY_1, false, false);
	CHECK(tp_focused(&server) == b);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.keyboard_focus == (b == first ? client.windows[1].surface
		: client.windows[0].surface));

	/* The close binding must send xdg_toplevel.close to the focused client. */
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_PRESSED, 40);
	send_key(&keyboard, 17, WL_KEYBOARD_KEY_STATE_PRESSED, 41);
	send_key(&keyboard, 17, WL_KEYBOARD_KEY_STATE_RELEASED, 42);
	send_key(&keyboard, 125, WL_KEYBOARD_KEY_STATE_RELEASED, 43);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	struct test_window *focused = client.keyboard_focus == client.windows[0].surface
		? &client.windows[0]
		: client.keyboard_focus == client.windows[1].surface
			? &client.windows[1]
			: NULL;
	CHECK(focused && focused->closed);
	if (focused) destroy_window(focused);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 1);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m->focus[i] != b);
	CHECK(tp_focused(&server) == NULL);
	chord(&keyboard, KEY_9, false, false);
	CHECK(tp_focused(&server) == a);

	/* 0.0.4: tiling resize, directional swap/move, floating move/resize, and
	 * grab cleanup on unmap. Put 3 windows on tag 1 as [c0 | [c1 / c2]]. */
	chord(&keyboard, KEY_1, true, false);
	chord(&keyboard, KEY_1, false, false);
	tp_cursor_warp(server.cursor, &pointer.base, 1270.0, 710.0);
	struct test_window *slot1 = client.windows[0].surface
		? &client.windows[1] : &client.windows[0];
	configure_window(&client, slot1, "tile-two");
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	struct tp_client *c1 = tp_focused(&server);
	configure_window(&client, &client.windows[2], "tile-three");
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	struct tp_client *c2 = tp_focused(&server);
	struct tp_client *c0 = a;
	CHECK(c0 != c1 && c1 != c2 && c0 != c2);
	CHECK(c0->geom.x < c1->geom.x && c1->geom.y < c2->geom.y);

	/* Keyboard split resize: Meta+Alt+Right grows c0; Meta+Alt+Down grows c1. */
	int32_t w0_before = c0->geom.w;
	tp_focus(&server, c0);
	chord_mod(&keyboard, KEY_RIGHT, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w > w0_before);
	chord_mod(&keyboard, KEY_LEFT, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w == w0_before);

	int32_t h1_before = c1->geom.h;
	tp_focus(&server, c1);
	chord_mod(&keyboard, KEY_DOWN, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.h > h1_before);
	chord_mod(&keyboard, KEY_UP, false, false, true);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.h == h1_before);

	/* Directional swap: Meta+Shift+Down swaps c1 and c2. */
	struct tp_rect g1 = c1->geom, g2 = c2->geom;
	tp_focus(&server, c1);
	chord_mod(&keyboard, KEY_DOWN, true, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == g2.y && c2->geom.y == g1.y);
	CHECK(tp_focused(&server) == c1);
	chord_mod(&keyboard, KEY_UP, true, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == g1.y && c2->geom.y == g2.y);

	/* Directional move: Meta+Ctrl+Right moves c0 into c1's slot -> [[c0|c1]/c2]. */
	tp_focus(&server, c0);
	chord_mod(&keyboard, KEY_RIGHT, false, true, false);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.y == c1->geom.y && c0->geom.x < c1->geom.x);
	CHECK(c2->geom.y > c0->geom.y && c2->geom.w > c0->geom.w);

	/* Tiled pointer resize: Meta+Right-drag on c0 widens c0. */
	w0_before = c0->geom.w;
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 100);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 101);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 102);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
	emit_motion(&server, &pointer, 80.0, 0.0, 103);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.w > w0_before);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 104);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 105);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* W52 tiled drop: Meta+Left-drag c0 and release it on itself, which
	 * changes nothing, then over the right part of c2, which splits c2's
	 * tile and leaves c1 alone across the top. */
	struct tp_rect d0 = c0->geom, d1 = c1->geom, d2 = c2->geom;
	tp_cursor_warp(server.cursor, &pointer.base, d0.x + 1.0, d0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 106);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 107);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 108);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.tiled &&
		server.grab.client == c0);
	emit_motion(&server, &pointer, 5.0, 5.0, 109);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 110);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == d0.x && c0->geom.w == d0.w && c1->geom.x == d1.x &&
		c2->geom.y == d2.y && c2->geom.w == d2.w);

	tp_cursor_warp(server.cursor, &pointer.base, d0.x + 1.0, d0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 111);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 111);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c0);
	tp_cursor_warp(server.cursor, &pointer.base,
		d2.x + d2.w * 0.75, d2.y + d2.h / 2.0);
	emit_motion(&server, &pointer, 0, 0, 112);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 113);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 114);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == d1.y && c1->geom.x == d0.x);
	CHECK(c1->geom.w > d1.w);
	CHECK(c0->geom.y == d2.y && c2->geom.y == d2.y);
	CHECK(c2->geom.x == d2.x && c0->geom.x > c2->geom.x);
	CHECK(c0->geom.w < d2.w && c2->geom.w < d2.w);
	CHECK(tp_focused(&server) == c0);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Drop c0 back on c1's left part: [[c0|c1]/c2] again, evenly split. */
	struct tp_rect e1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 115);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 116);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 117);
	tp_cursor_warp(server.cursor, &pointer.base,
		e1.x + e1.w * 0.25, e1.y + e1.h / 2.0);
	emit_motion(&server, &pointer, 0, 0, 118);
	CHECK(server.grab.drop_preview != NULL);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 119);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 120);
	CHECK(server.grab.drop_preview == NULL);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.y == d0.y && c1->geom.y == d0.y && c0->geom.x == d0.x);
	CHECK(c1->geom.x > c0->geom.x && c2->geom.y == d2.y && c2->geom.w == d2.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Sibling three-zone drop + live preview: c0 and c1 are side-by-side
	 * siblings on the top half. Drag c0 onto c1's top third -> stacked
	 * [c0 / c1], middle third -> swapped [c1 / c0], left third -> [c0 | c1]. */
	struct tp_rect s0 = c0->geom, s1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base, s0.x + 1.0, s0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 121);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 122);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 123);
	tp_cursor_warp(server.cursor, &pointer.base,
		s1.x + s1.w / 2.0, s1.y + s1.h * 0.15);
	emit_motion(&server, &pointer, 0, 0, 124);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == s0.x &&
		server.grab.drop_preview_box.y == s0.y &&
		server.grab.drop_preview_box.w > s0.w &&
		server.grab.drop_preview_box.h < s0.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 125);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 126);
	CHECK(server.grab.drop_preview == NULL);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == s0.x && c1->geom.x == s0.x);
	CHECK(c0->geom.y == s0.y && c1->geom.y > c0->geom.y);
	CHECK(c0->geom.w == c1->geom.w && c0->geom.w > s0.w);

	/* Stacked: drag c0 onto c1's middle third -> swap [c1 / c0]. */
	struct tp_rect st0 = c0->geom, st1 = c1->geom;
	tp_cursor_warp(server.cursor, &pointer.base, st0.x + 1.0, st0.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 127);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 128);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 129);
	tp_cursor_warp(server.cursor, &pointer.base,
		st1.x + st1.w * 0.5, st1.y + st1.h * 0.5);
	emit_motion(&server, &pointer, 0, 0, 130);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == st1.x &&
		server.grab.drop_preview_box.y == st1.y &&
		server.grab.drop_preview_box.w == st1.w &&
		server.grab.drop_preview_box.h == st1.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 131);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 132);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.y == st0.y && c0->geom.y == st1.y);

	/* Stacked: drag c0 onto c1's left third -> back to [c0 | c1]. */
	tp_cursor_warp(server.cursor, &pointer.base,
		c0->geom.x + 1.0, c0->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 133);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 134);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 135);
	tp_cursor_warp(server.cursor, &pointer.base,
		c1->geom.x + c1->geom.w * 0.15, c1->geom.y + c1->geom.h * 0.5);
	emit_motion(&server, &pointer, 0, 0, 136);
	CHECK(server.grab.drop_preview != NULL);
	CHECK(server.grab.drop_preview_box.x == s0.x &&
		server.grab.drop_preview_box.y == s0.y &&
		server.grab.drop_preview_box.w == s0.w &&
		server.grab.drop_preview_box.h == s0.h);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 137);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 138);
	tp_server_dispatch(&server, 0);
	CHECK(c0->geom.x == s0.x && c0->geom.y == s0.y && c0->geom.w == s0.w);
	CHECK(c1->geom.x == s1.x && c1->geom.y == s1.y && c1->geom.w == s1.w);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Floating toggle, keyboard resize, pointer move, and pointer resize. */
	tp_focus(&server, c2);
	chord(&keyboard, KEY_V, false, false);
	CHECK(c2->floating);
	CHECK(c2->float_geom.w >= TP_FLOAT_MIN_W && c2->float_geom.h >= TP_FLOAT_MIN_H);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* Keyboard resize on floating window. */
	int32_t fw = c2->float_geom.w, fh = c2->float_geom.h;
	chord_mod(&keyboard, KEY_RIGHT, false, false, true);
	chord_mod(&keyboard, KEY_DOWN, false, false, true);
	CHECK(c2->float_geom.w == fw + server.settings.resize_step);
	CHECK(c2->float_geom.h == fh + server.settings.resize_step);

	/* Pointer move on floating window (Meta + BTN_LEFT). */
	unsigned int buttons_before = client.pointer_buttons;
	int32_t fx = c2->float_geom.x, fy = c2->float_geom.y;
	tp_cursor_warp(server.cursor, &pointer.base, fx + 1.0, fy + 1.0);
	emit_motion(&server, &pointer, 0, 0, 110);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 111);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 112);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c2);
	emit_motion(&server, &pointer, 50.0, 30.0, 113);
	CHECK(c2->float_geom.x == fx + 50 && c2->float_geom.y == fy + 30);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 114);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 115);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_buttons == buttons_before); /* grab swallowed buttons */

	/* Pointer resize on floating window (Meta + BTN_RIGHT from top-left
	 * quadrant clamps at TP_FLOAT_MIN_W/H while anchoring bottom-right). */
	int32_t right_edge = c2->float_geom.x + c2->float_geom.w;
	int32_t bottom_edge = c2->float_geom.y + c2->float_geom.h;
	tp_cursor_warp(server.cursor, &pointer.base,
		c2->float_geom.x + 1.0, c2->float_geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 120);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 121);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 122);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && !server.grab.tiled);
	emit_motion(&server, &pointer, 2000.0, 2000.0, 123);
	CHECK(c2->float_geom.w == TP_FLOAT_MIN_W && c2->float_geom.h == TP_FLOAT_MIN_H);
	CHECK(c2->float_geom.x + c2->float_geom.w == right_edge);
	CHECK(c2->float_geom.y + c2->float_geom.h == bottom_edge);

	/* Unmapping a grabbed window mid-drag cancels the grab cleanly. */
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	CHECK(server.grab.mode == TP_GRAB_NONE);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 124);

	/* A tiled drag survives another window leaving the tree. Open a window,
	 * Meta+Right-drag the window it split, then close the new window
	 * mid-drag: the split the drag was holding is freed, so the next motion
	 * must not touch it, and the drag carries on against the tree that is
	 * left. */
	configure_window(&client, &client.windows[2], "tile-extra");
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	struct tp_client *cx = tp_focused(&server);
	CHECK(cx && cx != c0 && cx != c1 && !cx->floating && cx->mon);
	if (!cx || !cx->mon) goto fail;
	struct tp_dwindle_node *xn =
		tp_dwindle_find(&tp_monitor_layout(cx->mon)->dwindle, cx);
	CHECK(xn && xn->parent);
	if (!xn || !xn->parent) goto fail;
	struct tp_dwindle_node *sib = xn->parent->child[xn->parent->child[0] == xn];
	CHECK(sib->item == c0 || sib->item == c1);
	struct tp_client *cs = sib->item;
	tp_focus(&server, cs);
	tp_cursor_warp(server.cursor, &pointer.base,
		cs->geom.x + 1.0, cs->geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 140);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 141);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED, 142);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled &&
		server.grab.client == cs);
	CHECK(server.grab.drag.u.dwindle.h_node == xn->parent ||
		server.grab.drag.u.dwindle.v_node == xn->parent);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	w0_before = c0->geom.w;
	emit_motion(&server, &pointer, 60.0, 0.0, 143);
	emit_motion(&server, &pointer, 60.0, 0.0, 144);
	tp_server_dispatch(&server, 0);
	CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
	CHECK(c0->geom.w != w0_before);
	emit_button(&server, &pointer, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED, 145);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 146);
	CHECK(server.grab.mode == TP_GRAB_NONE);

	/* A new window splits the focused window, not the last leaf (R1
	 * finding 12). In [c0 | c1], focus c0 and open a window: its sibling
	 * must be c0. Before 0.1.11 it split c1. */
	tp_focus(&server, c0);
	CHECK(tp_focused(&server) == c0);
	configure_window(&client, &client.windows[2], "split-focused");
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	struct tp_client *cn = tp_focused(&server);
	CHECK(cn && cn != c0 && cn != c1 && !cn->floating && cn->mon);
	if (!cn || !cn->mon) goto fail;
	struct tp_dwindle_node *nn =
		tp_dwindle_find(&tp_monitor_layout(cn->mon)->dwindle, cn);
	CHECK(nn && nn->parent);
	if (!nn || !nn->parent) goto fail;
	CHECK(nn->parent->child[nn->parent->child[0] == nn]->item == c0);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);

	/* Fullscreen across map and remap (R1 finding 4). A window that asks
	 * for fullscreen before its first commit maps fullscreen. Unmapped
	 * (null buffer) and mapped again without the request, it is tiled,
	 * not left marked fullscreen. Before 0.1.12 it mapped tiled, and the
	 * remapped window kept the stale fullscreen flag. */
	configure_window_full(&client, &client.windows[2], "tam-pane-test",
		"starts-fullscreen", true);
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	struct tp_client *cf = tp_focused(&server);
	CHECK(cf && cf != c0 && cf != c1 && cf->mon);
	if (!cf || !cf->mon) goto fail;
	CHECK(cf->fullscreen);
	CHECK(tp_client_on_layer(cf, TP_LAYER_FULLSCREEN));
	CHECK(cf->geom.x == cf->mon->area.x && cf->geom.y == cf->mon->area.y &&
		cf->geom.w == cf->mon->area.w && cf->geom.h == cf->mon->area.h);
	CHECK(!tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf));

	/* Ask again while mapped (a no-op once the first half works), so the
	 * remap below starts from a fullscreen window either way. */
	xdg_toplevel_set_fullscreen(client.windows[2].toplevel, NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(cf->fullscreen);

	wl_surface_attach(client.windows[2].surface, NULL, 0, 0);
	wl_surface_commit(client.windows[2].surface);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);
	CHECK(!cf->fullscreen);
	client.windows[2].configured = false;
	xdg_toplevel_unset_fullscreen(client.windows[2].toplevel);
	wl_surface_commit(client.windows[2].surface);
	for (unsigned int i = 0; i < 1000 && wl_list_length(&server.clients) < 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 3);
	CHECK(cf->mapped && !cf->fullscreen && !cf->floating);
	CHECK(tp_client_on_layer(cf, TP_LAYER_TILE));
	CHECK(tp_dwindle_find(&tp_monitor_layout(cf->mon)->dwindle, cf) != NULL);
	destroy_window(&client.windows[2]);
	for (unsigned int i = 0; i < 100 && wl_list_length(&server.clients) == 3; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.clients) == 2);

	/* A menu near the screen edge stays on the monitor (R1 finding 5). On
	 * the right-hand window c1, open a popup that the positioner would put
	 * past the monitor's right edge, with slide and flip allowed as GTK
	 * and Qt do. Before 0.1.13 the compositor never unconstrained it. */
	struct test_window *w1 = NULL;
	for (unsigned int i = 0; i < 3; i++) {
		struct test_window *w = &client.windows[i];
		if (w->surface && wl_proxy_get_id((struct wl_proxy *)w->surface) ==
				wl_resource_get_id(c1->toplevel->base->surface->resource))
			w1 = w;
	}
	CHECK(w1 != NULL && c1->mon && c1->geom.x > c0->geom.x);
	if (!w1 || !c1->mon) goto fail;
	struct tp_rect u1 = c1->mon->usable;
	/* The popup's surface-local origin in layout coordinates. */
	int32_t ox = c1->geom.x - c1->toplevel->base->geometry.x;
	int32_t oy = c1->geom.y - c1->toplevel->base->geometry.y;
	int32_t pw = u1.x + u1.w - ox + 100;
	CHECK(pw < u1.w);
	struct test_popup edge = { .client = &client };
	struct xdg_positioner *epos = xdg_wm_base_create_positioner(client.wm_base);
	xdg_positioner_set_size(epos, pw, 60);
	xdg_positioner_set_anchor_rect(epos, 0, 0, 1, 1);
	xdg_positioner_set_anchor(epos, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
	xdg_positioner_set_gravity(epos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(epos,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	edge.surface = wl_compositor_create_surface(client.compositor);
	edge.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, edge.surface);
	xdg_surface_add_listener(edge.xdg_surface, &popup_surface_listener, &edge);
	edge.popup = xdg_surface_get_popup(edge.xdg_surface, w1->xdg_surface, epos);
	xdg_popup_add_listener(edge.popup, &popup_listener, &edge);
	xdg_positioner_destroy(epos);
	wl_surface_commit(edge.surface);
	for (unsigned int i = 0; i < 200 && !edge.configured; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.configured);
	CHECK(edge.w == pw && edge.h == 60);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	CHECK(oy + edge.y >= u1.y && oy + edge.y + edge.h <= u1.y + u1.h);

	/* A popup moved after it is mapped stays on the monitor too (B7).
	 * GTK 4 repositions popovers once it knows their size. Shrink the
	 * popup to one that fits, then reposition it to the too-wide one.
	 * Before 0.1.15 the reposition was configured unconstrained. */
	epos = xdg_wm_base_create_positioner(client.wm_base);
	xdg_positioner_set_size(epos, 40, 60);
	xdg_positioner_set_anchor_rect(epos, 0, 0, 1, 1);
	xdg_positioner_set_anchor(epos, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
	xdg_positioner_set_gravity(epos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_popup_reposition(edge.popup, epos, 1);
	xdg_positioner_destroy(epos);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 1; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.repositioned == 1 && edge.w == 40);
	epos = xdg_wm_base_create_positioner(client.wm_base);
	xdg_positioner_set_size(epos, pw, 60);
	xdg_positioner_set_anchor_rect(epos, 0, 0, 1, 1);
	xdg_positioner_set_anchor(epos, XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT);
	xdg_positioner_set_gravity(epos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(epos,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y |
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	xdg_popup_reposition(edge.popup, epos, 2);
	xdg_positioner_destroy(epos);
	for (unsigned int i = 0; i < 200 && edge.repositioned != 2; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(edge.repositioned == 2 && edge.w == pw);
	CHECK(ox + edge.x >= u1.x && ox + edge.x + edge.w <= u1.x + u1.w);
	xdg_popup_destroy(edge.popup);
	xdg_surface_destroy(edge.xdg_surface);
	wl_surface_destroy(edge.surface);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.0.5: layer-shell exclusive zone, popups, keyboard focus ---- */
	struct tp_monitor *m1 = server.selmon;
	CHECK(m1 != NULL);
	struct tp_rect area1 = m1->area;

	struct test_layer bar;
	create_layer(&client, &bar, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
		0, 32, 32, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	for (unsigned int i = 0; i < 200 && !bar.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(bar.configured);
	CHECK(bar.width == (uint32_t)area1.w && bar.height == 32);
	CHECK(m1->usable.y == area1.y + 32);
	CHECK(m1->usable.h == area1.h - 32);
	CHECK(c0->geom.y >= m1->usable.y);
	CHECK(c1->geom.y >= m1->usable.y);

	/* Clicking a NONE-interactivity bar delivers pointer button without
	 * stealing keyboard focus from the active toplevel. */
	tp_focus(&server, c0);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	buttons_before = client.pointer_buttons;
	tp_cursor_warp(server.cursor, &pointer.base, area1.x + 1.0, area1.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 130);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 131);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 132);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.pointer_buttons > buttons_before);
	CHECK(tp_focused(&server) == c0);
	CHECK(server.focused_layer == NULL);

	/* Layer popup attaches to TP_LAYER_OVERLAY, configures, and receives clicks. */
	struct test_popup pop = { .client = &client };
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(client.wm_base);
	xdg_positioner_set_size(pos, 100, 80);
	xdg_positioner_set_anchor_rect(pos, 0, 0, 20, 32);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	pop.surface = wl_compositor_create_surface(client.compositor);
	pop.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, pop.surface);
	xdg_surface_add_listener(pop.xdg_surface, &popup_surface_listener, &pop);
	pop.popup = xdg_surface_get_popup(pop.xdg_surface, NULL, pos);
	xdg_popup_add_listener(pop.popup, &popup_listener, &pop);
	zwlr_layer_surface_v1_get_popup(bar.layer_surface, pop.popup);
	xdg_positioner_destroy(pos);
	wl_surface_commit(pop.surface);
	for (unsigned int i = 0; i < 200 && !pop.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(pop.configured);
	xdg_popup_destroy(pop.popup);
	xdg_surface_destroy(pop.xdg_surface);
	wl_surface_destroy(pop.surface);

	/* Destroying the bar restores m1->usable and expands tiled windows. */
	destroy_layer(&bar);
	for (unsigned int i = 0; i < 50 && m1->usable.y != area1.y; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(m1->usable.y == area1.y && m1->usable.h == area1.h);
	CHECK(c0->geom.y < area1.y + 32);

	/* Ordinary TOP EXCLUSIVE layer surface grabs keyboard focus on map,
	 * restores on destroy. */
	struct test_layer launcher;
	create_layer(&client, &launcher, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		200, 100, 0, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !launcher.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer != NULL);
	CHECK(client.keyboard_focus == launcher.surface);
	CHECK(tp_focused(&server) == NULL);
	destroy_layer(&launcher);
	for (unsigned int i = 0; i < 50 && server.focused_layer != NULL; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer == NULL);
	CHECK(tp_focused(&server) == c0);

	/* Exclusive OVERLAY keyboard focus is allowed for direct same-UID,
	 * non-sandboxed clients (matching TOP + EXCLUSIVE and zwlr_layer_shell_v1). */
	CHECK(tp_security_allow_exclusive_overlay(&server,
		wl_resource_get_client(c0->toplevel->resource)));
	struct test_layer overlay_excl;
	create_layer(&client, &overlay_excl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		200, 100, 0, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	for (unsigned int i = 0; i < 200 && !overlay_excl.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer != NULL);
	CHECK(client.keyboard_focus == overlay_excl.surface);
	CHECK(tp_focused(&server) == NULL);
	destroy_layer(&overlay_excl);
	for (unsigned int i = 0; i < 50 && server.focused_layer != NULL; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer == NULL);
	CHECK(tp_focused(&server) == c0);

	/* ON_DEMAND layer surface takes focus only when clicked, yields on window click. */
	struct test_layer ondemand;
	create_layer(&client, &ondemand, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		200, 100, 0, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
	for (unsigned int i = 0; i < 200 && !ondemand.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer == NULL);
	CHECK(tp_focused(&server) == c0);
	tp_cursor_warp(server.cursor, &pointer.base, area1.x + 1.0, area1.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 140);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 141);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 142);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.focused_layer != NULL);
	CHECK(client.keyboard_focus == ondemand.surface);
	destroy_layer(&ondemand);
	for (unsigned int i = 0; i < 50 && server.focused_layer != NULL; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == c0);

	/* ---- 0.0.5: multi-monitor focus, window move, hot-plug recovery ---- */
	struct wlr_backend *headless = m1->output->backend;
	struct wlr_output *o2 = tp_headless_add_output(headless, 800, 600);
	CHECK(o2 != NULL);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(wl_list_length(&server.monitors) == 2);
	struct tp_monitor *m2 = o2->data;
	CHECK(m2 != NULL && m2 != m1);
	/* Raw-tag, per-output scenarios below exercise Omarchy Mode. */
	CHECK(tp_desktop_cycle(&server));
	CHECK(tp_desktop_cycle(&server));
	CHECK(tp_desktop_select(m2, 2, false));
	CHECK(tp_monitor_in_dir(&server, m1, TP_DIR_RIGHT) == m2);
	CHECK(tp_monitor_in_dir(&server, m2, TP_DIR_LEFT) == m1);

	/* Meta+Period / Meta+Comma switch selected monitor. */
	CHECK(server.selmon == m1);
	chord(&keyboard, KEY_DOT, false, false);
	CHECK(server.selmon == m2);
	chord(&keyboard, KEY_COMMA, false, false);
	CHECK(server.selmon == m1);

	/* Meta+Shift+Period moves focused window c1 from m1 to m2. */
	tp_focus(&server, c1);
	chord(&keyboard, KEY_DOT, true, false);
	tp_server_dispatch(&server, 0);
	CHECK(c1->mon == m2 && c0->mon == m1);
	CHECK(c1->geom.x >= m2->usable.x);
	chord(&keyboard, KEY_DOT, false, false);
	CHECK(server.selmon == m2 && tp_focused(&server) == c1);

	/* A stationary pointer does not undo keyboard focus, but motion does. */
	server.settings.focus_follows_mouse = true;
	tp_cursor_warp(server.cursor, &pointer.base, c0->geom.x + 1.0,
					c0->geom.y + 1.0);
	tp_pointer_refocus_now(&server);
	CHECK(tp_focused(&server) == c1);
	emit_motion(&server, &pointer, 0, 0, 155);
	CHECK(tp_focused(&server) == c0 && server.selmon == m1);
	server.settings.focus_follows_mouse = false;

	/* Tiled movement is committed only on drop and preserves tiling. */
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 156);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 157);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.tiled);
	CHECK(server.grab.move_outline != NULL);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 158);
	CHECK(c0->mon == m1);
	tp_pointer_cancel_grab(&server, c0);
	CHECK(server.grab.mode == TP_GRAB_NONE && c0->mon == m1);
	tp_cursor_warp(server.cursor, &pointer.base, c0->geom.x + 1.0,
					c0->geom.y + 1.0);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 159);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 160);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 161);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 162);
	CHECK(c0->mon == m2 && !c0->floating && tp_focused(&server) == c0);
	CHECK(c0->tags == tp_tagview_current(&m2->view));
	tp_client_set_monitor(c0, m1, true);
	tp_arrange_flush(&server);

	/* Dragging a floating window onto another monitor moves it there in
	 * full: monitor, tags, focus slots and layout trees (R1 findings 6 and
	 * 13). Then Meta+Shift+Comma brings it back and it tiles again. */
	tp_focus(&server, c0);
	chord(&keyboard, KEY_V, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(c0->floating && c0->mon == m1);
	/* The test clients draw a 2x2 buffer: point inside it. */
	tp_cursor_warp(server.cursor, &pointer.base, c0->float_geom.x + 1.0,
		c0->float_geom.y + 1.0);
	emit_motion(&server, &pointer, 0, 0, 160);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 161);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 162);
	CHECK(server.grab.mode == TP_GRAB_MOVE && server.grab.client == c0);
	emit_motion(&server, &pointer, m2->area.x + 40.0 - server.cursor->x, 0, 163);
	CHECK(c0->mon == m2);
	CHECK(c0->tags == tp_tagview_current(&m2->view));
	CHECK(c0->home_output == NULL);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		CHECK(m1->focus[i] != c0);
		CHECK(!tp_dwindle_find(&m1->layouts[i].dwindle, c0));
	}
	CHECK(m2->focus[tp_tags_slot(tp_tagview_current(&m2->view))] == c0);
	emit_button(&server, &pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 164);
	send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 165);
	CHECK(server.grab.mode == TP_GRAB_NONE && c0->mon == m2);
	CHECK(tp_focused(&server) == c0);
	chord(&keyboard, KEY_COMMA, true, false);
	CHECK(c0->mon == m1 && c0->floating);
	CHECK(c0->float_geom.x >= m1->usable.x &&
		c0->float_geom.x + c0->float_geom.w <= m1->usable.x + m1->usable.w);
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++)
		CHECK(m2->focus[i] != c0);
	tp_focus(&server, c0);
	chord(&keyboard, KEY_V, false, false);
	tp_server_dispatch(&server, 0);
	CHECK(!c0->floating && c0->mon == m1);
	CHECK(tp_dwindle_find(&tp_monitor_layout(m1)->dwindle, c0) != NULL);
	tp_monitor_focus(&server, m2);
	tp_focus(&server, c1);
	CHECK(server.selmon == m2 && tp_focused(&server) == c1);

	/* B9: Meta+V on a window that mapped tiled floats it at half its own
	 * monitor, centred. A later float returns to its last floating place,
	 * and that place follows the window to another monitor. Before 0.1.17
	 * it floated at its first size at the layout's (0, 0), which is on
	 * m1, and a tiled window's floating place stayed behind on a move. */
	{
		struct wl_buffer *big = create_sized_buffer(&client, 200, 150);
		CHECK(big != NULL);
		if (!big) goto fail;
		int before = wl_list_length(&server.clients);
		configure_window(&client, &client.windows[2], "float-later");
		client.windows[2].buffer = big;
		for (unsigned int i = 0;
				i < 1000 && wl_list_length(&server.clients) == before; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *cb = tp_focused(&server);
		CHECK(cb && cb != c0 && cb != c1);
		if (!cb || cb == c0 || cb == c1) goto fail;
		CHECK(cb->mon == m2 && !cb->floating);
		CHECK(cb->toplevel->base->geometry.width == 200);

		chord(&keyboard, KEY_V, false, false);
		tp_server_dispatch(&server, 0);
		struct tp_rect u2 = m2->usable;
		int32_t hw = u2.w / 2, hh = u2.h / 2;
		CHECK(cb->floating && cb->mon == m2);
		CHECK(cb->float_geom.w == hw && cb->float_geom.h == hh);
		CHECK(cb->float_geom.x == u2.x + (u2.w - hw) / 2 &&
			cb->float_geom.y == u2.y + (u2.h - hh) / 2);
		CHECK(cb->geom.x == cb->float_geom.x && cb->geom.y == cb->float_geom.y);

		/* As if Fred had moved it: tile it, float it, it comes back. */
		cb->float_geom.x += 30;
		struct tp_rect placed = cb->float_geom;
		chord(&keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		chord(&keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.x == placed.x &&
			cb->float_geom.y == placed.y && cb->float_geom.w == placed.w &&
			cb->float_geom.h == placed.h);

		/* Tile it, send it to m1 while tiled, float it: it floats on m1. */
		chord(&keyboard, KEY_V, false, false);
		chord(&keyboard, KEY_COMMA, true, false);
		CHECK(cb->mon == m1 && !cb->floating);
		tp_focus(&server, cb);
		chord(&keyboard, KEY_V, false, false);
		struct tp_rect u1m = m1->usable;
		CHECK(cb->floating && cb->mon == m1);
		CHECK(cb->float_geom.x >= u1m.x && cb->float_geom.y >= u1m.y &&
			cb->float_geom.x + cb->float_geom.w <= u1m.x + u1m.w &&
			cb->float_geom.y + cb->float_geom.h <= u1m.y + u1m.h);

		/* A floating place off its monitor (as for a window that mapped
		 * with no monitor) is treated as a first float. */
		chord(&keyboard, KEY_V, false, false);
		CHECK(!cb->floating);
		cb->float_geom = (struct tp_rect){-5000, -5000, 200, 150};
		chord(&keyboard, KEY_V, false, false);
		CHECK(cb->floating && cb->float_geom.w == u1m.w / 2 &&
			cb->float_geom.h == u1m.h / 2 &&
			cb->float_geom.x == u1m.x + (u1m.w - u1m.w / 2) / 2 &&
			cb->float_geom.y == u1m.y + (u1m.h - u1m.h / 2) / 2);

		destroy_window(&client.windows[2]);
		for (unsigned int i = 0;
				i < 100 && wl_list_length(&server.clients) > before; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(wl_list_length(&server.clients) == before);
		wl_buffer_destroy(big);
		tp_monitor_focus(&server, m2);
		tp_focus(&server, c1);
		CHECK(server.selmon == m2 && tp_focused(&server) == c1);
	}

	/* Layer surface on m2 is cleanly closed when m2 is unplugged; c1 moves
	 * to m1 keeping its tags and remembering m2's output name. */
	struct test_layer bar2;
	create_layer(&client, &bar2, ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
		0, 24, 24, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	for (unsigned int i = 0; i < 200 && !bar2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(m2->usable.y == m2->area.y + 24);

	/* A monitor that is removed and returns, as when a suspend drops and
	 * re-adds a display, comes back on the tags it showed, with its tiled
	 * layout and its windows' floating places. */
	tp_tagview_show(&m2->view, tp_tag_mask(3));
	tp_tagview_show(&m2->view, c1->tags);
	struct tp_tagview saved_view = m2->view;
	c1->float_geom = (struct tp_rect){m2->area.x + 100, m2->area.y + 80,
		300, 200};
	tp_arrange(m2);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_layout_contains(tp_monitor_layout(m2), c1));

	tp_tags_t saved_tags = c1->tags;
	char saved_name[64];
	snprintf(saved_name, sizeof(saved_name), "%s", o2->name);
	wlr_output_destroy(o2);
	for (unsigned int i = 0; i < 50 && !bar2.closed; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(bar2.closed);
	destroy_layer(&bar2);
	CHECK(wl_list_length(&server.monitors) == 1);
	CHECK(c1->mon == m1);
	CHECK(c1->tags == saved_tags);
	CHECK(c1->home_output != NULL && strcmp(c1->home_output, saved_name) == 0);
	struct tp_parked_monitor *parked =
		tp_monitor_parked_find(&server, saved_name);
	unsigned int saved_slot = tp_tags_slot(tp_tagview_current(&saved_view));
	const void *saved_root = NULL;
	CHECK(parked != NULL);
	if (parked) {
		saved_root = parked->layouts[saved_slot].dwindle.root;
		CHECK(saved_root != NULL);
		CHECK(tp_tagview_current(&parked->view) ==
			tp_tagview_current(&saved_view));
		CHECK(tp_layout_contains(
			&parked->layouts[tp_tags_slot(tp_tagview_current(&saved_view))],
			c1));
	}

	/* When a monitor with the remembered name returns, c1 moves back.
	 * Headless outputs never reuse a name, so rename what was kept. */
	free(c1->home_output);
	c1->home_output = strdup("HEADLESS-3");
	if (parked) {
		free(parked->name);
		parked->name = strdup("HEADLESS-3");
	}
	struct wlr_output *o3 = tp_headless_add_output(headless, 800, 600);
	CHECK(o3 != NULL && strcmp(o3->name, "HEADLESS-3") == 0);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(c1->mon == o3->data);
	CHECK(c1->home_output == NULL);
	CHECK(c1->tags == saved_tags);
	struct tp_monitor *m3 = o3->data;
	CHECK(tp_tagview_current(&m3->view) == tp_tagview_current(&saved_view));
	CHECK(m3->view.slot[m3->view.cur ^ 1u] == tp_tag_mask(3));
	CHECK(tp_layout_contains(tp_monitor_layout(m3), c1));
	/* The same tiled layout tree, not a fresh one built around c1. */
	CHECK((const void *)m3->layouts[saved_slot].dwindle.root == saved_root);
	CHECK(c1->float_geom.x == m3->area.x + 100 &&
		c1->float_geom.y == m3->area.y + 80 && c1->float_geom.w == 300 &&
		c1->float_geom.h == 200);
	CHECK(tp_monitor_parked_find(&server, "HEADLESS-3") == NULL);

	/* 0.2.14: monitor mode commits a mode, and refuses an output that is
	 * off, where a commit would retrain nothing. */
	{
		char why[128] = {0};
		CHECK(tp_monitor_set_mode(&server, o3->name, 1024, 768, 50000, why,
			sizeof(why)));
		CHECK(o3->width == 1024 && o3->height == 768 && o3->refresh == 50000);
		CHECK(m3->area.w == 1024 && m3->area.h == 768);
		CHECK(!tp_monitor_set_mode(&server, "NO-SUCH-OUTPUT", 800, 600, 0, why,
			sizeof(why)));
		CHECK(strcmp(why, "unknown monitor") == 0);
		CHECK(tp_output_power_set(&server, o3, false));
		CHECK(!tp_monitor_set_mode(&server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(strstr(why, "off") != NULL);
		CHECK(o3->width == 1024);
		CHECK(tp_output_power_set(&server, o3, true));
		CHECK(tp_monitor_set_mode(&server, o3->name, 800, 600, 60000, why,
			sizeof(why)));
		CHECK(o3->width == 800 && o3->height == 600 && o3->refresh == 60000);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/*
	 * Lua 0.1.0 + 0.1.1 integration: load a real init.lua setting custom gaps,
	 * custom bindings, unbinding a default, and plain Lua callbacks (including
	 * a runaway callback guarded by the watchdog); then verify a runaway
	 * init.lua rolls back both settings and bindings atomically.
	 */
	CHECK(server.lua != NULL);
	char lua_dir[] = "/tmp/tam-pane-headless-lua.XXXXXX";
	CHECK(mkdtemp(lua_dir) != NULL);
	char lua_cfg[256];
	snprintf(lua_cfg, sizeof(lua_cfg), "%s/init.lua", lua_dir);
	FILE *lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_inner = 20, gap_outer = 30 }\n"
			  "tp.unbind('Meta+v')\n"
			  "tp.bind('Meta+q', function() tp.dsp.toggle_float()() end)\n"
			  "tp.bind('Meta+b', function() while true do end end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(server.settings.gap_inner == 20);
	CHECK(server.settings.gap_outer == 30);
	tp_arrange(c1->mon);
	tp_server_dispatch(&server, 0);
	CHECK(c1->geom.x == c1->mon->usable.x + 30);
	CHECK(c1->geom.y == c1->mon->usable.y + 30);
	CHECK(c1->geom.w == c1->mon->usable.w - 60);
	CHECK(c1->geom.h == c1->mon->usable.h - 60);

	/* Meta+v was unbound so it no longer toggles floating; Meta+q callback
	 * invokes tp.dsp.toggle_float()() and does toggle floating. */
	tp_focus(&server, c1);
	CHECK(!c1->floating);
	chord(&keyboard, KEY_V, false, false);
	CHECK(!c1->floating);
	chord(&keyboard, KEY_Q, false, false);
	CHECK(c1->floating);
	/* Runaway Lua callback on Meta+b is cut off cleanly; compositor stays live. */
	chord(&keyboard, KEY_B, false, false);
	chord(&keyboard, KEY_Q, false, false);
	CHECK(!c1->floating);

	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 99 }\n"
			  "tp.clear_binds()\n"
			  "while true do end\n",
			  lf);
		fclose(lf);
	}
	CHECK(!tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
							&server.settings));
	CHECK(server.settings.gap_outer == 30);
	/* Bindings rolled back too: Meta+q still toggles floating. */
	chord(&keyboard, KEY_Q, false, false);
	CHECK(c1->floating);

	/*
	 * Lua 0.1.2 integration: deferred event hooks for window.open,
	 * window.close, window.focus, tag.change, monitor.add, monitor.remove,
	 * dispatcher invocation from a hook, and runaway hook watchdog cutoff.
	 */
	tp_lua_set_spawn_fn(server.lua, record_hook_spawn);
	hook_event_count = 0;
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('window.open', function(ev)\n"
			  "  tp.spawn('open:' .. ev.app_id .. ':' .. ev.title .. ':' .. ev.monitor)\n"
			  "  if ev.title == 'auto-float' then tp.dsp.toggle_float()() end\n"
			  "end)\n"
			  "tp.on('window.close', function(ev)\n"
			  "  tp.spawn('close:' .. ev.title)\n"
			  "end)\n"
			  "tp.on('window.focus', function(ev)\n"
			  "  tp.spawn('focus:' .. tostring(ev.focused) .. ':' .. ev.title)\n"
			  "end)\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  tp.spawn(string.format('tag:%s:%d->%d:%d', ev.monitor, ev.prev_tags, ev.tags, ev.tag))\n"
			  "end)\n"
			  "tp.on('monitor.add', function(ev)\n"
			  "  tp.spawn(string.format('madd:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n"
			  "tp.on('monitor.remove', function(ev)\n"
			  "  tp.spawn(string.format('mrem:%s:%dx%d', ev.name, ev.w, ev.h))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));

	/* Open a window titled 'auto-float': deferred window.open fires before
	 * window.focus and safely toggles floating via tp.dsp.toggle_float()(). */
	struct test_window hook_win;
	configure_window(&client, &hook_win, "auto-float");
	for (unsigned int i = 0; i < 100 && !hook_win.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_open = find_hook_event("open:tam-pane-test:auto-float:");
	int idx_focus = find_hook_event("focus:true:auto-float");
	CHECK(idx_open >= 0);
	CHECK(idx_focus > idx_open);
	struct tp_client *hook_c = tp_focused(&server);
	CHECK(hook_c != NULL && hook_c->floating);

	/* Tag change fires tag.change and focus clear (empty tag 5), then
	 * Meta+Tab returns to previous tag and restores focus. */
	hook_event_count = 0;
	chord(&keyboard, KEY_5, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_tag = find_hook_event("tag:");
	int idx_unfocus = find_hook_event("focus:false:");
	CHECK(idx_tag >= 0);
	CHECK(idx_unfocus > idx_tag);
	CHECK(has_hook_event("tag:") && strstr(hook_events[idx_tag], ":5") != NULL);

	hook_event_count = 0;
	chord(&keyboard, KEY_TAB, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("tag:"));
	CHECK(has_hook_event("focus:true:auto-float"));

	/* Closing hook_win fires window.close before window.focus. */
	hook_event_count = 0;
	destroy_window(&hook_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	int idx_close = find_hook_event("close:auto-float");
	CHECK(idx_close >= 0);

	/* Adding and removing a headless output fires monitor.add / monitor.remove. */
	hook_event_count = 0;
	struct wlr_output *o4 = tp_headless_add_output(headless, 640, 480);
	CHECK(o4 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("madd:HEADLESS-4:640x480"));

	/* A window tiled on a removed monitor stays in its kept layout until
	 * it closes; closing it drops it there too, so the kept layout never
	 * holds a freed window. */
	struct tp_monitor *m4 = o4->data;
	struct tp_monitor *keep_selmon = server.selmon;
	struct tp_client *keep_focus = tp_focused(&server);
	tp_monitor_focus(&server, m4);
	struct test_window parked_win;
	CHECK(tp_desktop_select(m4, 9, false));
	configure_window(&client, &parked_win, "parked-tile");
	for (unsigned int i = 0; i < 100 && !parked_win.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *parked_c = tp_focused(&server);
	CHECK(parked_c != NULL && parked_c->mon == m4 && !parked_c->floating);
	CHECK(tp_layout_contains(tp_monitor_layout(m4), parked_c));

	hook_event_count = 0;
	wlr_output_destroy(o4);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("mrem:HEADLESS-4:640x480"));
	struct tp_parked_monitor *p4 = tp_monitor_parked_find(&server, "HEADLESS-4");
	CHECK(p4 != NULL);
	bool p4_held = false;
	for (unsigned int i = 0; p4 && i < TP_TAG_SLOTS; i++)
		p4_held |= tp_layout_contains(&p4->layouts[i], parked_c);
	CHECK(p4_held);
	destroy_window(&parked_win);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	p4 = tp_monitor_parked_find(&server, "HEADLESS-4");
	CHECK(p4 != NULL);
	if (p4)
		CHECK(tp_layout_count(&p4->layouts[9]) == 0);
	tp_monitor_focus(&server, keep_selmon);
	if (keep_focus)
		tp_focus(&server, keep_focus);
	hook_event_count = 0;

	/* Runaway while true do end in a hook is cut off by the watchdog and the
	 * compositor keeps handling subsequent input. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.on('tag.change', function() while true do end end)\n"
			  "tp.on('tag.change', function() tp.spawn('after-watchdog') end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	hook_event_count = 0;
	chord(&keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("after-watchdog"));
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(4));

	/* A hook whose action emits its own event again (tag.change switching
	 * tags) must not hang the event loop: the cascade is cut after
	 * TP_EVENT_CASCADE_MAX rounds and the compositor keeps handling input. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("local n = 0\n"
			  "tp.on('tag.change', function(ev)\n"
			  "  n = n + 1\n"
			  "  tp.spawn('loop:' .. n)\n"
			  "  tp.dsp.tag('view', ev.tag == 6 and 7 or 6)()\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	hook_event_count = 0;
	signal(SIGALRM, on_hang_alarm);
	alarm(10);
	chord(&keyboard, KEY_6, false, false);
	for (unsigned int i = 0; i < 200; i++)
		if (!pump(&client, &server)) goto fail;
	alarm(0);
	CHECK(has_hook_event("loop:1"));
	CHECK(hook_event_count >= 2);
	CHECK(hook_event_count <= TP_EVENT_CASCADE_MAX + 1);
	CHECK(server.events.len == 0);
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- no hooks\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	chord(&keyboard, KEY_4, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(4));

	/*
	 * Lua window rules (0.1.3): floating/size/position, tag routing without
	 * stealing focus, multi-tag, multi-monitor, unknown-monitor fallback,
	 * and window.open observing rule-applied state.
	 */
	chord(&keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_tagview_current(&server.selmon->view) == tp_tag_mask(1));

	struct wlr_output *o5 = tp_headless_add_output(headless, 800, 600);
	CHECK(o5 != NULL);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_monitor *mon_primary = server.selmon;
	struct tp_monitor *mon_second = tp_monitor_by_name(&server, "HEADLESS-5");
	CHECK(mon_primary != NULL && mon_second != NULL && mon_primary != mon_second);

	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.rule{\n"
			  "  match = { app_id = '^rule%-float$' },\n"
			  "  floating = true,\n"
			  "  size = { 500, 320 },\n"
			  "  position = { 40, 50 },\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { title = '^RuleTag2$' },\n"
			  "  tag = 2,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-multi$' },\n"
			  "  tags = { 1, 3 },\n"
			  "  floating = false,\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-mon2$' },\n"
			  "  monitor = 'HEADLESS-5',\n"
			  "  floating = true,\n"
			  "  size = { 300, 200 },\n"
			  "  position = 'center',\n"
			  "}\n"
			  "tp.rule{\n"
			  "  match = { app_id = '^rule%-badmon$' },\n"
			  "  monitor = 'NO-SUCH-MON',\n"
			  "  floating = true,\n"
			  "}\n"
			  "tp.on('window.open', function(ev)\n"
			  "  tp.spawn(string.format('ropen:%s:%s:%d:%s:%dx%d+%d+%d',\n"
			  "    ev.app_id, ev.monitor, ev.tag, tostring(ev.floating),\n"
			  "    ev.w, ev.h, ev.x, ev.y))\n"
			  "end)\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(tp_lua_rule_count(server.lua) == 5);

	/* 1) Floating + size + position rule on primary monitor. */
	hook_event_count = 0;
	struct test_window rw_float;
	configure_window_app(&client, &rw_float, "rule-float", "FloatWin");
	for (unsigned int i = 0; i < 100 && !rw_float.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_float = tp_focused(&server);
	CHECK(c_float != NULL && c_float->floating);
	CHECK(c_float->geom.w == 500 && c_float->geom.h == 320);
	CHECK(c_float->geom.x == mon_primary->usable.x + 40);
	CHECK(c_float->geom.y == mon_primary->usable.y + 50);
	char expected_ropen[128];
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-float:%s:1:true:500x320+%d+%d",
			 mon_primary->output->name,
			 mon_primary->usable.x + 40, mon_primary->usable.y + 50);
	CHECK(has_hook_event(expected_ropen));

	/* 2) Title rule routes window to tag 2 without stealing focus on tag 1. */
	struct test_window rw_tag2;
	configure_window_app(&client, &rw_tag2, "tam-pane-test", "RuleTag2");
	for (unsigned int i = 0; i < 100 && !rw_tag2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == c_float);
	chord(&keyboard, KEY_2, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_tag2 = tp_focused(&server);
	CHECK(c_tag2 != NULL && c_tag2 != c_float);
	CHECK(c_tag2->tags == tp_tag_mask(2) && tp_client_visible(c_tag2));
	chord(&keyboard, KEY_1, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* 3) Multi-tag rule { 1, 3 } with floating = false. */
	struct test_window rw_multi;
	configure_window_app(&client, &rw_multi, "rule-multi", "Multi");
	for (unsigned int i = 0; i < 100 && !rw_multi.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_multi = tp_focused(&server);
	CHECK(c_multi != NULL && !c_multi->floating);
	CHECK(c_multi->tags == (tp_tag_mask(1) | tp_tag_mask(3)));

	/* 4) Monitor rule places centered floating window on HEADLESS-5 without
	 * stealing focus from mon_primary. */
	hook_event_count = 0;
	struct test_window rw_mon2;
	configure_window_app(&client, &rw_mon2, "rule-mon2", "Mon2");
	for (unsigned int i = 0; i < 100 && !rw_mon2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.selmon == mon_primary);
	CHECK(tp_focused(&server) == c_multi);
	int32_t exp_cx = mon_second->usable.x + (mon_second->usable.w - 300) / 2;
	int32_t exp_cy = mon_second->usable.y + (mon_second->usable.h - 200) / 2;
	snprintf(expected_ropen, sizeof(expected_ropen),
			 "ropen:rule-mon2:HEADLESS-5:1:true:300x200+%d+%d", exp_cx, exp_cy);
	CHECK(has_hook_event(expected_ropen));

	/* 5) Unknown monitor falls back to active monitor while applying other fields. */
	struct test_window rw_badmon;
	configure_window_app(&client, &rw_badmon, "rule-badmon", "BadMon");
	for (unsigned int i = 0; i < 100 && !rw_badmon.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_badmon = tp_focused(&server);
	CHECK(c_badmon != NULL && c_badmon->mon == mon_primary && c_badmon->floating);

	destroy_window(&rw_badmon);
	destroy_window(&rw_mon2);
	destroy_window(&rw_multi);
	destroy_window(&rw_tag2);
	destroy_window(&rw_float);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.1.4 Live configuration reload ---- */
	tp_server_set_config_path(&server, lua_cfg);

	CHECK(tp_desktop_select(mon_primary, 9, false));
	/* Map a tiled window on mon_primary so we can observe live gap relayout. */
	struct test_window rw_live;
	configure_window_app(&client, &rw_live, "live-tile", "LiveTile");
	for (unsigned int i = 0; i < 100 && !rw_live.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *c_live = tp_focused(&server);
	CHECK(c_live != NULL && !c_live->floating);
	int32_t orig_w = c_live->geom.w;

	const char pending_reload[] =
		"tp.bind('F9', function() tp.spawn('obsolete-release') end, { release = true })";
	CHECK(tp_lua_exec_string(server.lua, pending_reload, sizeof(pending_reload) - 1,
							 "pending-reload", 100000, 100, &server.settings,
							 &server.settings, NULL, 0));
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 290);
	CHECK(key_consumed(&server, KEY_F9));

	/* 1) Write updated config and trigger Meta+Shift+R (default reload bind). */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{\n"
			  "  gap_inner = 20,\n"
			  "  gap_outer = 34,\n"
			  "  width_bias = 1.5,\n"
			  "  preserve_split = true,\n"
			  "  proportional_split = true,\n"
			  "  repeat_rate = 45,\n"
			  "  repeat_delay = 250,\n"
			  "}\n"
			  "tp.bind('Meta+u', function() tp.spawn('reloaded-u') end)\n"
			  "tp.bind('Meta+Shift+u', function() tp.dsp.reload()() end)\n"
			  "tp.rule{ match = { app_id = '^post%-reload$' }, floating = true, size = { 420, 260 } }\n",
			  lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;

	hook_event_count = 0;
	client.key_events = 0;
	send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 291);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(hook_event_count == 0 && client.key_events == 0);
	CHECK(!key_consumed(&server, KEY_F9));

	CHECK(server.settings.gap_inner == 20 && server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == mon_primary->usable.w - 68);
	CHECK(c_live->geom.w != orig_w);
	CHECK(mon_primary->layouts[1].dwindle.preserve_split == true);
	CHECK(mon_primary->layouts[1].dwindle.proportional_split == true);
	CHECK(mon_primary->layouts[1].dwindle.width_bias > 1.49f &&
		  mon_primary->layouts[1].dwindle.width_bias < 1.51f);
	CHECK(keyboard.repeat_info.rate == 45 &&
		  keyboard.repeat_info.delay == 250);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("reloaded-u"));
	CHECK(tp_lua_rule_count(server.lua) == 1);

	/* 2) Broken config via Meta+Shift+R keeps last good config untouched. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 2 }\nerror('bad-live-reload')\n", lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_R, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.settings.gap_outer == 34);
	CHECK(c_live->geom.w == mon_primary->usable.w - 68);
	CHECK(keyboard.repeat_info.rate == 45);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(has_hook_event("reloaded-u"));

	/* 3) Deferred reload from inside a Lua callback (Meta+Shift+U) works
	 * safely without re-entrancy issues and reverts omitted settings. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.config{ gap_outer = 10 }\n"
			  "tp.bind('Meta+y', function() tp.spawn('reloaded-y') end)\n",
			  lf);
		fclose(lf);
	}
	chord(&keyboard, KEY_U, true, false);
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(server.settings.gap_outer == 10);
	CHECK(c_live->geom.w == mon_primary->usable.w - 20);
	CHECK(mon_primary->layouts[1].dwindle.preserve_split == false);
	CHECK(keyboard.repeat_info.rate == 25 &&
		  keyboard.repeat_info.delay == 600);
	hook_event_count = 0;
	chord(&keyboard, KEY_U, false, false);
	chord(&keyboard, KEY_Y, false, false);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(!has_hook_event("reloaded-u"));
	CHECK(has_hook_event("reloaded-y"));

	destroy_window(&rw_live);
	CHECK(tp_desktop_select(mon_primary, 1, false));
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;

	wlr_output_destroy(o5);
	/* Give later single-view protocol tests an unused tag on the peer. */
	CHECK(tp_desktop_select(m3, 9, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;

	/* Compositor keys (0.1.9), handled in C before Lua and clients. With no
	 * session (nested, headless) Ctrl+Alt+F-keys pass through; with one,
	 * they switch VT and are consumed. */
	server.change_vt = NULL;
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 300);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 301);
	send_key(&keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_PRESSED, 302);
	CHECK(!key_consumed(&server, KEY_F3));
	send_key(&keyboard, KEY_F3, WL_KEYBOARD_KEY_STATE_RELEASED, 303);
	server.change_vt = mock_change_vt;
	last_vt = 0;
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 304);
	CHECK(last_vt == 2);
	CHECK(key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 305);
	CHECK(!key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_PRESSED, 306);
	CHECK(last_vt == 12);
	send_key(&keyboard, KEY_F12, WL_KEYBOARD_KEY_STATE_RELEASED, 307);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 308);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 309);
	/* Plain F2 is an ordinary key. */
	last_vt = 0;
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 310);
	CHECK(last_vt == 0 && !key_consumed(&server, KEY_F2));
	send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 311);

	/* The emergency quit works even when the config removed every
	 * binding. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.clear_binds()\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
						   &server.settings));
	CHECK(tp_lua_binding_count(server.lua) == 0);
	server.quit_requested = false;
	chord_mod(&keyboard, KEY_E, true, false, false); /* Meta+Shift+E: unbound */
	CHECK(!server.quit_requested);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 320);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 321);
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 322);
	CHECK(!server.quit_requested); /* Ctrl+Alt+Backspace alone is not it */
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 323);
	send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 324);
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 325);
	CHECK(server.quit_requested);
	CHECK(key_consumed(&server, KEY_BACKSPACE));
	send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 326);
	send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 327);
	send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 328);
	send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 329);
	server.quit_requested = false; /* This test continues on the same server. */

	/* ---- 0.1.18: privileged-protocol filter (R1 finding 9) ---- */
	/* Every global advertised by tam-pane must be explicitly classified. */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwlr_layer_shell_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("wp_security_context_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_output_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_foreign_toplevel_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_data_control_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("xdg_wm_base") == TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("unclassified_future_global_v1") == TP_GLOBAL_UNKNOWN);

	/* Cross-UID and security-context policy decisions. */
	CHECK(tp_security_allow_privileged(false, 1000, 1000) == true);
	CHECK(tp_security_allow_privileged(true, 1000, 1000) == false);
	CHECK(tp_security_allow_privileged(false, 1001, 1000) == false);
	CHECK(tp_security_allow_privileged(true, 1001, 1000) == false);

	/* Direct same-UID client sees both layer-shell and security-context-v1. */
	CHECK(client.layer_shell != NULL && client.layer_shell_name != 0);
	CHECK(client.security_context_mgr != NULL);

	/* Sandboxed client via wp_security_context_v1: unprivileged globals are
	 * offered, privileged globals are hidden, and binding a privileged global
	 * by its numeric name is rejected with a protocol error. */
	if (client.security_context_mgr) {
		char sb_dir[] = "/tmp/tam-pane-sec-XXXXXX";
		CHECK(mkdtemp(sb_dir) != NULL);
		char sb_sock[108];
		snprintf(sb_sock, sizeof(sb_sock), "%s/sandbox.sock", sb_dir);

		int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		CHECK(listen_fd >= 0);
		struct sockaddr_un addr = { .sun_family = AF_UNIX };
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sb_sock);
		CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
		CHECK(listen(listen_fd, 4) == 0);

		int close_pipe[2] = { -1, -1 };
		CHECK(pipe2(close_pipe, O_CLOEXEC) == 0);

		struct wp_security_context_v1 *sc =
			wp_security_context_manager_v1_create_listener(
				client.security_context_mgr, listen_fd, close_pipe[0]);
		CHECK(sc != NULL);
		wp_security_context_v1_set_sandbox_engine(sc, "test-sandbox");
		wp_security_context_v1_set_app_id(sc, "org.example.Sandboxed");
		wp_security_context_v1_set_instance_id(sc, "inst-1");
		wp_security_context_v1_commit(sc);
		wp_security_context_v1_destroy(sc);
		close(listen_fd);
		close(close_pipe[0]);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		struct test_client sb = { .shm_fd = -1 };
		sb.display = wl_display_connect(sb_sock);
		CHECK(sb.display != NULL);
		if (sb.display) {
			sb.registry = wl_display_get_registry(sb.display);
			wl_registry_add_listener(sb.registry, &registry_listener, &sb);
			for (unsigned int i = 0; i < 20; i++) {
				if (!pump(&sb, &server)) break;
			}
			CHECK(sb.compositor != NULL);
			CHECK(sb.shm != NULL);
			CHECK(sb.wm_base != NULL);
			CHECK(sb.seat != NULL);
			CHECK(sb.has_idle_inhibit);
			CHECK(sb.has_cursor_shape);
			CHECK(sb.has_xdg_output);
			CHECK(sb.has_text_input);
			CHECK(sb.has_xdg_activation);
			CHECK(sb.has_primary_selection);
			CHECK(sb.has_xdg_decoration);
			CHECK(sb.layer_shell == NULL);
			CHECK(sb.security_context_mgr == NULL);
			CHECK(!sb.has_wlr_foreign_toplevel);
			CHECK(!sb.has_ext_foreign_toplevel);
			CHECK(!sb.has_ext_workspace);
			CHECK(!sb.has_ext_session_lock);
			CHECK(!sb.has_idle_notify);
			CHECK(!sb.has_output_power);
			CHECK(!sb.has_output_mgmt);
			CHECK(!sb.has_gamma_control);
			CHECK(!sb.has_screencopy);
			CHECK(!sb.has_image_copy);
			CHECK(!sb.has_output_capture_src);
			CHECK(!sb.has_toplevel_capture_src);
			CHECK(!sb.has_input_method);
			CHECK(!sb.has_shortcuts_inhibit);
			CHECK(!sb.has_wlr_data_control);
			CHECK(!sb.has_ext_data_control);

			/* Defense-in-depth: sandboxed clients are also denied exclusive
			 * OVERLAY focus directly at the focus predicate. */
			bool saw_denied_sandbox_client = false;
			struct wl_client *iter;
			wl_client_for_each(iter, wl_display_get_client_list(server.display)) {
				if (!tp_security_allow_exclusive_overlay(&server, iter))
					saw_denied_sandbox_client = true;
			}
			CHECK(saw_denied_sandbox_client);

			/* Active bind rejection: attempting to bind the hidden
			 * zwlr_layer_shell_v1 global by its numeric name must fail
			 * with a Wayland protocol error (EPROTO). */
			struct zwlr_layer_shell_v1 *bad_bind = wl_registry_bind(
				sb.registry, client.layer_shell_name,
				&zwlr_layer_shell_v1_interface, 1);
			(void)bad_bind;
			for (unsigned int i = 0; i < 10; i++) {
				if (!pump(&sb, &server)) break;
			}
			CHECK(wl_display_get_error(sb.display) == EPROTO);
			wl_display_disconnect(sb.display);
		}
		close(close_pipe[1]);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		unlink(sb_sock);
		rmdir(sb_dir);
	}

	/* ---- 0.1.19: explicit focused window (R1 finding 16) ---- */
	/* Restore default bindings via reload (emergency-quit test cleared them). */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- default bindings\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&server.lua, lua_cfg, &server.settings, NULL, 0));

	struct test_window fw1 = {0}, fw2 = {0};
	configure_window_app(&client, &fw1, "fw1", "focus-win-1");
	for (unsigned int i = 0; i < 200 && !fw1.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *fc1 = tp_focused(&server);
	CHECK(fc1 != NULL);

	configure_window_app(&client, &fw2, "fw2", "focus-win-2");
	for (unsigned int i = 0; i < 200 && !fw2.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 15; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_client *fc2 = tp_focused(&server);
	CHECK(fc2 != NULL && fc2 != fc1);

	/* Focus fw1 explicitly so fpop belongs to the focused window. */
	tp_focus(&server, fc1);
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(tp_focused(&server) == fc1);

	/* Open an xdg popup on fw1 and give the seat's keyboard focus to the
	 * popup surface, simulating a popup grab. */
	struct test_popup fpop = { .client = &client };
	struct xdg_positioner *fpos = xdg_wm_base_create_positioner(client.wm_base);
	xdg_positioner_set_size(fpos, 80, 60);
	xdg_positioner_set_anchor_rect(fpos, 10, 10, 20, 20);
	xdg_positioner_set_anchor(fpos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(fpos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	fpop.surface = wl_compositor_create_surface(client.compositor);
	fpop.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, fpop.surface);
	xdg_surface_add_listener(fpop.xdg_surface, &popup_surface_listener, &fpop);
	fpop.popup = xdg_surface_get_popup(fpop.xdg_surface, fw1.xdg_surface, fpos);
	xdg_popup_add_listener(fpop.popup, &popup_listener, &fpop);
	xdg_positioner_destroy(fpos);
	wl_surface_commit(fpop.surface);
	for (unsigned int i = 0; i < 200 && !fpop.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(fpop.configured);
	CHECK(!wl_list_empty(&fc1->toplevel->base->popups));
	if (!wl_list_empty(&fc1->toplevel->base->popups)) {
		struct wlr_xdg_popup *wpop =
			wl_container_of(fc1->toplevel->base->popups.next, wpop, link);
		wlr_seat_keyboard_notify_enter(server.seat, wpop->base->surface,
									   NULL, 0, NULL);
		for (unsigned int i = 0; i < 5; i++)
			if (!pump(&client, &server)) goto fail;

		/* Explicit focus must still report fc1, and Meta+V must still float it. */
		CHECK(tp_focused(&server) == fc1);
		bool was_floating = fc1->floating;
		chord(&keyboard, KEY_V, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(fc1->floating == !was_floating);

		/* Unmapping fc1 while the popup holds seat keyboard focus must still
		 * recognize had_focus and restore focus to fc2. */
		xdg_popup_destroy(fpop.popup);
		xdg_surface_destroy(fpop.xdg_surface);
		wl_surface_destroy(fpop.surface);
		destroy_window(&fw1);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_focused(&server) == fc2);
	} else {
		xdg_popup_destroy(fpop.popup);
		xdg_surface_destroy(fpop.xdg_surface);
		wl_surface_destroy(fpop.surface);
		destroy_window(&fw1);
	}
	destroy_window(&fw2);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;

	/* ---- 0.2.0: P3 shell protocols and binding gate ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwp_idle_inhibit_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(client.has_wlr_foreign_toplevel);
	CHECK(client.has_ext_foreign_toplevel);
	CHECK(client.has_ext_workspace);
	CHECK(!client.has_ext_session_lock); /* hidden from non-locker */
	CHECK(client.has_idle_notify);
	CHECK(client.has_idle_inhibit);
	CHECK(client.has_output_power);

	/* 1) Foreign toplevel (zwlr_foreign_toplevel_manager_v1 + ext_foreign_toplevel_list_v1). */
	tp_monitor_focus(&server, mon_primary);
	CHECK(tp_desktop_select(mon_primary, 1, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!pump(&client, &server)) goto fail;
	struct tp_monitor *ft_output;
	wl_list_for_each(ft_output, &server.monitors, link) {
		if (ft_output != mon_primary)
			CHECK(tp_desktop_select(ft_output, 9, false));
	}
	client.ft_wlr_count = 0;
	client.ft_ext_count = 0;
	struct test_window ft1 = {0};
	configure_window_app(&client, &ft1, "ft-app", "ft-title-1");
	for (unsigned int i = 0; i < 200 && !ft1.configured; i++)
		if (!pump(&client, &server)) goto fail;
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	CHECK(client.ft_wlr_count == 1 && client.ft_ext_count == 1);
	if (client.ft_wlr_count == 1 && client.ft_ext_count == 1) {
		struct test_ft_wlr *fw = &client.ft_wlr[0];
		struct test_ft_ext *fe = &client.ft_ext[0];
		CHECK(strcmp(fw->app_id, "ft-app") == 0);
		CHECK(strcmp(fw->title, "ft-title-1") == 0);
		CHECK(fw->output_entered);
		CHECK(fw->activated);
		CHECK(!fw->fullscreen);
		CHECK(strcmp(fe->app_id, "ft-app") == 0);
		CHECK(strcmp(fe->title, "ft-title-1") == 0);

		/* Live title and app_id updates propagate to both protocols. */
		xdg_toplevel_set_title(ft1.toplevel, "ft-title-2");
		xdg_toplevel_set_app_id(ft1.toplevel, "ft-app-2");
		wl_surface_commit(ft1.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(strcmp(fw->title, "ft-title-2") == 0);
		CHECK(strcmp(fw->app_id, "ft-app-2") == 0);
		CHECK(strcmp(fe->title, "ft-title-2") == 0);
		CHECK(strcmp(fe->app_id, "ft-app-2") == 0);

		/* Fullscreen request via zwlr foreign toplevel. */
		struct tp_client *c_ft = tp_focused(&server);
		CHECK(c_ft != NULL && !c_ft->fullscreen);
		zwlr_foreign_toplevel_handle_v1_set_fullscreen(fw->handle, NULL);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(c_ft && c_ft->fullscreen && fw->fullscreen);
		zwlr_foreign_toplevel_handle_v1_unset_fullscreen(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(c_ft && !c_ft->fullscreen && !fw->fullscreen);

		/* Switch to tag 2, then activate ft1 via foreign toplevel: must switch
		 * back to tag 1 and focus ft1. */
		chord(&keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(2));
		zwlr_foreign_toplevel_handle_v1_activate(fw->handle, client.seat);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK(tp_focused(&server) == c_ft);

		/* Close request via foreign toplevel. */
		zwlr_foreign_toplevel_handle_v1_close(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(ft1.closed);
	}
	destroy_window(&ft1);
	for (unsigned int i = 0; i < 20; i++)
		if (!pump(&client, &server)) goto fail;
	if (client.ft_wlr_count == 1 && client.ft_ext_count == 1) {
		CHECK(client.ft_wlr[0].closed);
		CHECK(client.ft_ext[0].closed);
	}

	/* 2) ext-workspace: 9 tags per monitor, activate and deactivate. */
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	unsigned int live_ws = 0;
	char mon_ws1[96], mon_ws2[96];
	snprintf(mon_ws1, sizeof(mon_ws1), "%s:1", mon_primary->output->name);
	snprintf(mon_ws2, sizeof(mon_ws2), "%s:2", mon_primary->output->name);
	for (size_t i = 0; i < client.ws_count; i++) {
		if (client.ws_items[i].removed)
			continue;
		live_ws++;
		if (strcmp(client.ws_items[i].id, mon_ws1) == 0)
			ws1 = &client.ws_items[i];
		else if (strcmp(client.ws_items[i].id, mon_ws2) == 0)
			ws2 = &client.ws_items[i];
	}
	unsigned int mon_count = (unsigned int)wl_list_length(&server.monitors);
	CHECK(client.ws_group_count >= mon_count);
	CHECK(live_ws == mon_count * TP_TAG_COUNT);
	CHECK(ws1 != NULL && ws2 != NULL);
	if (ws1 && ws2) {
		CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
		CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) == 0);

		ext_workspace_handle_v1_activate(ws2->handle);
		ext_workspace_manager_v1_commit(client.ws_mgr);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(2));
		CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
		CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) == 0);

		/* Combined view 1+2, then deactivate 2 -> returns to tag 1. */
		chord(&keyboard, KEY_1, false, true);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
		CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);

		ext_workspace_handle_v1_deactivate(ws2->handle);
		ext_workspace_manager_v1_commit(client.ws_mgr);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
		CHECK((ws2->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) == 0);

		/* Deactivating the last active tag is refused. */
		ext_workspace_handle_v1_deactivate(ws1->handle);
		ext_workspace_manager_v1_commit(client.ws_mgr);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0);
	}

	/* 3) Session lock, per-role grant, binding gate, and fail-locked crash. */
	lf = fopen(lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.bind('Meta+n', function() tp.spawn('unlocked-only') end)\n"
			  "tp.bind('Meta+k', function() tp.spawn('locked-ok') end, { locked = true })\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&server.lua, lua_cfg, &server.settings, NULL, 0));

	/* Create an authorized locker client via socketpair + wl_client_create. */
	int lsv[2] = {-1, -1};
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
	struct wl_client *srv_locker = wl_client_create(server.display, lsv[0]);
	CHECK(srv_locker != NULL);
	tp_security_set_locker_client(&server, srv_locker);

	struct test_client lk1 = { .shm_fd = -1 };
	lk1.display = wl_display_connect_to_fd(lsv[1]);
	CHECK(lk1.display != NULL);
	if (lk1.display) {
		lk1.registry = wl_display_get_registry(lk1.display);
		wl_registry_add_listener(lk1.registry, &registry_listener, &lk1);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(lk1.has_ext_session_lock && lk1.lock_mgr != NULL);
		CHECK(lk1.lock_mgr_name != 0 && lk1.output != NULL);
		CHECK(create_shm_buffer(&lk1) == 0);

		/* Direct same-UID non-locker client attempting to bind
		 * ext_session_lock_manager_v1 by numeric name gets EPROTO. */
		struct test_client rogue = { .shm_fd = -1 };
		rogue.display = wl_display_connect(server.socket);
		CHECK(rogue.display != NULL);
		if (rogue.display) {
			rogue.registry = wl_display_get_registry(rogue.display);
			wl_registry_add_listener(rogue.registry, &registry_listener, &rogue);
			for (unsigned int i = 0; i < 15; i++)
				if (!pump(&rogue, &server)) break;
			CHECK(!rogue.has_ext_session_lock);
			struct ext_session_lock_manager_v1 *bad_lock = wl_registry_bind(
				rogue.registry, lk1.lock_mgr_name,
				&ext_session_lock_manager_v1_interface, 1);
			(void)bad_lock;
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&rogue, &server)) break;
			CHECK(wl_display_get_error(rogue.display) == EPROTO);
			wl_display_disconnect(rogue.display);
		}

		const char pending_lock[] =
			"tp.bind('F9', function() tp.spawn('held-across-lock') end,"
			" { release = true, locked = true })";
		CHECK(tp_lua_exec_string(server.lua, pending_lock, sizeof(pending_lock) - 1,
								 "pending-lock", 100000, 100, &server.settings,
								 &server.settings, NULL, 0));
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 390);
		CHECK(key_consumed(&server, KEY_F9));

		/* Lock the session and map a lock surface. */
		struct test_lock_state ls1 = {0};
		struct ext_session_lock_v1 *lock1 =
			ext_session_lock_manager_v1_lock(lk1.lock_mgr);
		ext_session_lock_v1_add_listener(lock1, &lock_listener, &ls1);
		for (unsigned int i = 0; i < 20 && !ls1.locked; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(ls1.locked && !ls1.finished);
		CHECK(server.locked);
		CHECK(!server.layer_enabled[TP_LAYER_TILE]);

		struct wl_surface *ls_wl = wl_compositor_create_surface(lk1.compositor);
		struct test_lock_surf_state lss = { .client = &lk1, .surface = ls_wl };
		struct ext_session_lock_surface_v1 *lsurf =
			ext_session_lock_v1_get_lock_surface(lock1, ls_wl, lk1.output);
		ext_session_lock_surface_v1_add_listener(lsurf, &lock_surf_listener, &lss);
		for (unsigned int i = 0; i < 30 && !lss.configured; i++)
			if (!pump(&lk1, &server)) break;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(lss.configured && lss.width == 1280 && lss.height == 720);
		CHECK(lk1.keyboard_focus == ls_wl);

		hook_event_count = 0;
		lk1.key_events = 0;
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 391);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(hook_event_count == 0 && lk1.key_events == 0);
		CHECK(!key_consumed(&server, KEY_F9));

		/* While locked: normal Meta+n is gated and passes to locker;
		 * Meta+k ({ locked = true }) runs; emergency quit is gated;
		 * VT switch still works. */
		hook_event_count = 0;
		lk1.key_events = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(!has_hook_event("unlocked-only"));
		CHECK(lk1.key_events > 0);

		hook_event_count = 0;
		chord(&keyboard, KEY_K, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(has_hook_event("locked-ok"));

		server.quit_requested = false;
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 401);
		send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 402);
		send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 403);
		CHECK(!server.quit_requested);
		send_key(&keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 404);
		send_key(&keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 405);
		last_vt = 0;
		server.change_vt = mock_change_vt;
		send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 406);
		CHECK(last_vt == 2);
		send_key(&keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 407);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 408);
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 409);

		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
		CHECK(key_consumed(&server, KEY_F9));
		/* Unlock restores layers and normal bindings. */
		ext_session_lock_surface_v1_destroy(lsurf);
		wl_surface_destroy(ls_wl);
		ext_session_lock_v1_unlock_and_destroy(lock1);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(!server.locked);
		CHECK(server.layer_enabled[TP_LAYER_TILE]);

		hook_event_count = 0;
		send_key(&keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
		CHECK(hook_event_count == 0 && !key_consumed(&server, KEY_F9));

		hook_event_count = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(has_hook_event("unlocked-only"));

		/* Fail-locked on locker crash: lock again, then disconnect without
		 * unlock_and_destroy. Session must stay locked until a new locker
		 * takes over and unlocks. */
		struct test_lock_state ls2 = {0};
		struct ext_session_lock_v1 *lock2 =
			ext_session_lock_manager_v1_lock(lk1.lock_mgr);
		ext_session_lock_v1_add_listener(lock2, &lock_listener, &ls2);
		for (unsigned int i = 0; i < 20 && !ls2.locked; i++)
			if (!pump(&lk1, &server)) break;
		CHECK(ls2.locked && server.locked);

		if (lk1.shm_data && lk1.shm_data != MAP_FAILED)
			munmap(lk1.shm_data, 16);
		if (lk1.shm_fd >= 0) close(lk1.shm_fd);
		wl_display_disconnect(lk1.display);
		for (unsigned int i = 0; i < 20; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(server.locked);
		CHECK(server.active_lock == NULL);
		CHECK(!server.layer_enabled[TP_LAYER_TILE]);

		/* Normal binding is still gated while in crash-locked state. */
		hook_event_count = 0;
		chord(&keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!has_hook_event("unlocked-only"));

		/* Recovery locker connects, locks, and unlocks cleanly. */
		int lsv2[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv2) == 0);
		struct wl_client *srv_locker2 = wl_client_create(server.display, lsv2[0]);
		CHECK(srv_locker2 != NULL);
		tp_security_set_locker_client(&server, srv_locker2);
		struct test_client lk2 = { .shm_fd = -1 };
		lk2.display = wl_display_connect_to_fd(lsv2[1]);
		CHECK(lk2.display != NULL);
		if (lk2.display) {
			lk2.registry = wl_display_get_registry(lk2.display);
			wl_registry_add_listener(lk2.registry, &registry_listener, &lk2);
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(lk2.lock_mgr != NULL);
			struct test_lock_state ls3 = {0};
			struct ext_session_lock_v1 *lock3 =
				ext_session_lock_manager_v1_lock(lk2.lock_mgr);
			ext_session_lock_v1_add_listener(lock3, &lock_listener, &ls3);
			for (unsigned int i = 0; i < 20 && !ls3.locked; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(ls3.locked && server.locked);
			ext_session_lock_v1_unlock_and_destroy(lock3);
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&lk2, &server)) break;
			CHECK(!server.locked);
			CHECK(server.layer_enabled[TP_LAYER_TILE]);
			wl_display_disconnect(lk2.display);
		}
	}

	/* 4) Idle notify & visibility-gated idle inhibit. */
	if (client.idle_notifier && client.idle_inhibit_mgr && client.seat) {
		struct test_idle_state idst = {0};
		struct ext_idle_notification_v1 *notif =
			ext_idle_notifier_v1_get_idle_notification(
				client.idle_notifier, 40, client.seat);
		ext_idle_notification_v1_add_listener(notif, &idle_notif_listener, &idst);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(idst.idled);

		/* Keyboard activity resumes idle. */
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 450);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 451);
		for (unsigned int i = 0; i < 15 && !idst.resumed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(idst.resumed);

		struct tp_monitor *idle_output = server.selmon;
		struct tp_monitor *idle_peer;
		wl_list_for_each(idle_peer, &server.monitors, link)
			CHECK(tp_desktop_select(idle_peer, idle_peer == idle_output ? 1 : 9, false));
		/* Visible window with idle inhibitor prevents idled. */
		struct test_window iw = {0};
		configure_window_app(&client, &iw, "idle-app", "IdleApp");
		for (unsigned int i = 0; i < 200 && !iw.configured; i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		struct zwp_idle_inhibitor_v1 *inh =
			zwp_idle_inhibit_manager_v1_create_inhibitor(
				client.idle_inhibit_mgr, iw.surface);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 452);
		send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 453);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		idst.idled = false;
		CHECK(server.idle_inhibited);
		server.settings.idle_blank_after = 1;
		tp_idle_reconfigure(&server);
		CHECK(server.idle_blank_timer == 0);
		for (unsigned int i = 0; i < 10; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(!idst.idled && !server.idle_blanked);

		/* Switching to tag 2 hides iw, so idle inhibition lifts and idled fires. */
		chord(&keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!pump(&client, &server)) goto fail;
		}
		CHECK(idst.idled && !server.idle_inhibited);
		server.settings.idle_blank_after = 0;
		tp_idle_reconfigure(&server);

		zwp_idle_inhibitor_v1_destroy(inh);
		ext_idle_notification_v1_destroy(notif);
		destroy_window(&iw);
		chord(&keyboard, KEY_1, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 5) Output power management (DPMS off/on). */
	if (client.output_power_mgr && client.output) {
		struct test_power_state pst = {0};
		struct zwlr_output_power_v1 *op =
			zwlr_output_power_manager_v1_get_output_power(
				client.output_power_mgr, client.output);
		zwlr_output_power_v1_add_listener(op, &power_listener, &pst);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.got_mode && pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);

		zwlr_output_power_v1_set_mode(op, ZWLR_OUTPUT_POWER_V1_MODE_OFF);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_OFF);
		struct tp_monitor *pm;
		bool any_disabled = false;
		wl_list_for_each(pm, &server.monitors, link) {
			if (!pm->output->enabled)
				any_disabled = true;
		}
		CHECK(any_disabled);

		zwlr_output_power_v1_set_mode(op, ZWLR_OUTPUT_POWER_V1_MODE_ON);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(pst.mode == ZWLR_OUTPUT_POWER_V1_MODE_ON);
		bool all_enabled = true;
		wl_list_for_each(pm, &server.monitors, link) {
			if (!pm->output->enabled)
				all_enabled = false;
		}
		CHECK(all_enabled);

		zwlr_output_power_v1_destroy(op);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* Native idle power uses seat input, DPMS, and a single sleep request.
	 * Give the headless compositor a fake active seat and an inert helper. */
	{
		char command[] = "/tmp/tam-pane-idle-XXXXXX";
		int fd = mkstemp(command);
		CHECK(fd >= 0);
		if (fd < 0)
			goto fail;
		const char helper[] = "#!/bin/sh\nprintf x >> \"$0.count\"\n";
		CHECK(write(fd, helper, sizeof(helper) - 1) == sizeof(helper) - 1);
		CHECK(fchmod(fd, 0700) == 0);
		close(fd);
		char count[sizeof(command) + sizeof(".count")];
		snprintf(count, sizeof(count), "%s.count", command);

		struct wlr_output *dark = tp_headless_add_output(headless, 320, 240);
		CHECK(dark && tp_output_power_set(&server, dark, false));
		server.settings.idle_blank_after = 1;
		server.settings.idle_suspend_after = 2;
		snprintf(server.settings.idle_suspend_command,
				 sizeof(server.settings.idle_suspend_command), "%s", command);
		struct tp_session fake = {.active = true};
		server.session = &fake;
		tp_idle_reconfigure(&server);
		for (int i = 0; i < 150 && !server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(server.idle_blanked && !m1->output->enabled);
		CHECK(!dark->enabled);
		struct wlr_output *added = tp_headless_add_output(headless, 320, 240);
		CHECK(added && !added->enabled);
		CHECK(tp_output_power_set(&server, m1->output, false));

		for (int i = 0; i < 150 && !server.idle_suspend_requested; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(server.idle_suspend_requested);
		CHECK(server.idle_suspend_timer == 0);
		struct stat st = {0};
		for (int i = 0; i < 100 && stat(count, &st) != 0; i++)
			usleep(10000);
		CHECK(st.st_size == 1);
		server.session = NULL;

		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 454);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 455);
		CHECK(added->enabled && !dark->enabled && !m1->output->enabled);
		CHECK(!server.idle_suspend_requested && !server.idle_blanked);
		CHECK(tp_output_power_set(&server, m1->output, true));
		for (int i = 0; i < 150 && !server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&server, 0) >= 0);
		}
		CHECK(!m1->output->enabled);
		server.settings.idle_blank_after = 0;
		server.settings.idle_suspend_after = 0;
		server.settings.idle_suspend_command[0] = '\0';
		tp_idle_reconfigure(&server);
		CHECK(m1->output->enabled && !dark->enabled);
		wlr_output_destroy(added);
		wlr_output_destroy(dark);
		unlink(count);
		unlink(command);
	}

	/* ---- 0.2.1: screens and capture ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("wp_cursor_shape_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("zxdg_output_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(client.has_output_mgmt);
	CHECK(client.has_gamma_control);
	CHECK(client.has_cursor_shape);
	CHECK(client.has_xdg_output);
	/* Ordinary direct same-UID client must NOT see raw-capture globals. */
	CHECK(!client.has_screencopy);
	CHECK(!client.has_image_copy);
	CHECK(!client.has_output_capture_src);
	CHECK(!client.has_toplevel_capture_src);

	/* 1) Authorized capture client via socketpair + tp_security_add_capture_client:
	 *    exercises screencopy, ext-image-copy-capture (output + toplevel),
	 *    unauthorized bind rejection, and automatic revocation on disconnect. */
	{
		struct test_window cw = {0};
		configure_window_app(&client, &cw, "cap-app", "Capture Target");
		for (unsigned int i = 0; i < 200 && !cw.configured; i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		int csv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, csv) == 0);
		struct wl_client *srv_cap = wl_client_create(server.display, csv[0]);
		CHECK(srv_cap != NULL);
		CHECK(tp_security_add_capture_client(&server, srv_cap));
		CHECK(tp_security_allow_capture(&server, srv_cap));

		struct test_client cap = { .shm_fd = -1 };
		cap.display = wl_display_connect_to_fd(csv[1]);
		CHECK(cap.display != NULL);
		if (cap.display) {
			cap.registry = wl_display_get_registry(cap.display);
			wl_registry_add_listener(cap.registry, &registry_listener, &cap);
			for (unsigned int i = 0; i < 20; i++)
				if (!pump(&cap, &server)) break;
			CHECK(cap.has_screencopy && cap.screencopy_mgr != NULL);
			CHECK(cap.has_image_copy && cap.image_copy_mgr != NULL);
			CHECK(cap.has_output_capture_src && cap.output_src_mgr != NULL);
			/* B36: not offered until window capture exists. */
			CHECK(!cap.has_toplevel_capture_src);
			CHECK(cap.screencopy_mgr_name != 0 && cap.output != NULL);

			/* Unauthorized direct client attempting to bind screencopy gets EPROTO. */
			struct test_client rogue_cap = { .shm_fd = -1 };
			rogue_cap.display = wl_display_connect(server.socket);
			CHECK(rogue_cap.display != NULL);
			if (rogue_cap.display) {
				rogue_cap.registry = wl_display_get_registry(rogue_cap.display);
				wl_registry_add_listener(rogue_cap.registry, &registry_listener,
										 &rogue_cap);
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&rogue_cap, &server)) break;
				CHECK(!rogue_cap.has_screencopy);
				struct zwlr_screencopy_manager_v1 *bad_sc = wl_registry_bind(
					rogue_cap.registry, cap.screencopy_mgr_name,
					&zwlr_screencopy_manager_v1_interface, 1);
				(void)bad_sc;
				for (unsigned int i = 0; i < 10; i++)
					if (!pump(&rogue_cap, &server)) break;
				CHECK(wl_display_get_error(rogue_cap.display) == EPROTO);
				wl_display_disconnect(rogue_cap.display);
			}

			/* 1a) zwlr_screencopy_manager_v1 output capture. */
			struct test_screencopy_state scst = {0};
			struct zwlr_screencopy_frame_v1 *scf =
				zwlr_screencopy_manager_v1_capture_output(
					cap.screencopy_mgr, 0, cap.output);
			zwlr_screencopy_frame_v1_add_listener(scf, &sc_frame_listener, &scst);
			for (unsigned int i = 0; i < 30 && !scst.buffer_done; i++)
				if (!pump(&cap, &server)) break;
			CHECK(scst.got_buffer && scst.buffer_done && scst.width > 0 &&
				  scst.height > 0);
			if (scst.buffer_done) {
				struct wl_buffer *scbuf = create_sized_buffer_fmt(
					&cap, (int32_t)scst.width, (int32_t)scst.height,
					scst.format);
				CHECK(scbuf != NULL);
				if (scbuf) {
					zwlr_screencopy_frame_v1_copy(scf, scbuf);
					struct tp_monitor *pm;
					wl_list_for_each(pm, &server.monitors, link)
						wlr_output_schedule_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !scst.ready && !scst.failed; i++) {
						usleep(5000);
						if (!pump(&cap, &server)) break;
					}
					CHECK(scst.ready && !scst.failed);
					wl_buffer_destroy(scbuf);
				}
			}
			zwlr_screencopy_frame_v1_destroy(scf);

			/* 1b) ext-image-copy-capture output capture. */
			struct ext_image_capture_source_v1 *out_src =
				ext_output_image_capture_source_manager_v1_create_source(
					cap.output_src_mgr, cap.output);
			struct ext_image_copy_capture_session_v1 *out_sess =
				ext_image_copy_capture_manager_v1_create_session(
					cap.image_copy_mgr, out_src, 0);
			struct test_icc_session_state osst = {0};
			ext_image_copy_capture_session_v1_add_listener(
				out_sess, &icc_session_listener, &osst);
			for (unsigned int i = 0; i < 30 && !osst.done; i++)
				if (!pump(&cap, &server)) break;
			CHECK(osst.done && !osst.stopped && osst.width > 0 &&
				  osst.height > 0 && osst.has_shm_format);
			if (osst.done && osst.width > 0 && osst.height > 0) {
				struct wl_buffer *obuf = create_sized_buffer_fmt(
					&cap, (int32_t)osst.width, (int32_t)osst.height,
					osst.shm_format);
				CHECK(obuf != NULL);
				if (obuf) {
					struct ext_image_copy_capture_frame_v1 *of =
						ext_image_copy_capture_session_v1_create_frame(out_sess);
					struct test_icc_frame_state ofst = {0};
					ext_image_copy_capture_frame_v1_add_listener(
						of, &icc_frame_listener, &ofst);
					ext_image_copy_capture_frame_v1_attach_buffer(of, obuf);
					ext_image_copy_capture_frame_v1_capture(of);
					struct tp_monitor *pm;
					wl_list_for_each(pm, &server.monitors, link)
						wlr_output_schedule_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !ofst.ready && !ofst.failed; i++) {
						usleep(5000);
						if (!pump(&cap, &server)) break;
					}
					CHECK(ofst.ready && !ofst.failed);
					ext_image_copy_capture_frame_v1_destroy(of);
					wl_buffer_destroy(obuf);
				}
			}
			ext_image_copy_capture_session_v1_destroy(out_sess);
			ext_image_capture_source_v1_destroy(out_src);

			/* 1c) Foreign toplevel capture via wlr_scene nodes was retired
			 * with 0.7.44; output capture above still covers the protocol. */

			/* Unfocused client cursor-shape request must be ignored. */
			if (cap.cursor_shape_mgr && cap.pointer) {
				struct wp_cursor_shape_device_v1 *cdev =
					wp_cursor_shape_manager_v1_get_pointer(
						cap.cursor_shape_mgr, cap.pointer);
				/* First focus client on cw (2x2 surface at c->geom.x,y) and set
				 * pointer shape from client. */
				struct tp_client *fc = tp_focused(&server);
				CHECK(fc != NULL);
				if (fc) {
					tp_cursor_warp(server.cursor, NULL,
									fc->geom.x + 1.0, fc->geom.y + 1.0);
					tp_pointer_refocus_now(&server);
				}
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&client, &server)) goto fail;

				struct wp_cursor_shape_device_v1 *fdev =
					wp_cursor_shape_manager_v1_get_pointer(
						client.cursor_shape_mgr, client.pointer);
				wp_cursor_shape_device_v1_set_shape(
					fdev, client.pointer_enter_serial,
					WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&client, &server)) goto fail;
				CHECK(server.cursor_shape_name &&
					  strcmp(server.cursor_shape_name, "pointer") == 0);

				/* Unfocused cap client cannot override cursor shape. */
				wp_cursor_shape_device_v1_set_shape(
					cdev, 0, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR);
				for (unsigned int i = 0; i < 15; i++)
					if (!pump(&cap, &server)) break;
				CHECK(server.cursor_shape_name &&
					  strcmp(server.cursor_shape_name, "pointer") == 0);

				wp_cursor_shape_device_v1_destroy(fdev);
				wp_cursor_shape_device_v1_destroy(cdev);
			}

			wl_display_disconnect(cap.display);
		}
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(wl_list_empty(&server.capture_clients));

		destroy_window(&cw);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 2) zwlr_output_manager_v1: enumerate heads, test, apply scale, restore. */
	if (client.output_mgr_name) {
		struct zwlr_output_manager_v1 *om = wl_registry_bind(
			client.registry, client.output_mgr_name,
			&zwlr_output_manager_v1_interface, 4);
		struct test_om_state omst = {0};
		zwlr_output_manager_v1_add_listener(om, &om_mgr_listener, &omst);
		for (unsigned int i = 0; i < 20 && !omst.got_done; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(omst.got_done && omst.head_count >= 1);

		/* Test configuration. */
		struct zwlr_output_configuration_v1 *tcfg =
			zwlr_output_manager_v1_create_configuration(om, omst.serial);
		struct test_om_cfg_state tcst = {0};
		zwlr_output_configuration_v1_add_listener(tcfg, &om_cfg_listener, &tcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			struct zwlr_output_configuration_head_v1 *ch =
				zwlr_output_configuration_v1_enable_head(tcfg, omst.heads[i].head);
			if (i == 0)
				zwlr_output_configuration_head_v1_set_scale(
					ch, wl_fixed_from_double(2.0));
		}
		zwlr_output_configuration_v1_test(tcfg);
		for (unsigned int i = 0; i < 20 && !tcst.succeeded && !tcst.failed &&
									 !tcst.cancelled;
			 i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
		zwlr_output_configuration_v1_destroy(tcfg);

		/* Apply configuration: set head 0 scale to 1.5, verify on server. */
		struct zwlr_output_configuration_v1 *acfg =
			zwlr_output_manager_v1_create_configuration(om, omst.serial);
		struct test_om_cfg_state acst = {0};
		zwlr_output_configuration_v1_add_listener(acfg, &om_cfg_listener, &acst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			struct zwlr_output_configuration_head_v1 *ch =
				zwlr_output_configuration_v1_enable_head(acfg, omst.heads[i].head);
			if (i == 0)
				zwlr_output_configuration_head_v1_set_scale(
					ch, wl_fixed_from_double(1.5));
		}
		omst.got_done = false;
		zwlr_output_configuration_v1_apply(acfg);
		for (unsigned int i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
		struct tp_monitor *m0 = tp_monitor_by_name(&server, omst.heads[0].name);
		CHECK(m0 != NULL && m0->output->scale > 1.49f &&
			  m0->output->scale < 1.51f);
		zwlr_output_configuration_v1_destroy(acfg);

		/* Restore head 0 scale to 1.0. */
		struct zwlr_output_configuration_v1 *rcfg =
			zwlr_output_manager_v1_create_configuration(om, omst.serial);
		struct test_om_cfg_state rcst = {0};
		zwlr_output_configuration_v1_add_listener(rcfg, &om_cfg_listener, &rcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			struct zwlr_output_configuration_head_v1 *ch =
				zwlr_output_configuration_v1_enable_head(rcfg, omst.heads[i].head);
			if (i == 0)
				zwlr_output_configuration_head_v1_set_scale(
					ch, wl_fixed_from_double(1.0));
		}
		zwlr_output_configuration_v1_apply(rcfg);
		for (unsigned int i = 0; i < 20 && !rcst.succeeded && !rcst.failed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(rcst.succeeded);
		zwlr_output_configuration_v1_destroy(rcfg);
		/* Protocol disable and re-enable must update logical monitor state. */
		size_t old_head_count = omst.head_count;
		omst.got_done = false;
		struct wlr_output *extra = tp_headless_add_output(headless, 640, 480);
		CHECK(extra != NULL);
		for (unsigned int i = 0; i < 30 && (!omst.got_done || omst.head_count == old_head_count); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(omst.head_count > old_head_count);
		if (extra && omst.head_count > old_head_count) {
			size_t target_index = old_head_count;
			struct tp_monitor *target = tp_monitor_by_name(&server, omst.heads[target_index].name);
			CHECK(target != NULL);
			struct zwlr_output_configuration_v1 *dcfg =
				zwlr_output_manager_v1_create_configuration(om, omst.serial);
			struct test_om_cfg_state dcst = {0};
			zwlr_output_configuration_v1_add_listener(dcfg, &om_cfg_listener, &dcst);
			for (size_t i = 0; i < omst.head_count; i++) {
				if (omst.heads[i].finished) continue;
				if (i == target_index) zwlr_output_configuration_v1_disable_head(dcfg, omst.heads[i].head);
				else zwlr_output_configuration_v1_enable_head(dcfg, omst.heads[i].head);
			}
			omst.got_done = false;
			zwlr_output_configuration_v1_apply(dcfg);
			for (unsigned int i = 0; i < 30 && (!dcst.succeeded || !omst.got_done); i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dcst.succeeded && target && target->disabled);
			zwlr_output_configuration_v1_destroy(dcfg);
			struct zwlr_output_configuration_v1 *ecfg =
				zwlr_output_manager_v1_create_configuration(om, omst.serial);
			struct test_om_cfg_state ecst = {0};
			zwlr_output_configuration_v1_add_listener(ecfg, &om_cfg_listener, &ecst);
			for (size_t i = 0; i < omst.head_count; i++)
				if (!omst.heads[i].finished)
					zwlr_output_configuration_v1_enable_head(ecfg, omst.heads[i].head);
			zwlr_output_configuration_v1_apply(ecfg);
			for (unsigned int i = 0; i < 30 && !ecst.succeeded && !ecst.failed; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(ecst.succeeded && target && !target->disabled);
			zwlr_output_configuration_v1_destroy(ecfg);
			wlr_output_destroy(extra);
		}
		zwlr_output_manager_v1_stop(om);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 3) zwlr_gamma_control_manager_v1: headless output responds cleanly. */
	if (client.gamma_mgr && client.output) {
		struct test_gamma_state gst = {0};
		struct zwlr_gamma_control_v1 *gc =
			zwlr_gamma_control_manager_v1_get_gamma_control(client.gamma_mgr,
															client.output);
		zwlr_gamma_control_v1_add_listener(gc, &gamma_listener, &gst);
		for (unsigned int i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(gst.got_size || gst.failed);
		zwlr_gamma_control_v1_destroy(gc);
	}

	/* 4) zxdg_output_manager_v1: logical geometry and output name. */
	if (client.xdg_output_mgr && client.output) {
		struct test_xdg_out_state xost = {0};
		struct zxdg_output_v1 *xo =
			zxdg_output_manager_v1_get_xdg_output(client.xdg_output_mgr,
												  client.output);
		zxdg_output_v1_add_listener(xo, &xdg_out_listener, &xost);
		for (unsigned int i = 0; i < 20 && !(xost.w > 0 && xost.name[0]); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(xost.w > 0 && xost.h > 0 && xost.name[0] != '\0');
		zxdg_output_v1_destroy(xo);
	}

	/* ---- 0.2.2: text-input, input-method, xdg-activation, primary-selection,
	 *             data-control, xdg-decoration ---- */
	CHECK(client.unclassified_globals == 0);
	CHECK(client.has_text_input && client.text_input_mgr != NULL);
	CHECK(client.has_input_method && client.input_method_mgr != NULL);
	CHECK(client.has_xdg_activation && client.xdg_activation != NULL);
	CHECK(client.has_primary_selection && client.primary_selection_mgr != NULL);
	CHECK(client.has_wlr_data_control && client.wlr_data_control_mgr != NULL);
	CHECK(client.has_ext_data_control && client.ext_data_control_mgr != NULL);
	CHECK(client.has_xdg_decoration && client.xdg_decoration_mgr != NULL);

	/* 1) xdg-decoration: server-side enforced on tiled windows; floating
	 *    windows may use client-side when requested, and returning to tiled
	 *    restores server-side. Create decoration on a fresh toplevel before
	 *    attaching a buffer (per xdg-decoration-unstable-v1 spec). */
	if (client.xdg_decoration_mgr && client.compositor && client.wm_base) {
		struct test_window dwin = { .client = &client };
		dwin.surface = wl_compositor_create_surface(client.compositor);
		dwin.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, dwin.surface);
		xdg_surface_add_listener(dwin.xdg_surface, &surface_listener, &dwin);
		dwin.toplevel = xdg_surface_get_toplevel(dwin.xdg_surface);
		xdg_toplevel_add_listener(dwin.toplevel, &toplevel_listener, &dwin);
		xdg_toplevel_set_app_id(dwin.toplevel, "decor-test");

		struct test_decor_state dst = {0};
		struct zxdg_toplevel_decoration_v1 *dec =
			zxdg_decoration_manager_v1_get_toplevel_decoration(
				client.xdg_decoration_mgr, dwin.toplevel);
		zxdg_toplevel_decoration_v1_add_listener(dec, &decor_listener, &dst);
		zxdg_toplevel_decoration_v1_set_mode(
			dec, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
		wl_surface_commit(dwin.surface);

		for (unsigned int i = 0; i < 20 && (!dwin.configured || dst.configures == 0); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dwin.configured && dst.configures > 0);
		CHECK(dst.mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);

		/* Pump so the mapped toplevel takes focus. */
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *dc = tp_focused(&server);
		CHECK(dc != NULL && dc->toplevel && dc->toplevel->app_id &&
			  strcmp(dc->toplevel->app_id, "decor-test") == 0);
		if (dc) {
			tp_client_set_floating(dc, true);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dst.mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
			wl_surface_commit(dwin.surface);
			for (unsigned int i = 0; i < 10; i++)
				if (!pump(&client, &server)) goto fail;

			tp_client_set_floating(dc, false);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(dst.mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
		}
		zxdg_toplevel_decoration_v1_destroy(dec);
		xdg_toplevel_destroy(dwin.toplevel);
		xdg_surface_destroy(dwin.xdg_surface);
		wl_surface_destroy(dwin.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* 2) xdg-activation: switches tag and focuses target window; ignored while
	 *    session is locked. */
	if (client.xdg_activation && client.windows[0].surface &&
		client.windows[1].surface) {
		struct tp_client *c0 = NULL, *c1 = NULL, *it;
		wl_list_for_each(it, &server.clients, link) {
			if (it->toplevel && it->toplevel->base &&
				it->toplevel->base->surface) {
				if (!c0) c0 = it;
				else if (!c1) c1 = it;
			}
		}
		CHECK(c0 != NULL && c1 != NULL);
		if (c0 && c1) {
			tp_client_set_tags(c0, tp_tag_mask(1));
			tp_client_set_tags(c1, tp_tag_mask(8));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&server, c0);
			CHECK(tp_focused(&server) == c0);

			struct wl_surface *target_surf =
				(c1->toplevel->base->surface->resource &&
				 c1 == tp_focused(&server))
					? client.windows[0].surface
					: (wl_resource_get_id(c1->toplevel->base->surface->resource) ==
					   wl_proxy_get_id((struct wl_proxy *)client.windows[1].surface)
						   ? client.windows[1].surface
						   : client.windows[0].surface);
			/* B33: a token with no input event behind it does not move
			 * focus. */
			struct xdg_activation_token_v1 *bare =
				xdg_activation_v1_get_activation_token(client.xdg_activation);
			struct test_act_token_state bst = {0};
			xdg_activation_token_v1_add_listener(bare, &act_token_listener,
				&bst);
			xdg_activation_token_v1_commit(bare);
			for (unsigned int i = 0; i < 20 && !bst.done; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(bst.done && bst.token[0] != '\0');
			xdg_activation_v1_activate(client.xdg_activation, bst.token,
									   target_surf);
			for (unsigned int i = 0; i < 5; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(tp_focused(&server) == c0);
			xdg_activation_token_v1_destroy(bare);

			/* A token from an input serial on the seat does. */
			struct xdg_activation_token_v1 *tok =
				xdg_activation_v1_get_activation_token(client.xdg_activation);
			struct test_act_token_state ast = {0};
			xdg_activation_token_v1_add_listener(tok, &act_token_listener, &ast);
			CHECK(client.keyboard_enter_serial != 0);
			xdg_activation_token_v1_set_serial(tok, client.keyboard_enter_serial,
				client.seat);
			xdg_activation_token_v1_commit(tok);
			for (unsigned int i = 0; i < 20 && !ast.done; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(ast.done && ast.token[0] != '\0');
			xdg_activation_v1_activate(client.xdg_activation, ast.token,
									   target_surf);
			for (unsigned int i = 0; i < 20 && tp_focused(&server) != c1; i++)
				if (!pump(&client, &server)) goto fail;
			CHECK(tp_focused(&server) == c1);
			CHECK(tp_tagview_current(&c1->mon->view) == tp_tag_mask(8));
			xdg_activation_token_v1_destroy(tok);

			/* Restore both windows to tag 1 and focus c0. */
			tp_client_set_tags(c1, tp_tag_mask(1));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&server, c0);
		}
	}

	/* 3) data-control (wlr + ext) and primary-selection: setting clipboard and
	 *    primary selection via zwlr_data_control_v1 is observed by
	 *    ext_data_control_v1. */
	if (client.wlr_data_control_mgr && client.ext_data_control_mgr &&
		client.seat) {
		struct test_ext_dc_state dcst = {0};
		struct ext_data_control_device_v1 *ext_dev =
			ext_data_control_manager_v1_get_data_device(
				client.ext_data_control_mgr, client.seat);
		ext_data_control_device_v1_add_listener(ext_dev, &ext_dc_dev_listener,
												&dcst);
		struct zwlr_data_control_device_v1 *wlr_dev =
			zwlr_data_control_manager_v1_get_data_device(
				client.wlr_data_control_mgr, client.seat);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		struct zwlr_data_control_source_v1 *src =
			zwlr_data_control_manager_v1_create_data_source(
				client.wlr_data_control_mgr);
		zwlr_data_control_source_v1_add_listener(src, &wlr_dc_src_listener, NULL);
		zwlr_data_control_source_v1_offer(src, "text/plain");
		zwlr_data_control_device_v1_set_selection(wlr_dev, src);
		for (unsigned int i = 0; i < 20 && !dcst.got_sel; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dcst.got_sel && strcmp(dcst.last_mime, "text/plain") == 0);

		struct zwlr_data_control_source_v1 *psrc =
			zwlr_data_control_manager_v1_create_data_source(
				client.wlr_data_control_mgr);
		zwlr_data_control_source_v1_add_listener(psrc, &wlr_dc_src_listener, NULL);
		zwlr_data_control_source_v1_offer(psrc, "text/plain;charset=utf-8");
		zwlr_data_control_device_v1_set_primary_selection(wlr_dev, psrc);
		for (unsigned int i = 0; i < 20 && !dcst.got_prim; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(dcst.got_prim &&
			  strcmp(dcst.last_mime, "text/plain;charset=utf-8") == 0);

		zwlr_data_control_device_v1_set_selection(wlr_dev, NULL);
		zwlr_data_control_device_v1_set_primary_selection(wlr_dev, NULL);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		if (dcst.sel_offer) ext_data_control_offer_v1_destroy(dcst.sel_offer);
		if (dcst.prim_offer) ext_data_control_offer_v1_destroy(dcst.prim_offer);
		zwlr_data_control_source_v1_destroy(src);
		zwlr_data_control_source_v1_destroy(psrc);
		zwlr_data_control_device_v1_destroy(wlr_dev);
		ext_data_control_device_v1_destroy(ext_dev);
	}

	/* 4) text-input-v3 + input-method-v2 relay + session-lock isolation
	 *    (tam-hide): IME receives activate/surrounding_text, relays preedit
	 *    and commit_string, grabs keys when unlocked, and is deactivated &
	 *    bypassed while locked so keys reach the lock surface instead. */
	if (client.text_input_mgr && client.input_method_mgr && client.seat) {
		struct test_im_state imst = {0};
		struct zwp_input_method_v2 *im =
			zwp_input_method_manager_v2_get_input_method(
				client.input_method_mgr, client.seat);
		zwp_input_method_v2_add_listener(im, &im_listener, &imst);

		struct test_ti_state tist = {0};
		struct zwp_text_input_v3 *ti =
			zwp_text_input_manager_v3_get_text_input(
				client.text_input_mgr, client.seat);
		zwp_text_input_v3_add_listener(ti, &ti_listener, &tist);

		for (unsigned int i = 0; i < 20 && !tist.entered; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tist.entered != NULL);

		zwp_text_input_v3_enable(ti);
		zwp_text_input_v3_set_surrounding_text(ti, "hello", 5, 5);
		zwp_text_input_v3_commit(ti);
		for (unsigned int i = 0; i < 20 && (!imst.active || imst.surrounding[0] == '\0'); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(imst.active);
		CHECK(strcmp(imst.surrounding, "hello") == 0);

		zwp_input_method_v2_set_preedit_string(im, "nihao", 0, 5);
		zwp_input_method_v2_commit_string(im, "ok");
		zwp_input_method_v2_commit(im, imst.dones);
		for (unsigned int i = 0; i < 20 && tist.commit[0] == '\0'; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(strcmp(tist.preedit, "nihao") == 0);
		CHECK(strcmp(tist.commit, "ok") == 0);

		/* Keyboard grab forwards keys to IME when unlocked. */
		struct test_im_grab_state gst = {0};
		struct zwp_input_method_keyboard_grab_v2 *grab =
			zwp_input_method_v2_grab_keyboard(im);
		zwp_input_method_keyboard_grab_v2_add_listener(
			grab, &im_grab_listener, &gst);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;

		unsigned int client_keys_before = client.key_events;
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		send_key(&keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 401);
		for (unsigned int i = 0; i < 15 && gst.key_events < 2; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(gst.key_events >= 2 && gst.last_key == KEY_A);
		CHECK(client.key_events == client_keys_before);

		/* Lock session (tam-hide scenario): IME must deactivate, text-input
		 * must leave, and keys must bypass IME grab and reach the lock surface. */
		int lsv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
		struct wl_client *lcl = wl_client_create(server.display, lsv[0]);
		CHECK(lcl != NULL);
		tp_security_set_locker_client(&server, lcl);
		struct test_client lc = { .shm_fd = -1 };
		lc.display = wl_display_connect_to_fd(lsv[1]);
		CHECK(lc.display != NULL);
		if (lc.display) {
			lc.registry = wl_display_get_registry(lc.display);
			wl_registry_add_listener(lc.registry, &registry_listener, &lc);
			for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm || !lc.keyboard); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(lc.lock_mgr != NULL);
			struct test_lock_state lst = {0};
			struct ext_session_lock_v1 *lock =
				ext_session_lock_manager_v1_lock(lc.lock_mgr);
			ext_session_lock_v1_add_listener(lock, &lock_listener, &lst);
			struct wl_surface *lsurf_wl =
				wl_compositor_create_surface(lc.compositor);
			struct test_lock_surf_state lss = {
				.client = &lc, .surface = lsurf_wl
			};
			struct ext_session_lock_surface_v1 *lsurf =
				ext_session_lock_v1_get_lock_surface(lock, lsurf_wl, lc.output);
			ext_session_lock_surface_v1_add_listener(lsurf, &lock_surf_listener, &lss);
			for (unsigned int i = 0; i < 30 && (!lst.locked || !lss.configured ||
				 lc.keyboard_focus != lsurf_wl || imst.active || tist.entered); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(server.locked);
			CHECK(lc.keyboard_focus == lsurf_wl);
			CHECK(!imst.active);
			CHECK(tist.entered == NULL);

			/* Key press while locked must go to lock surface, NOT IME grab. */
			unsigned int im_keys_before = gst.key_events;
			unsigned int lc_keys_before = lc.key_events;
			send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
			send_key(&keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
			for (unsigned int i = 0; i < 15 && lc.key_events == lc_keys_before; i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(lc.key_events > lc_keys_before);
			CHECK(gst.key_events == im_keys_before);

			/* xdg-activation while locked must be ignored. */
			if (client.xdg_activation && client.windows[0].surface) {
				struct xdg_activation_token_v1 *ltok =
					xdg_activation_v1_get_activation_token(client.xdg_activation);
				struct test_act_token_state last = {0};
				xdg_activation_token_v1_add_listener(ltok, &act_token_listener, &last);
				xdg_activation_token_v1_commit(ltok);
				for (unsigned int i = 0; i < 15 && !last.done; i++)
					pump(&client, &server);
				xdg_activation_v1_activate(client.xdg_activation, last.token,
										   client.windows[0].surface);
				for (unsigned int i = 0; i < 10; i++) {
					pump(&client, &server);
					pump(&lc, &server);
				}
				CHECK(server.locked);
				CHECK(lc.keyboard_focus == lsurf_wl);
				xdg_activation_token_v1_destroy(ltok);
			}

			ext_session_lock_surface_v1_destroy(lsurf);
			wl_surface_destroy(lsurf_wl);
			ext_session_lock_v1_unlock_and_destroy(lock);
			for (unsigned int i = 0; i < 20 && (server.locked || !tist.entered); i++) {
				pump(&lc, &server);
				pump(&client, &server);
			}
			CHECK(!server.locked);
			CHECK(tist.entered != NULL);
			wl_display_disconnect(lc.display);
		}
		tp_security_set_locker_client(&server, NULL);

		zwp_input_method_keyboard_grab_v2_release(grab);
		zwp_text_input_v3_destroy(ti);
		zwp_input_method_v2_destroy(im);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
	}

	/* ---- 0.2.3: IPC socket, queries, dispatch, lock gate, reload, subscribe ---- */
	char ipc_sock_path[256] = {0};
	{
		const char *env_ipc = getenv("TAM_PANE_SOCKET");
		CHECK(env_ipc && *env_ipc);
		CHECK(tp_ipc_socket_path(ipc_sock_path, sizeof(ipc_sock_path),
								 getenv("XDG_RUNTIME_DIR"), server.socket));
		CHECK(env_ipc && strcmp(env_ipc, ipc_sock_path) == 0);

		struct stat st;
		CHECK(stat(ipc_sock_path, &st) == 0);
		CHECK(S_ISSOCK(st.st_mode));
		CHECK((st.st_mode & 0777) == 0600);

		char rep[8192];
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "OK\nversion\tversion=" TP_VERSION "\tsocket=") !=
			  NULL);
		CHECK(strstr(rep, "\nEND\n") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "monitor\tname=HEADLESS-1\t") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "focused\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);
		CHECK(strstr(rep, "\tfocused=1\t") != NULL);

		struct tp_client *target = tp_focused(&server);
		CHECK(target != NULL);
		if (target) {
			char dispatch[100];
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+Shift+v\n",
					 (unsigned long long)target->id);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\n", 3) == 0);
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+v\n",
					 (unsigned long long)(target->id + 1));
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strstr(rep, "ERR focused window changed") != NULL);
		}

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "tags\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "tag\tmonitor=HEADLESS-1\t") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "cursor\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "cursor\tx=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "binds\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "bind\tmods=") != NULL);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock /usr/bin/true\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "lock takes no arguments") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "no locker configured") != NULL);

		snprintf(server.settings.locker, sizeof(server.settings.locker),
				 "/usr/bin/true");
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);
		server.settings.locker[0] = '\0';
		for (unsigned int i = 0; i < 20 && server.locker_client; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(server.locker_client == NULL);

		/* Unknown command & bad dispatch return ERR */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "bogus\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 99\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);

		/* Subscribe without Lua hooks: must receive tag.change via IPC */
		int sfd = ipc_test_connect(ipc_sock_path);
		CHECK(sfd >= 0);
		if (sfd >= 0) {
			const char *sub_cmd = "subscribe tag.change window.focus\n";
			CHECK(write(sfd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			char sbuf[4096] = {0};
			size_t slen = 0;
			for (unsigned int i = 0; i < 20 && !strstr(sbuf, "OK\n"); i++) {
				pump(&client, &server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strncmp(sbuf, "OK\n", 3) == 0);
			CHECK(tp_ipc_has_subscribers(&server, TP_EVENT_TAG_CHANGE));

			/* Focus HEADLESS-1 explicitly, switch to a different tag, and
			 * verify subscriber receives tag.change for HEADLESS-1. */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch monitor focus HEADLESS-1\n", rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			tp_tags_t cur_t = tp_tagview_current(&server.selmon->view);
			unsigned int next_tag = (cur_t == tp_tag_mask(2)) ? 3 : 2;
			char dcmd[64], want_ev[128];
			snprintf(dcmd, sizeof(dcmd), "dispatch tag view %u\n", next_tag);
			snprintf(want_ev, sizeof(want_ev),
					 "event\ttag.change\tmonitor=HEADLESS-1\ttags=%u\t",
					 tp_tag_mask(next_tag));
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, dcmd, rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);

			for (unsigned int i = 0; i < 30 && !strstr(sbuf, want_ev); i++) {
				pump(&client, &server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strstr(sbuf, want_ev) != NULL);

			/* Switch back to tag 1 */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch tag view 1\n", rep, sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			close(sfd);
			for (unsigned int i = 0; i < 10; i++)
				pump(&client, &server);
			CHECK(!tp_ipc_has_subscribers(&server, TP_EVENT_TAG_CHANGE));
		}

		/* Lock gate: dispatch refused while locked; queries and reload allowed */
		server.locked = true;
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 3\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "ERR session is locked") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);

		/* Live reload over IPC (allowed while locked): valid then broken */
		FILE *f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = 14 }\n", f);
			fclose(f);
		}
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strcmp(rep, "OK\nEND\n") == 0);
		CHECK(server.settings.gap_inner == 14);

		f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = \n", f);
			fclose(f);
		}
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(server.settings.gap_inner == 14);
		server.locked = false;

		/* Oversized request line rejected cleanly */
		char big[TP_IPC_MAX_LINE + 32];
		memset(big, 'x', sizeof(big) - 2);
		big[sizeof(big) - 2] = '\n';
		big[sizeof(big) - 1] = '\0';
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, big, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
	}

	/* ---- 0.2.4 (R1 finding 15): deferred per-monitor arrange on idle ---- */
	{
		struct tp_client *fc = NULL, *candidate;
		wl_list_for_each(candidate, &server.focus_stack, flink) {
			if (candidate->mon && !candidate->floating && !candidate->fullscreen &&
				!candidate->scratchpad && candidate->tags) {
				fc = candidate;
				break;
			}
		}
		struct tp_monitor *m = fc ? fc->mon : NULL;
		if (m) {
			tp_monitor_focus(&server, m);
			CHECK(tp_desktop_select(m, tp_tags_first(fc->tags), false));
			tp_focus(&server, fc);
		}
		CHECK(m != NULL && fc != NULL && !fc->floating && !fc->fullscreen);
		if (m && fc && !fc->floating && !fc->fullscreen) {
			/* 1) Back-to-back tp_arrange(m) calls coalesce into 1 idle pass,
			 *    leaving clean monitors untouched. */
			tp_server_dispatch(&server, 0);
			struct wlr_output *extra_out =
				tp_headless_add_output(headless, 640, 480);
			CHECK(extra_out != NULL);
			tp_server_dispatch(&server, 0);
			struct tp_monitor *m_clean = extra_out ? extra_out->data : NULL;
			CHECK(m_clean != NULL && m_clean != m);

			uint64_t cnt_m = m->arrange_count;
			uint64_t cnt_clean = m_clean ? m_clean->arrange_count : 0;
			int32_t saved_outer = server.settings.gap_outer;
			int32_t before_x = fc->geom.x;

			server.settings.gap_outer = saved_outer + 10;
			tp_arrange(m);
			tp_arrange(m);
			tp_arrange(m);
			/* Deferred: layout must not run eagerly before idle. */
			CHECK(m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m);
			CHECK(fc->geom.x == before_x);
			tp_server_dispatch(&server, 0);
			CHECK(!m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m + 1);
			if (m_clean)
				CHECK(m_clean->arrange_count == cnt_clean);
			CHECK(fc->geom.x == before_x + 10);

			/* 2) Rapid tiled pointer resize motions coalesce into 1 pass. */
			struct tp_client *peer = NULL, *it;
			wl_list_for_each(it, &server.clients, link) {
				if (it != fc && it->mapped) {
					peer = it;
					break;
				}
			}
			if (peer) {
				if (peer->mon != m)
					tp_client_set_monitor(peer, m, false);
				if (peer->floating)
					tp_client_set_floating(peer, false);
				if (peer->fullscreen)
					tp_client_set_fullscreen(peer, false);
				tp_client_set_tags(peer, tp_tagview_current(&m->view));
				tp_server_dispatch(&server, 0);
				int32_t w_before = fc->geom.w;
				uint64_t cnt_drag = m->arrange_count;
				tp_cursor_warp(server.cursor, &pointer.base,
					fc->geom.x + 1.0, fc->geom.y + 1.0);
				emit_motion(&server, &pointer, 0, 0, 900);
				send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 901);
				emit_button(&server, &pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_PRESSED, 902);
				CHECK(server.grab.mode == TP_GRAB_RESIZE && server.grab.tiled);
				for (int step = 1; step <= 5; step++)
					emit_motion(&server, &pointer, 8.0, 0.0, 902 + step);
				CHECK(m->arrange_count == cnt_drag);
				tp_server_dispatch(&server, 0);
				CHECK(m->arrange_count == cnt_drag + 1);
				CHECK(fc->geom.w != w_before);
				emit_button(&server, &pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_RELEASED, 910);
				send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 911);
				CHECK(server.grab.mode == TP_GRAB_NONE);
			}

			/* 3) Cross-monitor move marks both dirty and runs 1 pass each. */
			if (m_clean) {
				uint64_t c_old = m->arrange_count;
				uint64_t c_new = m_clean->arrange_count;
				tp_client_set_monitor(fc, m_clean, false);
				CHECK(m->arrange_dirty && m_clean->arrange_dirty);
				CHECK(m->arrange_count == c_old && m_clean->arrange_count == c_new);
				tp_server_dispatch(&server, 0);
				CHECK(m->arrange_count == c_old + 1);
				CHECK(m_clean->arrange_count == c_new + 1);
				CHECK(fc->geom.x >= m_clean->usable.x);

				/* Move back to m, then mark m_clean dirty and destroy it
				 * before idle: idle must skip freed monitor cleanly. */
				tp_client_set_monitor(fc, m, false);
				tp_server_dispatch(&server, 0);
				tp_arrange(m_clean);
				CHECK(m_clean->arrange_dirty);
				wlr_output_destroy(extra_out);
				tp_server_dispatch(&server, 0);
			}

			/* 4) IPC windows query flushes pending dirty arrange. */
			server.settings.gap_outer = saved_outer;
			tp_arrange(m);
			CHECK(m->arrange_dirty);
			if (ipc_sock_path[0]) {
				char rep[4096];
				char want_x[64];
				snprintf(want_x, sizeof(want_x), "\tx=%d\t", before_x);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"windows\n", rep, sizeof(rep)));
				CHECK(!m->arrange_dirty);
				CHECK(strstr(rep, want_x) != NULL);
			} else {
				tp_server_dispatch(&server, 0);
			}
			CHECK(fc->geom.x == before_x);

			/* ---- 0.2.5: master-stack, scroller, monocle & scratchpad ---- */
			if (peer) {
				struct tp_action a = {0};

				/* Switch to master-stack and check IPC monitors reports it. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MASTER;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MASTER);
				if (ipc_sock_path[0]) {
					char rep[4096];
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tlayout=master\tdpms=1\tdescription=") != NULL);

					/* 0.2.7: keyboards query and dispatch dpms off/on. */
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"keyboards\n", rep, sizeof(rep)));
					CHECK(strncmp(rep, "OK\n", 3) == 0);
					CHECK(strstr(rep, "keyboard\tname=") != NULL);
					CHECK(strstr(rep, "\tactive_keymap=") != NULL);

					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"dispatch dpms off HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=0\t") != NULL);

					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"dispatch dpms on HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=1\t") != NULL);
				}
				/* Resize master wider and verify geometry updates. */
				int32_t mw_before = fc->geom.w;
				a.kind = TP_ACT_RESIZE;
				a.dir = TP_DIR_RIGHT;
				a.step = 60;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(fc->geom.w != mw_before);

				/* Switch to scroller: columns sit side by side; focusing
				 * another window scrolls / keeps it visible. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_SCROLLER;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_SCROLLER);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Switch to monocle: only the focused tiled window is enabled
				 * in the scene, filling usable minus outer gap; cycling focus
				 * flips which window is enabled. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MONOCLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);
				tp_focus(&server, fc);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_scene_is_enabled(fc) && !tp_client_scene_is_enabled(peer));
				tp_focus(&server, peer);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_scene_is_enabled(peer) && !tp_client_scene_is_enabled(fc));

				/* Per-tag independence: tag 2 keeps its own layout (dwindle). */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);

				/* Cycle back to dwindle. */
				a.kind = TP_ACT_LAYOUT_CYCLE;
				a.dir = 1;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Scratchpad: move focused window (peer) to scratchpad ->
				 * hidden & floating; toggle shows it and focuses it; tag
				 * switch keeps it visible; toggle again hides it; release
				 * returns it to normal tag management. */
				tp_focus(&server, peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(peer->scratchpad && !peer->scratchpad_visible &&
					  peer->floating);
				CHECK(!tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&server) == fc);

				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(peer->scratchpad && peer->scratchpad_visible);
				CHECK(tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&server) == peer);
				if (ipc_sock_path[0]) {
					char rep[4096];
					CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
											"focused\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tscratchpad=1\t") != NULL);
				}

				/* Switching tags keeps shown scratchpad visible. */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_client_visible(peer) && tp_client_scene_is_enabled(peer));
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);

				/* Toggle off hides it again. */
				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(!peer->scratchpad_visible && !tp_client_scene_is_enabled(peer));

				/* Toggle back on and release via scratchpad move. */
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(tp_focused(&server) == peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&server, &a);
				tp_server_dispatch(&server, 0);
				CHECK(!peer->scratchpad && !peer->scratchpad_visible);
			}
		}
	}

	/* 0.7.42: XWayland retired; shell global unknown, IPC display empty. */
	CHECK(tp_security_classify_global("xwayland_shell_v1") ==
		  TP_GLOBAL_UNKNOWN);
	if (ipc_sock_path[0]) {
		char rep[4096];
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tdisplay=\n") != NULL);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\txwayland=0\t") != NULL);
	}

	/* ---- Renderer-loss recovery (R1 finding 11, 0.2.10) ---- */
	{
		struct wlr_renderer *r0 = server.renderer;
		struct wlr_allocator *a0 = server.allocator;
		CHECK(r0 != NULL && a0 != NULL);
		CHECK(server.renderer_recoveries == 0);

		wl_signal_emit_mutable(&server.renderer->events.lost, NULL);
		tp_server_dispatch(&server, 0);
		CHECK(server.renderer_recoveries == 1);
		CHECK(server.renderer != NULL && server.renderer != r0);
		CHECK(server.allocator != NULL && server.allocator != a0);
		CHECK(server.renderer_lost.notify != NULL);
		struct tp_monitor *rm;
		wl_list_for_each(rm, &server.monitors, link) {
			CHECK(rm->output->renderer == server.renderer);
			CHECK(rm->output->allocator == server.allocator);
		}

		/* Second back-to-back reset verifies listener re-arming. */
		struct wlr_renderer *r1 = server.renderer;
		struct wlr_allocator *a1 = server.allocator;
		wl_signal_emit_mutable(&server.renderer->events.lost, NULL);
		tp_server_dispatch(&server, 0);
		CHECK(server.renderer_recoveries == 2);
		CHECK(server.renderer != NULL && server.renderer != r1);
		CHECK(server.allocator != NULL && server.allocator != a1);
		wl_list_for_each(rm, &server.monitors, link) {
			CHECK(rm->output->renderer == server.renderer);
			CHECK(rm->output->allocator == server.allocator);
		}
	}

	/* Focus decorations are checked after the layout fixtures. */
	{
		server.settings.border_width = 3;
		struct test_window first = {0}, second = {0};
		configure_window_app(&client, &first, "border-first", "Border first");
		for (unsigned int i = 0; i < 30; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *first_client = tp_focused(&server);
		configure_window_app(&client, &second, "border-second", "Border second");
		for (unsigned int i = 0; i < 30; i++)
			if (!pump(&client, &server)) goto fail;
		struct tp_client *second_client = tp_focused(&server);
		CHECK(first_client && second_client && first_client != second_client);
		if (first_client && second_client && first_client != second_client) {
			struct tp_rect first_content = first_client->content_geom;
			struct tp_rect second_content = second_client->content_geom;
			CHECK(tp_client_border_is_enabled(second_client, 0));
			{
				float col[4];
				int bw = 0, bh = 0;
				tp_client_border_color(second_client, 0, col);
				if (second_client->tp_border[0])
					tp_scene_node_wh(second_client->tp_border[0], &bw, &bh);
				CHECK(bh == 3 && bw == second_client->geom.w);
				CHECK(col[0] == 0.0f && col[1] == 1.0f && col[2] == 0.0f &&
					  col[3] == 1.0f);
			}
			CHECK(second_content.w == second_client->geom.w - 6);
			double x = server.cursor->x, y = server.cursor->y;
			char rep[256];
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
					"dispatch focus_app border-first\n", rep, sizeof(rep)));
			CHECK(tp_focused(&server) == first_client);
			CHECK(server.cursor->x == x && server.cursor->y == y);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			CHECK(!tp_client_border_is_enabled(second_client, 0));
			CHECK(first_client->content_geom.w == first_content.w &&
				  first_client->content_geom.h == first_content.h);
			CHECK(second_client->content_geom.w == second_content.w &&
				  second_client->content_geom.h == second_content.h);
			tp_client_set_fullscreen(first_client, true);
			tp_arrange_flush(&server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
			tp_client_set_fullscreen(first_client, false);
			tp_arrange_flush(&server);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			server.settings.border_width = 0;
			tp_arrange_all(&server);
			tp_arrange_flush(&server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
		}
		destroy_window(&first);
		destroy_window(&second);
	}

	/* ---- 0.2.16: lock_state/events, DPMS-while-locked, gamma, freeze, pixel ---- */
	{
		char rep[512];
		/* 1. Native gamma query, dispatch, and gamma.change event */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"gamma\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

		int sub_fd = ipc_test_connect(ipc_sock_path);
		CHECK(sub_fd >= 0);
		if (sub_fd >= 0) {
			const char *sub_cmd =
				"subscribe session.lock session.unlock gamma.change\n";
			CHECK(write(sub_fd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			for (unsigned int i = 0; i < 10; i++)
				tp_server_dispatch(&server, 5);
			char sbuf[1024] = {0};
			ssize_t sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
			CHECK(sn > 0 && strncmp(sbuf, "OK\n", 3) == 0);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch gamma 4000\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=4000\tenabled=1\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=4000\tenabled=1\n") != NULL);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"dispatch gamma reset\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=6500\tenabled=0\n") != NULL);

			/* 2. Pixel sampling & native screen freeze */
			static const float color_a[4] = {
				51.0f / 255.0f, 102.0f / 255.0f, 153.0f / 255.0f, 1.0f
			};
			static const float color_b[4] = {
				170.0f / 255.0f, 34.0f / 255.0f, 17.0f / 255.0f, 1.0f
			};
			struct tp_scene_node *swatch_root = tp_scene_tree_anchor(&server,
				TP_LAYER_TILE, TP_SCENE_ANCHOR_AFTER);
			struct tp_scene_node *swatch = swatch_root
				? tp_scene_rect_create(swatch_root, 100, 100, color_a)
				: NULL;
			CHECK(swatch != NULL);
			if (swatch) {
				tp_scene_node_set_position(swatch, 0, 0, NULL, NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=51\tg=102\tb=153\thex=#336699\n") != NULL);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=0\n") != NULL);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=1\n") != NULL);

				/* Mutate underlying scene while frozen: pixel still reads frozen frame! */
				tp_scene_rect_set_color(swatch, color_b);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "hex=#336699\n") != NULL);

				/* Unfreeze: live scene color #aa2211 is visible again. */
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze off\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=170\tg=34\tb=17\thex=#aa2211\n") != NULL);

				/* Re-freeze to verify locking auto-unfreezes. */
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(server.frozen);
			}

			/* 3. lock_state query, session.lock/unlock events, DPMS-while-locked */
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"lock_state\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);

			int lsv[2];
			CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
			struct wl_client *lcl = wl_client_create(server.display, lsv[0]);
			CHECK(lcl != NULL);
			tp_security_set_locker_client(&server, lcl);
			struct test_client lc = {.shm_fd = -1};
			lc.display = wl_display_connect_to_fd(lsv[1]);
			CHECK(lc.display != NULL);
			if (lc.display) {
				lc.registry = wl_display_get_registry(lc.display);
				wl_registry_add_listener(lc.registry, &registry_listener, &lc);
				for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm); i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(lc.lock_mgr != NULL);
				struct test_lock_state lst = {0};
				struct ext_session_lock_v1 *lock =
					ext_session_lock_manager_v1_lock(lc.lock_mgr);
				ext_session_lock_v1_add_listener(lock, &lock_listener, &lst);
				struct wl_surface *lsurf_wl =
					wl_compositor_create_surface(lc.compositor);
				struct test_lock_surf_state lss = {
					.client = &lc, .surface = lsurf_wl
				};
				struct ext_session_lock_surface_v1 *lsurf =
					ext_session_lock_v1_get_lock_surface(lock, lsurf_wl, lc.output);
				ext_session_lock_surface_v1_add_listener(lsurf, &lock_surf_listener, &lss);
				for (unsigned int i = 0;
					 i < 30 && (!lst.locked || !lss.configured ||
								tp_session_lock_mapped_surface_count(&server) == 0);
					 i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(server.locked);
				CHECK(!server.frozen); /* auto-unfrozen on lock */

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=1\tactive=1\tlocker_running=1\tsurfaces=1\toutputs=") != NULL);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.lock\tlocked=1\n") != NULL);

				/* DPMS is allowed while locked; close/freeze/pixel are refused. */
				struct tp_monitor *m0 =
					wl_container_of(server.monitors.next, m0, link);
				char dpms_cmd[128];
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms off %s\n",
						 m0->output->name);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(!m0->output->enabled);
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms on %s\n",
						 m0->output->name);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(m0->output->enabled);

				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch close\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);

				ext_session_lock_surface_v1_destroy(lsurf);
				wl_surface_destroy(lsurf_wl);
				ext_session_lock_v1_unlock_and_destroy(lock);
				for (unsigned int i = 0; i < 20 && server.locked; i++) {
					pump(&lc, &server);
					pump(&client, &server);
				}
				CHECK(!server.locked);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.unlock\tlocked=0\n") != NULL);

				wl_display_disconnect(lc.display);
				for (unsigned int i = 0; i < 10; i++)
					tp_server_dispatch(&server, 5);
				CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);
			}
			if (swatch_root)
				tp_scene_node_destroy(swatch_root);
			close(sub_fd);
		}
	}

	/* ---- 0.2.17: monitor enable/disable, devices IPC, window targeting/pin,
	 *      and themeable focused/unfocused borders ---- */
	{
		char rep[4096];

		/* 1. devices IPC lists input devices arriving via backend->events.new_input */
		{
			struct wlr_pointer tp_dev = {0};
			wlr_pointer_init(&tp_dev, &pointer_impl, "SynPS/2 Synaptics TouchPad");
			wl_signal_emit_mutable(&tp_backend_registry_primary_wlr(&server.backends)->events.new_input,
								   &tp_dev.base);

			struct wlr_input_device touch_dev = {
				.type = WLR_INPUT_DEVICE_TOUCH,
				.name = "ELAN Touchscreen",
			};
			wl_signal_init(&touch_dev.events.destroy);
			wl_signal_emit_mutable(&tp_backend_registry_primary_wlr(&server.backends)->events.new_input,
								   &touch_dev);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "device\ttype=pointer\tname=SynPS/2 Synaptics TouchPad\n") != NULL);
			CHECK(strstr(rep, "device\ttype=touch\tname=ELAN Touchscreen\n") != NULL);

			wl_signal_emit_mutable(&touch_dev.events.destroy, &touch_dev);
			wlr_pointer_finish(&tp_dev);

			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "SynPS/2 Synaptics TouchPad") == NULL);
			CHECK(strstr(rep, "ELAN Touchscreen") == NULL);
		}

		/* 2. Monitor enable/disable with window displacement & reclamation */
		struct wlr_output *out_d =
			tp_headless_add_output(headless, 800, 600);
		CHECK(out_d != NULL);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		struct tp_monitor *md = tp_monitor_by_name(&server, out_d->name);
		CHECK(md != NULL && !md->disabled);

		struct tp_monitor *m0 =
			wl_container_of(server.monitors.next, m0, link);
		tp_monitor_focus(&server, md);
		size_t n_before = wl_list_length(&server.clients);
		struct test_window wd = {0};
		wd.client = &client;
		configure_window(&client, &wd, "win-d");
		for (unsigned int i = 0; i < 40 && (size_t)wl_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cd = tp_focused(&server);
		CHECK(cd != NULL && cd->mon == md);

		char cmd[128];
		snprintf(cmd, sizeof(cmd), "dispatch monitor disable %s\n",
				 out_d->name);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(md->disabled && !out_d->enabled);
		CHECK(server.selmon == m0);
		CHECK(cd && cd->mon == m0 && cd->home_output &&
			  strcmp(cd->home_output, out_d->name) == 0);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tenabled=0\n") != NULL);
		CHECK(strstr(rep, "\tenabled=1\n") != NULL);

		snprintf(cmd, sizeof(cmd), "dispatch monitor enable %s\n", out_d->name);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(!md->disabled && out_d->enabled);
		CHECK(cd && cd->mon == md && cd->home_output == NULL);

		/* Clean up extra output and its window */
		destroy_window(&wd);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		wlr_output_destroy(out_d);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);

		/* 3. Pin, float, resize_exact, move_exact, center, raise, close by ID */
		tp_monitor_focus(&server, m0);
		n_before = wl_list_length(&server.clients);
		struct test_window wa = {0};
		wa.client = &client;
		configure_window(&client, &wa, "win-a");
		for (unsigned int i = 0; i < 40 && (size_t)wl_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *ca = tp_focused(&server);
		CHECK(ca != NULL);
		uint64_t id_a = ca ? ca->id : 0;

		n_before = wl_list_length(&server.clients);
		struct test_window wb = {0};
		wb.client = &client;
		configure_window(&client, &wb, "win-b");
		for (unsigned int i = 0; i < 40 && (size_t)wl_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cb = tp_focused(&server);
		CHECK(cb != NULL && cb != ca);

		/* Pin non-focused window ca by ID */
		snprintf(cmd, sizeof(cmd), "dispatch pin on 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->floating && ca->pinned);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tpinned=1\t") != NULL);

		/* Switch this output to tag 2. Pinned ca stays visible here. */
		struct tp_monitor *pin_output = server.selmon;
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 2\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&server);
		CHECK(tp_client_visible(ca));
		CHECK(!tp_client_visible_on(cb, pin_output));

		/* resize_exact, move_exact, center, raise by ID */
		snprintf(cmd, sizeof(cmd), "dispatch resize_exact 420 310 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.w == 420 && ca->float_geom.h == 310);

		snprintf(cmd, sizeof(cmd), "dispatch move_exact 15 25 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + 15 &&
			  ca->float_geom.y == m0->usable.y + 25);

		snprintf(cmd, sizeof(cmd), "dispatch center 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + (m0->usable.w - 420) / 2 &&
			  ca->float_geom.y == m0->usable.y + (m0->usable.h - 310) / 2);

		snprintf(cmd, sizeof(cmd), "dispatch raise 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Unpin ca: now hidden on tag 2 */
		snprintf(cmd, sizeof(cmd), "dispatch pin off 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&server);
		CHECK(!ca->pinned && !tp_client_visible_on(ca, pin_output));

		/* Back to tag 1 for border & close tests */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		tp_arrange_flush(&server);

		/* 4. Themeable focused & unfocused borders with live reload */
		{
			FILE *f = fopen(lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#ff0000', "
				  "border_color_unfocused = '#0000ff80' })\n",
				  f);
			fclose(f);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&server);
			struct tp_client *foc = tp_focused(&server);
			struct tp_client *unfoc = (foc == ca) ? cb : ca;
			CHECK(foc && unfoc);
			CHECK(tp_client_border_is_enabled(foc, 0));
			{
				float foc_col[4], unfoc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				tp_client_border_color(unfoc, 0, unfoc_col);
				CHECK(foc_col[0] > 0.99f && foc_col[1] == 0.0f &&
					  foc_col[3] == 1.0f);
				CHECK(tp_client_border_is_enabled(unfoc, 0));
				CHECK(unfoc_col[2] > 0.49f && unfoc_col[2] < 0.51f &&
					  unfoc_col[3] > 0.49f && unfoc_col[3] < 0.51f);
			}

			/* Reload with unfocused border disabled ('none') */
			f = fopen(lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#00ff00', "
				  "border_color_unfocused = 'none' })\n",
				  f);
			fclose(f);
			CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&server);
			{
				float foc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				CHECK(tp_client_border_is_enabled(foc, 0) &&
					  foc_col[1] > 0.99f);
			}
			CHECK(!tp_client_border_is_enabled(unfoc, 0));
		}

		/* Unknown window ID returns ERR */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch close 0xdeadbeef\n", rep,
								sizeof(rep)));
		CHECK(strstr(rep, "ERR unknown window") != NULL);

		/* Close non-focused window by ID */
		snprintf(cmd, sizeof(cmd), "dispatch close 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		destroy_window(&wa);
		destroy_window(&wb);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
	}

	/* ---- 0.3.0: R1-17 keyboard grouping and UTF-8-safe event truncation ---- */
	{
		char rep[4096];
		FILE *f = fopen(lua_cfg, "w");
		CHECK(f != NULL);
		fputs("tp.bind('Meta+1', tp.dsp.tag('view', 1))\n"
			  "tp.bind('Meta+2', tp.dsp.tag('view', 2))\n"
			  "tp.on('window.open', function(ev)\n"
			  "  if ev.title and #ev.title == 253 and "
			  "ev.title:sub(-3) == '\xe3\x81\x82' then\n"
			  "    tp.dsp.tag('view', 3)()\n"
			  "  end\n"
			  "end)\n",
			  f);
		fclose(f);
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Add a second keyboard and verify modifiers combine across devices. */
		struct wlr_keyboard keyboard2;
		wlr_keyboard_init(&keyboard2, &keyboard_impl, "test keyboard 2");
		tp_keyboard_add(&server, &keyboard2.base);

		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path, "keyboards\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "name=test keyboard\t") != NULL);
		CHECK(strstr(rep, "name=test keyboard 2\t") != NULL);

		/* Ensure we start on tag 1 before testing Meta+2 across keyboards. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		/* Hold Meta on keyboard 1, press '2' on keyboard 2 -> switches to tag 2. */
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 600);
		send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 601);
		send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 602);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 603);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* Remove keyboard 2 and verify keyboard 1 still works cleanly. */
		wlr_keyboard_finish(&keyboard2);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 604);
		send_key(&keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_PRESSED, 605);
		send_key(&keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_RELEASED, 606);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 607);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		/* UTF-8-safe event string truncation: 'a' + 86 * 3-byte 'あ' = 259 bytes.
		 * Truncating to 255 bytes must back up to 253 (complete UTF-8). */
		char long_utf8[300];
		size_t pos = 0;
		long_utf8[pos++] = 'a';
		for (int i = 0; i < 86; i++) {
			long_utf8[pos++] = (char)0xe3;
			long_utf8[pos++] = (char)0x81;
			long_utf8[pos++] = (char)0x82;
		}
		long_utf8[pos] = '\0';
		struct test_window wu = {0};
		wu.client = &client;
		configure_window(&client, &wu, long_utf8);
		for (unsigned int i = 0; i < 60 &&
			 tp_tagview_current(&m1->view) != tp_tag_mask(3); i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(3));
		destroy_window(&wu);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
	}

	/* ---- Keyboard shortcuts inhibit (zwp_keyboard_shortcuts_inhibit_manager_v1) ---- */
	{
		char rep[4096];
		CHECK(tp_security_classify_global(
				  "zwp_keyboard_shortcuts_inhibit_manager_v1") ==
			  TP_GLOBAL_PRIVILEGED);
		CHECK(client.has_shortcuts_inhibit);
		CHECK(client.shortcuts_inhibit_mgr != NULL);

		/* Start on tag 1 with Meta+1 / Meta+2 bound from the previous block. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));

		struct test_window wa = {0}, wb = {0};
		wa.client = &client;
		wb.client = &client;
		configure_window(&client, &wa, "si-a");
		for (unsigned int i = 0; i < 40 && client.keyboard_focus != wa.surface;
			 i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.keyboard_focus == wa.surface);

		/* Creating an inhibitor on the focused toplevel activates immediately. */
		struct test_shortcut_inhibit_state si_a = {0};
		struct zwp_keyboard_shortcuts_inhibitor_v1 *inh_a =
			zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(
				client.shortcuts_inhibit_mgr, wa.surface, client.seat);
		zwp_keyboard_shortcuts_inhibitor_v1_add_listener(
			inh_a, &test_si_listener, &si_a);
		for (unsigned int i = 0; i < 30 && !si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 1);
		CHECK(tp_shortcuts_inhibited(&server));

		/* Bound shortcut Meta+2 must NOT switch tags; KEY_2 reaches client. */
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 700);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 701);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 702);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 703);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));
		bool saw_key2 = false;
		for (unsigned int i = 0; i < client.key_events && i < 8; i++) {
			if (client.keys[i] == KEY_2 &&
				client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_key2 = true;
		}
		CHECK(saw_key2);

		/* Hard-wired VT switch (Ctrl+Alt+F1) is never inhibited. */
		last_vt = 0;
		server.change_vt = mock_change_vt;
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 704);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 705);
		send_key(&keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 706);
		send_key(&keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 707);
		send_key(&keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 708);
		send_key(&keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 709);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(last_vt == 1);

		/* Focusing a second window deactivates wa's inhibitor and restores binds. */
		configure_window(&client, &wb, "si-b");
		for (unsigned int i = 0; i < 40 && client.keyboard_focus != wb.surface;
			 i++)
			if (!pump(&client, &server)) goto fail;
		for (unsigned int i = 0; i < 20 && si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!si_a.active);
		CHECK(si_a.inactive_count == 1);
		CHECK(!tp_shortcuts_inhibited(&server));

		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 710);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 711);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 712);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 713);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* Switch back to tag 1, close wb so focus returns to wa -> re-activates. */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		destroy_window(&wb);
		for (unsigned int i = 0; i < 40 && !si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 2);

		/* Session lock deactivates inhibitor; unlock re-activates it. */
		server.locked = true;
		tp_shortcuts_inhibit_update(&server);
		for (unsigned int i = 0; i < 20 && si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!si_a.active);
		CHECK(!tp_shortcuts_inhibited(&server));
		server.locked = false;
		tp_shortcuts_inhibit_update(&server);
		for (unsigned int i = 0; i < 20 && !si_a.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_a.active);

		/* Destroying the inhibitor immediately restores compositor shortcuts. */
		zwp_keyboard_shortcuts_inhibitor_v1_destroy(inh_a);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(!tp_shortcuts_inhibited(&server));
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 720);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 721);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 722);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 723);
		for (unsigned int i = 0; i < 10; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(2));

		/* OVERLAY + ON_DEMAND layer surface (Explorer.qml pattern). */
		CHECK(ipc_test_exchange(&client, &server, ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		struct test_layer explorer_layer;
		create_layer(&client, &explorer_layer,
					 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
					 ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
						 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
					 400, 300, 0,
					 ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
		for (unsigned int i = 0; i < 40 && !explorer_layer.configured; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(explorer_layer.configured);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;

		/* Click the overlay surface to focus it, then inhibit shortcuts. */
		tp_cursor_warp(server.cursor, &pointer.base,
						server.selmon->area.x + 1.0,
						server.selmon->area.y + 1.0);
		emit_motion(&server, &pointer, 0, 0, 725);
		emit_button(&server, &pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_PRESSED, 726);
		emit_button(&server, &pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_RELEASED, 727);
		for (unsigned int i = 0;
			 i < 30 && client.keyboard_focus != explorer_layer.surface; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(client.keyboard_focus == explorer_layer.surface);

		struct test_shortcut_inhibit_state si_l = {0};
		struct zwp_keyboard_shortcuts_inhibitor_v1 *inh_l =
			zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(
				client.shortcuts_inhibit_mgr, explorer_layer.surface,
				client.seat);
		zwp_keyboard_shortcuts_inhibitor_v1_add_listener(
			inh_l, &test_si_listener, &si_l);
		for (unsigned int i = 0; i < 30 && !si_l.active; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(si_l.active);
		CHECK(tp_shortcuts_inhibited(&server));

		/* Meta+2 goes to the Explorer layer surface, not the compositor. */
		client.key_events = 0;
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 730);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 731);
		send_key(&keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 732);
		send_key(&keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 733);
		for (unsigned int i = 0; i < 15; i++)
			if (!pump(&client, &server)) goto fail;
		CHECK(tp_tagview_current(&m1->view) == tp_tag_mask(1));
		bool saw_layer_key2 = false;
		for (unsigned int i = 0; i < client.key_events && i < 8; i++) {
			if (client.keys[i] == KEY_2 &&
				client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_layer_key2 = true;
		}
		CHECK(saw_layer_key2);

		zwp_keyboard_shortcuts_inhibitor_v1_destroy(inh_l);
		destroy_layer(&explorer_layer);
		destroy_window(&wa);
		for (unsigned int i = 0; i < 15; i++)
			pump(&client, &server);
		CHECK(!tp_shortcuts_inhibited(&server));
	}

	/* B12: removing a monitor must not tell a window it entered the
	 * monitor that is going. cw is wider than m0 and hidden there (on a tag
	 * m0 does not show) since before out_r, on m0's right, existed, so
	 * wlroots never sent it wl_surface.enter for out_r. When out_r goes,
	 * focus moves to cw, and with a window.focus hook (the shell subscribes
	 * to focus events) the focus event arranges m0 at once, which shows cw
	 * reaching into out_r's area. Before 0.4.11 out_r's scene output still
	 * existed then, so wlroots sent cw enter for out_r during out_r's
	 * destroy signal. Here wlroots' own cleanup sends the matching leave;
	 * on bosgame the listener that enter added outlived it and
	 * wlr_output_finish aborted. The check is that no enter happens. Last
	 * in the run because it replaces the Lua configuration. */
	{
		FILE *cf = fopen(lua_cfg, "wb");
		CHECK(cf != NULL);
		if (cf) {
			fputs("tp.on('window.focus', function(ev) end)\n", cf);
			fclose(cf);
		}
		CHECK(tp_lua_load_file(server.lua, lua_cfg, true, &server.settings,
							   &server.settings));
		CHECK(tp_lua_has_hooks(server.lua, TP_EVENT_WINDOW_FOCUS));

		/* m0 is the monitor that takes out_r's windows: the first
		 * enabled one. out_r is added right of every monitor, and cw is
		 * wide enough to reach past all of them from m0. */
		struct tp_monitor *m0 = NULL, *it;
		int32_t right = 0;
		wl_list_for_each(it, &server.monitors, link) {
			if (!m0 && !it->disabled && it->output && it->output->enabled)
				m0 = it;
			if (it->area.x + it->area.w > right)
				right = it->area.x + it->area.w;
		}
		CHECK(m0 != NULL);
		if (!m0) goto fail;
		tp_monitor_focus(&server, m0);
		struct wl_buffer *wide =
			create_sized_buffer(&client, right - m0->area.x + 400, 200);
		CHECK(wide != NULL);
		struct test_window ww = {0}, wr = {0};
		int n_before = wl_list_length(&server.clients);
		configure_window(&client, &ww, "win-wide");
		ww.buffer = wide;
		for (unsigned int i = 0; i < 40 && wl_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cw = tp_focused(&server);
		CHECK(cw != NULL && cw->mon == m0);

		tp_tags_t hidden = tp_tag_mask(7);
		CHECK((tp_tagview_current(&m0->view) & hidden) == 0);
		if (cw)
			cw->tags = hidden;
		tp_arrange(m0);
		tp_arrange_flush(&server);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		CHECK(cw && !tp_client_scene_is_enabled(cw));

		struct wlr_output *out_r = tp_headless_add_output(headless, 800, 600);
		CHECK(out_r != NULL);
		for (unsigned int i = 0; i < 10; i++)
			pump(&client, &server);
		struct tp_monitor *mr = out_r ? out_r->data : NULL;
		CHECK(mr != NULL && mr->area.x >= right);
		wl_list_for_each(it, &server.monitors, link) {
			if (it != m0 && it != mr)
				CHECK(tp_desktop_select(it, 9, false));
		}
		CHECK(tp_desktop_select(mr, 8, false));
		tp_monitor_focus(&server, mr);
		n_before = wl_list_length(&server.clients);
		configure_window(&client, &wr, "win-r");
		for (unsigned int i = 0; i < 40 && wl_list_length(&server.clients) == n_before; i++)
			pump(&client, &server);
		struct tp_client *cr = tp_focused(&server);
		CHECK(cr != NULL && cr != cw && cr->mon == mr);

		if (cw && cr && mr && cr->mon == mr) {
			bool cw_on_r = false;
			struct wlr_surface_output *so;
			wl_list_for_each(so, &cw->toplevel->base->surface->current_outputs,
							link)
				if (so->output == out_r) cw_on_r = true;
			CHECK(!cw_on_r && server.selmon == mr);

			/* m0 shows cw's tag from now on and remembers cw as its focus
			 * there. No pump: cw stays hidden until m0 arranges. */
			tp_tagview_show(&m0->view, hidden);
			m0->focus[tp_tags_slot(hidden)] = cw;

			/* Before 0.4.11 cw entered the output being removed via wlr_scene.
			 * With tam nodes, !cw_on_r above covers the membership check. */
			wlr_output_destroy(out_r);
			for (unsigned int i = 0; i < 10; i++)
				pump(&client, &server);
			CHECK(cr->mon == m0 && server.selmon == m0);
			CHECK(tp_focused(&server) == cw && tp_client_scene_is_enabled(cw));
		} else if (out_r) {
			wlr_output_destroy(out_r);
		}
		destroy_window(&ww);
		destroy_window(&wr);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		if (wide)
			wl_buffer_destroy(wide);
	}

	/* Chrome-first show must not starve a frame-paced client (0.7.40). */
	{
		struct paced_window pw = {.client = &client, .hold = true};
		pw.surface = wl_compositor_create_surface(client.compositor);
		pw.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base, pw.surface);
		xdg_surface_add_listener(pw.xdg_surface, &paced_surface_listener, &pw);
		pw.toplevel = xdg_surface_get_toplevel(pw.xdg_surface);
		xdg_toplevel_add_listener(pw.toplevel, &paced_toplevel_listener, &pw);
		xdg_toplevel_set_app_id(pw.toplevel, "frame-paced");
		wl_surface_commit(pw.surface);

		struct tp_client *pc = NULL;
		bool superseded = false;
		for (unsigned int i = 0; i < 2000 && !(pc && pc->content_shown); i++) {
			if (!pump(&client, &server))
				goto fail;
			if (!pc) {
				struct tp_client *it;
				wl_list_for_each(it, &server.clients, link) {
					const char *id = tp_client_app_id(it);
					if (id && strcmp(id, "frame-paced") == 0)
						pc = it;
				}
			}
			/* A later configure while the size one is unacked: the client
			 * acks only the newest serial. */
			if (pc && pc->await_configure && !superseded &&
				pw.configures >= 1) {
				wlr_xdg_surface_schedule_configure(pc->toplevel->base);
				superseded = true;
			}
			if (superseded && pw.hold && pw.configures >= 2)
				pw.hold = false;
		}
		CHECK(pc != NULL);
		CHECK(superseded);
		CHECK(pc && pc->content_shown);
		CHECK(pc && pc->await_configure == 0);
		CHECK(pw.frames >= 1);

		xdg_toplevel_destroy(pw.toplevel);
		xdg_surface_destroy(pw.xdg_surface);
		wl_surface_destroy(pw.surface);
		for (unsigned int i = 0; i < 20; i++)
			pump(&client, &server);
		for (size_t i = 0; i < pw.nbuffers; i++)
			wl_buffer_destroy(pw.buffers[i]);
	}

	unlink(lua_cfg);
	rmdir(lua_dir);

	wl_display_disconnect(client.display);
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0) close(client.shm_fd);
	wlr_pointer_finish(&pointer);
	wlr_keyboard_finish(&keyboard);
	tp_server_finish(&server);
	if (ipc_sock_path[0])
		CHECK(access(ipc_sock_path, F_OK) != 0);
	CHECK_DONE("test_input_headless");

fail:
	if (client.display) wl_display_disconnect(client.display);
	if (client.shm_data && client.shm_data != MAP_FAILED)
		munmap(client.shm_data, 16);
	if (client.shm_fd >= 0) close(client.shm_fd);
	wlr_pointer_finish(&pointer);
	wlr_keyboard_finish(&keyboard);
	tp_server_finish(&server);
	CHECK(false);
	CHECK_DONE("test_input_headless");
}
