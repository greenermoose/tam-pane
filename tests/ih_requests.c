/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_client_private.h"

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
	ext_session_lock_v1_add_listener(lock, &ihc_lock_listener, state);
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
	ext_idle_notification_v1_add_listener(notice, &ihc_idle_notif_listener, state);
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
	wl_data_device_add_listener(device, &ihc_native_data_device_events, state);
}

void *ih_client_ext_data_device(struct test_client *client, struct test_ext_dc_state *state) {
	struct ext_data_control_device_v1 *device =
		ext_data_control_manager_v1_get_data_device(client->ext_data_control_mgr, client->seat);
	ext_data_control_device_v1_add_listener(device, &ihc_ext_dc_dev_listener, state);
	return device;
}

void *ih_client_wlr_data_device(struct test_client *client) {
	return zwlr_data_control_manager_v1_get_data_device(client->wlr_data_control_mgr, client->seat);
}

void *ih_client_primary_selection_device(struct test_client *client,
	struct zwp_primary_selection_offer_v1 **offer_out) {
	struct zwp_primary_selection_device_v1 *device =
		zwp_primary_selection_device_manager_v1_get_device(client->primary_selection_mgr, client->seat);
	zwp_primary_selection_device_v1_add_listener(device, &ihc_native_primary_events, offer_out);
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
	zwlr_data_control_source_v1_add_listener(source, &ihc_wlr_dc_src_listener, NULL);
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
	zwlr_output_manager_v1_add_listener(mgr, &ihc_om_mgr_listener, st);
}

void *ih_client_output_configuration_create(void *mgr, uint32_t serial,
	struct test_om_cfg_state *st) {
	struct zwlr_output_configuration_v1 *cfg =
		zwlr_output_manager_v1_create_configuration(mgr, serial);
	zwlr_output_configuration_v1_add_listener(cfg, &ihc_om_cfg_listener, st);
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
	zwlr_output_power_v1_add_listener(power, &ihc_power_listener, st);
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
	zwlr_gamma_control_v1_add_listener(gamma, &ihc_gamma_listener, st);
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
	zxdg_output_v1_add_listener(xo, &ihc_xdg_out_listener, st);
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
	zxdg_toplevel_decoration_v1_add_listener(dec, &ihc_decor_listener, st);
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
	xdg_activation_token_v1_add_listener(tok, &ihc_act_token_listener, st);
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
	zwp_text_input_v3_add_listener(ti, &ihc_ti_listener, st);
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
	zwp_input_method_v2_add_listener(im, &ihc_im_listener, st);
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
	zwp_input_method_keyboard_grab_v2_add_listener(grab, &ihc_im_grab_listener, st);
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
	xdg_surface_add_listener(popup->xdg_surface, &ihc_popup_surface_listener, popup);
	popup->popup = xdg_surface_get_popup(popup->xdg_surface, parent, pos);
	xdg_popup_add_listener(popup->popup, &ihc_popup_listener, popup);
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
	xdg_surface_add_listener(pw->xdg_surface, &ihc_paced_surface_listener, pw);
	pw->toplevel = xdg_surface_get_toplevel(pw->xdg_surface);
	xdg_toplevel_add_listener(pw->toplevel, &ihc_paced_toplevel_listener, pw);
	xdg_toplevel_set_app_id(pw->toplevel, "frame-paced");
	wl_surface_commit(pw->surface);
}

void ih_client_im_popup_destroy(void *popup) {
	if (popup)
		zwp_input_popup_surface_v2_destroy(popup);
}
