/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_client_private.h"
#include "tam-pointer-warp-v1-client-protocol.h"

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

const struct xdg_surface_listener ihc_popup_surface_listener = {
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

const struct xdg_popup_listener ihc_popup_listener = {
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
	xdg_surface_add_listener(window->xdg_surface, &ihc_surface_listener, window);
	wl_surface_add_listener(window->surface, &ihc_window_surface_listener, window);
	window->toplevel = xdg_surface_get_toplevel(window->xdg_surface);
	xdg_toplevel_add_listener(window->toplevel, &ihc_toplevel_listener, window);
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

const struct xdg_surface_listener ihc_paced_surface_listener = {
	.configure = paced_configure,
};

const struct xdg_toplevel_listener ihc_paced_toplevel_listener = {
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

void ih_client_warp(struct test_client *client, struct wl_surface *surface, double x, double y) {
	assert(client->warp_name);
	struct tam_pointer_warp_v1 *warp = wl_registry_bind(client->registry,
		client->warp_name, &tam_pointer_warp_v1_interface, 1);
	tam_pointer_warp_v1_warp(warp, surface, wl_fixed_from_double(x), wl_fixed_from_double(y));
	tam_pointer_warp_v1_destroy(warp);
}

static void native_registry(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version) {
	struct test_client *client = data;
	if (!strcmp(interface, wl_shm_interface.name))
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, tam_pointer_warp_v1_interface.name))
		client->warp_name = name;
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
		wl_seat_add_listener(client->seat, &ihc_seat_listener, client);
	} else if (!strcmp(interface, wl_compositor_interface.name))
		client->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 6 ? version : 6);
	else if (!strcmp(interface, wl_subcompositor_interface.name))
		client->subcompositor_name = name;
	else if (!strcmp(interface, xdg_wm_base_interface.name)) {
		client->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface, 3);
		xdg_wm_base_add_listener(client->wm_base, &ihc_wm_listener, client);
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
			client->wlr_ft_mgr, &ihc_ft_wlr_mgr_listener, client);
	} else if (!strcmp(interface, ext_foreign_toplevel_list_v1_interface.name)) {
		client->has_ext_foreign_toplevel = true;
		client->ext_ft_list = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(
			client->ext_ft_list, &ihc_ft_ext_list_listener, client);
	} else if (!strcmp(interface, ext_workspace_manager_v1_interface.name)) {
		client->has_ext_workspace = true;
		client->ws_mgr = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface, 1);
		ext_workspace_manager_v1_add_listener(
			client->ws_mgr, &ihc_ws_mgr_listener, client);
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

const struct wl_registry_listener ihc_native_registry_listener = {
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
	xdg_surface_add_listener(popup->xdg_surface, &ihc_popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &ihc_popup_listener, popup);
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

const struct wp_fractional_scale_v1_listener ihc_native_fractional_listener = {
	.preferred_scale = native_fractional_scale,
};

static void native_transform(void *data, struct wl_surface *surface, uint32_t transform) {}

const struct wl_surface_listener ihc_native_membership_listener = {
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
const struct wl_data_device_listener ihc_native_data_device_events = {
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
const struct zwp_primary_selection_device_v1_listener ihc_native_primary_events = {
	.data_offer = native_primary_offer, .selection = native_primary_selection,
};
