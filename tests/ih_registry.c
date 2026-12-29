/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_client_private.h"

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
const struct zwlr_output_manager_v1_listener ihc_om_mgr_listener = {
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
const struct zwlr_output_configuration_v1_listener ihc_om_cfg_listener = {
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
const struct zwlr_gamma_control_v1_listener ihc_gamma_listener = {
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
const struct zxdg_output_v1_listener ihc_xdg_out_listener = {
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
const struct zxdg_toplevel_decoration_v1_listener ihc_decor_listener = {
	.configure = decor_configure,
};

static void act_token_done(void *data, struct xdg_activation_token_v1 *t,
		const char *token) {
	(void)t;
	struct test_act_token_state *st = data;
	snprintf(st->token, sizeof(st->token), "%s", token ? token : "");
	st->done = true;
}
const struct xdg_activation_token_v1_listener ihc_act_token_listener = {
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
const struct zwlr_data_control_source_v1_listener ihc_wlr_dc_src_listener = {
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
const struct ext_data_control_device_v1_listener ihc_ext_dc_dev_listener = {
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
const struct zwp_text_input_v3_listener ihc_ti_listener = {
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
const struct zwp_input_method_v2_listener ihc_im_listener = {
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
const struct zwp_input_method_keyboard_grab_v2_listener ihc_im_grab_listener = {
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
		wl_seat_add_listener(client->seat, &ihc_seat_listener, client);
	} else if (!strcmp(interface, xdg_wm_base_interface.name)) {
		/* Version 3 for xdg_popup.reposition. Version 4 would add
		 * toplevel events these listeners do not handle. */
		client->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version < 3 ? version : 3);
		xdg_wm_base_add_listener(client->wm_base, &ihc_wm_listener, client);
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
const struct wl_registry_listener ihc_registry_listener = {
	.global = registry_global,
	.global_remove = registry_remove,
};

bool ih_globals_ready(struct test_client *client) {
	return client->compositor && client->shm && client->seat && client->wm_base &&
		client->layer_shell && client->keyboard && client->pointer &&
		client->has_viewporter && client->has_fractional_scale;
}
