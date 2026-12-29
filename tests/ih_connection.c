/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_client_private.h"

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
	wl_registry_add_listener(peer.registry, &ihc_native_registry_listener, &peer);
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
	wl_registry_add_listener(client->registry, &ihc_registry_listener, client);
	return true;
}

bool ih_client_connect_fd(struct test_client *client, int fd) {
	client->display = wl_display_connect_to_fd(fd);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &ihc_registry_listener, client);
	return true;
}

bool ih_client_connect_native_fd(struct test_client *client, int fd) {
	client->display = wl_display_connect_to_fd(fd);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &ihc_native_registry_listener, client);
	return true;
}

bool ih_client_connect_native_socket(struct test_client *client, const char *socket) {
	client->display = wl_display_connect(socket);
	if (!client->display)
		return false;
	client->registry = wl_display_get_registry(client->display);
	wl_registry_add_listener(client->registry, &ihc_native_registry_listener, client);
	return true;
}

void ih_client_window_request_frame(struct test_window *window) {
	struct wl_callback *cb = wl_surface_frame(window->surface);
	wl_callback_add_listener(cb, &ihc_surface_frame_done_listener, NULL);
	wl_surface_commit(window->surface);
}

int ih_client_frame_done_count(void) {
	return ihc_surface_frame_done_count;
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
	wl_surface_add_listener(surface, &ihc_native_membership_listener, membership);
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
	zwlr_screencopy_frame_v1_add_listener(frame, &ihc_sc_frame_listener, st);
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
	xdg_surface_add_listener(popup->xdg_surface, &ihc_popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &ihc_popup_listener, popup);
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
	wp_fractional_scale_v1_add_listener(fs, &ihc_native_fractional_listener, fraction);
	return fs;
}
