/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_client_private.h"

int ihc_surface_frame_done_count;

static void on_surface_frame_done(void *data, struct wl_callback *cb,
		uint32_t time) {
	(void)data;
	(void)time;
	ihc_surface_frame_done_count++;
	wl_callback_destroy(cb);
}

const struct wl_callback_listener ihc_surface_frame_done_listener = {
	.done = on_surface_frame_done,
};
static void client_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}

const struct xdg_wm_base_listener ihc_wm_listener = { .ping = client_ping };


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
const struct wl_surface_listener ihc_window_surface_listener = {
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

const struct xdg_surface_listener ihc_surface_listener = {
	.configure = window_configure,
};

const struct xdg_toplevel_listener ihc_toplevel_listener = {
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
const struct wl_seat_listener ihc_seat_listener = {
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
const struct zwlr_foreign_toplevel_manager_v1_listener ihc_ft_wlr_mgr_listener = {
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
const struct ext_foreign_toplevel_list_v1_listener ihc_ft_ext_list_listener = {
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
const struct ext_workspace_manager_v1_listener ihc_ws_mgr_listener = {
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
const struct ext_session_lock_v1_listener ihc_lock_listener = {
	.locked = lock_locked,
	.finished = lock_finished,
};

struct wl_buffer *create_sized_buffer(struct test_client *client,
		int32_t w, int32_t h);


static void idle_idled(void *data, struct ext_idle_notification_v1 *n) {
	((struct test_idle_state *)data)->idled = true;
}
static void idle_resumed(void *data, struct ext_idle_notification_v1 *n) {
	((struct test_idle_state *)data)->resumed = true;
}
const struct ext_idle_notification_v1_listener ihc_idle_notif_listener = {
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
const struct zwlr_output_power_v1_listener ihc_power_listener = {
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
const struct zwlr_screencopy_frame_v1_listener ihc_sc_frame_listener = {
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
const struct ext_image_copy_capture_session_v1_listener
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
const struct ext_image_copy_capture_frame_v1_listener
	icc_frame_listener = {
	.transform = iccf_transform,
	.damage = iccf_damage,
	.presentation_time = iccf_presentation_time,
	.ready = iccf_ready,
	.failed = iccf_failed,
};
