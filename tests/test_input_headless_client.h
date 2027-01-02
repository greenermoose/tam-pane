/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libwayland-client driver and shared test state for
 * test_input_headless, kept in its own TU: wayland-client headers
 * collide with the native platform headers the server side of the
 * test includes. */
#ifndef TP_TEST_INPUT_HEADLESS_CLIENT_H
#define TP_TEST_INPUT_HEADLESS_CLIENT_H

#include <gbm.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

struct ext_data_control_device_v1;
struct ext_data_control_manager_v1;
struct ext_data_control_offer_v1;
struct ext_foreign_toplevel_handle_v1;
struct ext_foreign_toplevel_image_capture_source_manager_v1;
struct ext_foreign_toplevel_list_v1;
struct ext_idle_notification_v1;
struct ext_idle_notifier_v1;
struct ext_image_capture_source_v1;
struct ext_image_copy_capture_frame_v1;
struct ext_image_copy_capture_manager_v1;
struct ext_image_copy_capture_session_v1;
struct ext_output_image_capture_source_manager_v1;
struct ext_session_lock_manager_v1;
struct ext_session_lock_surface_v1;
struct ext_session_lock_v1;
struct ext_workspace_group_handle_v1;
struct ext_workspace_handle_v1;
struct ext_workspace_manager_v1;
struct gbm_bo;
struct gbm_device;
struct held_present;
struct native_data_client;
struct native_feedback;
struct native_ime_rectangle;
struct native_membership;
struct paced_window;
struct sockaddr;
struct test_act_token_state;
struct test_client;
struct test_decor_state;
struct test_ext_dc_state;
struct test_ft_ext;
struct test_ft_wlr;
struct test_gamma_state;
struct test_icc_frame_state;
struct test_icc_session_state;
struct test_idle_state;
struct test_im_grab_state;
struct test_im_state;
struct test_layer;
struct test_lock_state;
struct test_lock_surf_state;
struct test_om_cfg_state;
struct test_om_head;
struct test_om_state;
struct test_popup;
struct test_power_state;
struct test_screencopy_state;
struct test_shortcut_inhibit_state;
struct test_ti_state;
struct test_window;
struct test_ws_item;
struct test_xdg_out_state;
struct tp_client;
struct tp_dwindle_node;
struct tp_keyboard;
struct tp_layer_surface;
struct tp_monitor;
struct tp_parked_monitor;
struct tp_rect;
struct tp_scene_node;
struct tp_server;
struct wl_array;
struct wl_buffer;
struct wl_callback;
struct wl_client;
struct wl_compositor;
struct wl_data_device;
struct wl_data_device_manager;
struct wl_data_offer;
struct wl_data_source;
struct wl_display;
struct wl_keyboard;
struct wl_listener;
struct wl_output;
struct wl_pointer;
struct wl_proxy;
struct wl_registry;
struct wl_seat;
struct wl_shm;
struct wl_shm_pool;
struct wl_subcompositor;
struct wl_subsurface;
struct wl_surface;
struct wlr_allocator;
struct wlr_backend;
struct wlr_buffer;
struct wlr_client_buffer;
struct wlr_keyboard;
struct wlr_output;
struct wlr_output_event_present;
struct wlr_pointer;
struct wlr_renderer;
struct wlr_surface;
struct wlr_surface_output;
struct wlr_xdg_popup;
struct wp_cursor_shape_device_v1;
struct wp_cursor_shape_manager_v1;
struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;
struct wp_presentation;
struct wp_presentation_feedback;
struct wp_security_context_manager_v1;
struct wp_security_context_v1;
struct wp_viewport;
struct wp_viewporter;
struct xdg_activation_token_v1;
struct xdg_activation_v1;
struct xdg_popup;
struct xdg_positioner;
struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;
struct xkb_context;
struct xkb_keymap;
struct zwlr_data_control_device_v1;
struct zwlr_data_control_manager_v1;
struct zwlr_data_control_source_v1;
struct zwlr_foreign_toplevel_handle_v1;
struct zwlr_foreign_toplevel_manager_v1;
struct zwlr_gamma_control_manager_v1;
struct zwlr_gamma_control_v1;
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct zwlr_output_configuration_head_v1;
struct zwlr_output_configuration_v1;
struct zwlr_output_head_v1;
struct zwlr_output_manager_v1;
struct zwlr_output_mode_v1;
struct zwlr_output_power_manager_v1;
struct zwlr_output_power_v1;
struct zwlr_screencopy_frame_v1;
struct zwlr_screencopy_manager_v1;
struct zwp_idle_inhibit_manager_v1;
struct zwp_idle_inhibitor_v1;
struct zwp_input_method_keyboard_grab_v2;
struct zwp_input_method_manager_v2;
struct zwp_input_method_v2;
struct zwp_input_popup_surface_v2;
struct zwp_keyboard_shortcuts_inhibit_manager_v1;
struct zwp_keyboard_shortcuts_inhibitor_v1;
struct zwp_linux_buffer_params_v1;
struct zwp_linux_dmabuf_v1;
struct zwp_primary_selection_device_manager_v1;
struct zwp_primary_selection_device_v1;
struct zwp_primary_selection_offer_v1;
struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;
struct zxdg_decoration_manager_v1;
struct zxdg_output_manager_v1;
struct zxdg_output_v1;
struct zxdg_toplevel_decoration_v1;

struct test_window {
	struct test_client *client;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffer; /* NULL: the client's shared 2x2 buffer */
	int32_t width, height;
	bool configured, closed;
	char title[64];
	unsigned int surface_enters;
	struct native_membership *membership;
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
	uint32_t warp_name;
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
	struct wl_subcompositor *subcompositor;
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
	uint32_t last_key_serial;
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
struct test_lock_state {
	bool locked;
	bool finished;
};
struct test_lock_surf_state {
	struct test_client *client;
	struct wl_surface *surface;
	bool configured;
	uint32_t width, height;
};
struct test_idle_state {
	bool idled;
	bool resumed;
};
struct test_power_state {
	bool got_mode;
	uint32_t mode;
	bool failed;
};
struct test_screencopy_state {
	bool got_buffer, buffer_done, ready, failed, got_dmabuf;
	uint32_t format, width, height, stride, flags;
	uint32_t dmabuf_format, dmabuf_width, dmabuf_height;
};
struct test_icc_session_state {
	uint32_t width, height;
	uint32_t shm_format;
	bool has_shm_format, has_dmabuf_device, has_dmabuf_format, done, stopped;
	uint32_t dmabuf_format;
};
struct test_icc_frame_state {
	bool ready, failed;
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
struct test_om_cfg_state {
	bool succeeded, failed, cancelled;
};
struct test_gamma_state {
	bool got_size, failed;
	uint32_t size;
};
struct test_xdg_out_state {
	int32_t x, y, w, h;
	char name[64];
	bool done;
};
struct test_decor_state {
	uint32_t mode;
	unsigned int configures;
};
struct test_act_token_state {
	char token[128];
	bool done;
};
struct test_ext_dc_state {
	struct ext_data_control_offer_v1 *sel_offer;
	struct ext_data_control_offer_v1 *prim_offer;
	char last_mime[64];
	bool got_sel, got_prim;
};
struct test_ti_state {
	struct wl_surface *entered;
	unsigned int enters, leaves, dones, commits;
	char preedit[64];
	char commit[64];
	char *accum;
	size_t accum_len, accum_cap;
};
struct test_im_state {
	bool pending_active, active, unavailable;
	unsigned int dones;
	char surrounding[64];
};
struct test_im_grab_state {
	unsigned int key_events, modifiers;
	uint32_t last_key;
	bool keymap, repeat;
};
struct test_layer {
	struct test_client *client;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wp_viewport *viewport;
	uint32_t width, height;
	bool configured, closed;
};
struct test_popup {
	struct test_client *client;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_popup *popup;
	bool configured;
	int32_t x, y, w, h; /* the last xdg_popup.configure */
	uint32_t repositioned; /* token of the last xdg_popup.repositioned */
};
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
struct native_membership {
	unsigned entered, left;
	int32_t scale;
	struct test_window *before_configure;
	bool early_scale;
};
struct native_data_client {
	struct wl_data_offer *offers[16], *selection, *drag;
	struct wl_surface *target;
	unsigned count, enters, leaves, motions, drops, cancelled, finished;
};

struct test_client;

/* Client TU lifecycle and pumps. */
bool ih_client_flush(struct test_client *client);
bool ih_client_poll(struct test_client *client);
bool ih_client_roundtrip(struct test_client *client);
bool ih_client_connect(struct test_client *client, const char *socket);
bool ih_client_connect_fd(struct test_client *client, int fd);
bool ih_client_connect_native_fd(struct test_client *client, int fd);
bool ih_client_connect_native_socket(struct test_client *client, const char *socket);
void ih_client_disconnect(struct test_client *client);
int ih_probe_launched_wayland_peer(const char *role, const char *result);
void ih_client_window_request_frame(struct test_window *window);
int ih_client_frame_done_count(void);
void ih_client_surface_attach(struct wl_surface *surface, struct wl_buffer *buffer, int32_t x, int32_t y);
void ih_client_surface_commit(struct wl_surface *surface);
void ih_client_warp(struct test_client *, struct wl_surface *, double x, double y);
void ih_client_surface_damage(struct wl_surface *surface, int32_t x, int32_t y, int32_t w, int32_t h);
void ih_client_surface_damage_buffer(struct wl_surface *surface, int32_t x, int32_t y, int32_t w, int32_t h);
void ih_client_surface_destroy(struct wl_surface *surface);
void ih_client_surface_offset(struct wl_surface *surface, int32_t x, int32_t y);
void ih_client_buffer_destroy(struct wl_buffer *buffer);
struct wl_surface *ih_client_create_surface(struct test_client *client);
void *ih_client_create_subsurface(struct test_client *client, struct wl_surface *child, struct wl_surface *parent);
void ih_client_subsurface_set_position(void *subsurface, int32_t x, int32_t y);
void ih_client_subsurface_set_desync(void *subsurface);
void ih_client_subsurface_place_above(void *subsurface, void *sibling);
void ih_client_subsurface_place_below(void *subsurface, void *sibling);
void ih_client_subsurface_destroy(void *subsurface);
bool ih_globals_ready(struct test_client *client);

/* Client helpers moved verbatim from the test body. */
struct wl_buffer *create_sized_buffer_fmt(struct test_client *client, int32_t w, int32_t h, uint32_t format);
struct wl_buffer *create_sized_buffer(struct test_client *client, int32_t w, int32_t h);
int create_shm_buffer(struct test_client *client);
void configure_window_full(struct test_client *client, struct test_window *window, const char *app_id, const char *title, bool fullscreen);
void configure_window_app(struct test_client *client, struct test_window *window, const char *app_id, const char *title);
void configure_window(struct test_client *client, struct test_window *window, const char *title);
void destroy_window(struct test_window *window);
void create_layer_on(struct test_client *client, struct test_layer *l, struct wl_output *output, uint32_t layer, uint32_t anchor, uint32_t w, uint32_t h, int32_t excl, uint32_t kb);
void create_layer(struct test_client *client, struct test_layer *l, uint32_t layer, uint32_t anchor, uint32_t w, uint32_t h, int32_t excl, uint32_t kb);
void destroy_layer(struct test_layer *l);
void paced_draw(struct paced_window *pw, int32_t w, int32_t h);
struct wl_buffer *native_pixels(struct test_client *client, int width, int height, int stride, uint32_t format, uint32_t color, uint32_t **mapping);
struct wl_buffer *native_dmabuf_buffer(struct test_client *client, int width, int height, struct gbm_device **out_gbm, struct gbm_bo **out_bo);
void native_set_buffer(struct wl_surface *surface, struct wl_buffer *buffer);
void native_popup(struct test_client *client, struct test_popup *popup, struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer, int offset);
void native_popup_destroy(struct test_popup *popup);
struct wl_data_source *native_source(struct test_client *client, struct native_data_client *events, bool drag);
void ih_client_membership_listen(struct test_window *window, struct native_membership *membership);
void ih_client_membership_listen_surface(struct wl_surface *surface, struct native_membership *membership);


struct ih_sync_state { bool done; };
struct test_shortcut_inhibit_state {
	unsigned int active_count;
	unsigned int inactive_count;
	bool active;
};

enum {
	IH_LAYER_ANCHOR_TOP = 1,
	IH_LAYER_ANCHOR_BOTTOM = 2,
	IH_LAYER_ANCHOR_LEFT = 4,
	IH_LAYER_ANCHOR_RIGHT = 8,
	IH_LAYER_KB_NONE = 0,
	IH_LAYER_KB_EXCLUSIVE = 1,
	IH_LAYER_KB_ON_DEMAND = 2,
};

struct wp_viewport;
struct zwp_keyboard_shortcuts_inhibitor_v1;
void ih_client_display_disconnect(struct test_client *client);
void ih_client_proxy_destroy(void *proxy);
struct wp_viewport *ih_client_get_viewport(struct test_client *client, struct wl_surface *surface);
void ih_client_shortcuts_inhibit_listen(void *inhibitor, struct test_shortcut_inhibit_state *st);
void ih_client_sync_begin(struct test_client *client, struct ih_sync_state *st);
void *ih_client_screencopy_capture(struct test_client *client, bool cursor, struct test_screencopy_state *st);
void ih_client_screencopy_copy(void *frame, struct wl_buffer *buffer);
void ih_client_screencopy_destroy(void *frame);
bool ih_shm_format_is_bgr(uint32_t format);

struct wl_data_device *ih_client_data_device(struct test_client *client);
void ih_client_data_device_start_drag(struct test_client *client, struct wl_data_source *source, struct wl_surface *origin, struct wl_surface *icon, uint32_t serial);
void ih_client_data_device_release(struct test_client *client);
struct native_feedback {
	struct wl_output *output;
	struct timespec time;
	unsigned presented, discarded;
};
void ih_client_pointer_set_cursor(struct test_client *client, uint32_t serial, struct wl_surface *surface, int32_t x, int32_t y);
void ih_client_presentation_feedback(struct test_client *client, struct wl_surface *surface, struct native_feedback *feedback);
void ih_client_viewport_set_destination(struct wp_viewport *viewport, int32_t w, int32_t h);
void ih_client_viewport_destroy(struct wp_viewport *viewport);
void ih_client_create_popup(struct test_client *client, struct test_popup *popup, struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer, int32_t size, int32_t rect_x, int32_t rect_y, int32_t rect_w, int32_t rect_h);
void ih_client_toplevel_destroy(struct xdg_toplevel *toplevel);
void ih_client_xdg_surface_destroy(struct xdg_surface *surface);
void ih_client_toplevel_set_title(struct xdg_toplevel *toplevel, const char *title);
void *ih_client_fractional_scale(struct test_client *client, struct wl_surface *surface, uint32_t *fraction);
enum { IH_SCREENCOPY_Y_INVERT = 1 };

enum {
	IH_POWER_OFF = 0,
	IH_POWER_ON = 1,
	IH_DECOR_NONE = 0,
	IH_DECOR_CLIENT_SIDE = 1,
	IH_DECOR_SERVER_SIDE = 2,
	IH_CURSOR_SHAPE_POINTER = 4,
	IH_CURSOR_SHAPE_CROSSHAIR = 8,
};
void *ih_client_session_lock(struct test_client *client, struct test_lock_state *state);
void *ih_client_session_lock_surface(void *lock, struct wl_surface *surface, struct wl_output *output, struct test_lock_surf_state *state);
void ih_client_session_lock_destroy(void *lock);
void ih_client_session_lock_unlock_and_destroy(void *lock);
void *ih_client_idle_inhibit(struct test_client *client, struct wl_surface *surface);
void *ih_client_idle_notification(struct test_client *client, uint32_t timeout, bool input, struct test_idle_state *state);
void *ih_client_shortcuts_inhibit(struct test_client *client, struct wl_surface *surface);
void ih_client_shortcuts_inhibit_destroy(void *inhibitor);
void ih_client_data_offer_receive(void *offer, const char *mime, int32_t fd);
void ih_client_ext_data_offer_receive(void *offer, const char *mime, int32_t fd);
void ih_client_primary_offer_receive(void *offer, const char *mime, int32_t fd);
void ih_client_data_device_listener(struct test_client *client, struct native_data_client *state);
void *ih_client_ext_data_device(struct test_client *client, struct test_ext_dc_state *state);
void *ih_client_wlr_data_device(struct test_client *client);
void *ih_client_primary_selection_device(struct test_client *client, struct zwp_primary_selection_offer_v1 **offer_out);
void ih_client_data_device_set_selection(struct test_client *client, struct wl_data_source *source, uint32_t serial);
void *ih_client_wlr_data_source(struct test_client *client, const char *mime);
void ih_client_wlr_set_primary_selection(void *device, void *source);
void ih_client_ext_set_primary_selection(void *device, void *source);
void ih_client_data_source_destroy(struct wl_data_source *source);
void ih_client_data_source_set_actions(struct wl_data_source *source, uint32_t actions);
void ih_client_data_offer_finish(void *offer);
void ih_client_data_offer_set_actions(void *offer, uint32_t actions);
void ih_client_data_offer_destroy(void *offer);
void ih_client_ft_wlr_activate(struct test_client *client, void *handle);
void ih_client_ft_wlr_close(void *handle);
void ih_client_ft_wlr_set_fullscreen(void *handle, struct wl_output *output);
void ih_client_ft_wlr_unset_fullscreen(void *handle);
void ih_client_ws_activate(void *handle);
void ih_client_ws_deactivate(void *handle);
void ih_client_ws_commit(struct test_client *client);
void *ih_client_bind_layer_shell(struct test_client *client, uint32_t name);
void *ih_client_bind_lock_manager(struct test_client *client, uint32_t name);
void *ih_client_bind_screencopy(struct test_client *client, uint32_t name);
void *ih_client_bind_output_manager(struct test_client *client);
int ih_client_display_error(struct test_client *client);
void ih_client_output_manager_listen(void *mgr, struct test_om_state *st);
void *ih_client_output_configuration_create(void *mgr, uint32_t serial, struct test_om_cfg_state *st);
void *ih_client_output_configuration_enable_head(void *cfg, void *head);
void ih_client_output_configuration_head_set_scale(void *ch, double scale);
void ih_client_output_configuration_test(void *cfg);
void ih_client_output_configuration_apply(void *cfg);
void ih_client_output_configuration_destroy(void *cfg);
void *ih_client_output_power(struct test_client *client, struct wl_output *output, struct test_power_state *st);
void ih_client_output_power_set_mode(void *power, uint32_t mode);
void ih_client_output_power_destroy(void *power);
void *ih_client_gamma_control(struct test_client *client, struct wl_output *output, struct test_gamma_state *st);
void ih_client_gamma_set(void *gamma, int32_t fd);
void ih_client_gamma_destroy(void *gamma);
void *ih_client_xdg_output(struct test_client *client, struct wl_output *output, struct test_xdg_out_state *st);
void ih_client_xdg_output_destroy(void *xo);
void *ih_client_decoration(struct test_client *client, struct xdg_toplevel *toplevel, struct test_decor_state *st);
void ih_client_decoration_set_mode(void *dec, uint32_t mode);
void ih_client_decoration_destroy(void *dec);
void *ih_client_activation_token(struct test_client *client, struct test_act_token_state *st);
void ih_client_activation_token_commit(void *tok);
void ih_client_activation_token_set_serial(void *tok, struct test_client *client, uint32_t serial);
void ih_client_activation_token_destroy(void *tok);
void ih_client_activation_activate(struct test_client *client, const char *token, struct wl_surface *surface);
void *ih_client_cursor_shape_device(struct test_client *client, struct wl_pointer *pointer);
void ih_client_cursor_shape_set(void *device, uint32_t serial, uint32_t shape);
void ih_client_cursor_shape_destroy(void *device);
void *ih_client_text_input(struct test_client *client, struct test_ti_state *st);
void ih_client_text_input_enable(void *ti);
void ih_client_text_input_disable(void *ti);
void ih_client_text_input_commit(void *ti);
void ih_client_text_input_set_surrounding(void *ti, const char *text, uint32_t len, uint32_t cursor);
void ih_client_text_input_set_content_type(void *ti, uint32_t hint, uint32_t purpose);
void ih_client_text_input_set_cursor_rectangle(void *ti, int32_t x, int32_t y, int32_t w, int32_t h);
void ih_client_text_input_destroy(void *ti);
void *ih_client_input_method(struct test_client *client, struct test_im_state *st);
void ih_client_im_set_preedit(void *im, const char *text, int32_t caret, int32_t len);
void ih_client_im_commit_string(void *im, const char *text);
void ih_client_im_commit(void *im, uint32_t serial);
void ih_client_im_delete_surrounding(void *im, uint32_t before, uint32_t after);
void *ih_client_im_get_popup_surface(void *im, struct wl_surface *surface);
void *ih_client_im_grab_keyboard(void *im, struct test_im_grab_state *st);
void ih_client_im_grab_release(void *grab);
void ih_client_im_destroy(void *im);
void *ih_client_image_copy_session_output(struct test_client *client, struct wl_output *output, struct test_icc_session_state *st);
void *ih_client_image_copy_session_toplevel(struct test_client *client, void *ft_handle, struct test_icc_session_state *st);
void *ih_client_image_copy_frame(void *session, struct test_icc_frame_state *st, struct wl_buffer *buffer);
void ih_client_image_copy_frame_destroy(void *frame);
void ih_client_image_copy_session_destroy(void *session);
void ih_client_wlr_data_source_destroy(void *source);
struct native_ime_rectangle {
	int32_t x, y, width, height;
	unsigned events;
};
void ih_client_im_popup_listen(void *popup, struct native_ime_rectangle *rect);
void ih_client_layer_set_anchor_size(void *layer_surface, uint32_t anchor, uint32_t w, uint32_t h);
void ih_client_layer_set_keyboard(void *layer_surface, uint32_t keyboard);
void ih_client_toplevel_set_app_id(struct xdg_toplevel *toplevel, const char *app_id);
enum { IH_WS_STATE_ACTIVE = 1 };
enum {
	IH_POS_ANCHOR_BOTTOM_RIGHT = 8,
	IH_POS_GRAVITY_BOTTOM_RIGHT = 8,
	IH_POS_CONSTRAINT_SLIDE_X = 1,
	IH_POS_CONSTRAINT_SLIDE_Y = 2,
	IH_POS_CONSTRAINT_FLIP_X = 4,
	IH_POS_CONSTRAINT_FLIP_Y = 8,
};
void ih_client_toplevel_set_fullscreen(struct xdg_toplevel *toplevel, struct wl_output *output);
void ih_client_toplevel_unset_fullscreen(struct xdg_toplevel *toplevel);
void ih_client_create_popup_ex(struct test_client *client, struct test_popup *popup, struct xdg_surface *parent, struct zwlr_layer_surface_v1 *layer, int32_t w, int32_t h, int32_t rect_x, int32_t rect_y, int32_t rect_w, int32_t rect_h, uint32_t anchor, uint32_t gravity, uint32_t constraint);
void ih_client_popup_reposition(struct test_popup *popup, int32_t w, int32_t h, uint32_t anchor, uint32_t gravity, uint32_t constraint, uint32_t token);
void ih_client_security_context_listener(struct test_client *client, int listen_fd, int close_fd);
enum { IH_POS_ANCHOR_BOTTOM_LEFT = 6 };
void ih_client_output_configuration_disable_head(void *cfg, void *head);
void ih_client_output_manager_stop(void *mgr);
void ih_client_wlr_set_selection(void *device, void *source);
void ih_client_create_paced_window(struct test_client *client, struct paced_window *pw);
void ih_client_im_popup_destroy(void *popup);
#endif
