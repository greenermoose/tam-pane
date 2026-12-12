/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The server: one instance holds every piece of compositor state. Modules
 * receive it explicitly; there are no global variables. Each module owns
 * the listeners it sets up here and removes them in its own finish call.
 */
#ifndef TAM_PANE_SERVER_H
#define TAM_PANE_SERVER_H

#include <linux/input-event-codes.h>
#include "tam-pane/chord.h"
#include "tam-pane/geom.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/server_events.h"
#include "tam-pane/settings.h"
#include "tam-pane/tp_backend.h"
#include "tam-pane/workspace.h"
#include <limits.h>
#include <stdbool.h>
#include <tam_keymap.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_color_transform;
struct tp_hw_allocator;
struct tp_hw_backend;
struct tp_cursor;
struct tp_hw_keyboard_group;
struct tp_output_layout;
struct tp_hw_renderer;
struct tp_hw_seat;
struct tp_session;
struct tp_xdg_output_manager;
struct tp_hw_xdg_popup;
struct tp_chord_overlay;
struct tp_client;
struct tp_ipc_server;
struct tp_layer_surface;
struct tp_lua;
struct tp_monitor;
struct tp_scene_node;
struct tp_text_input_relay;
struct tp_visuals;

/* Interactive pointer drag state (explicit in tp_server, no globals). */
enum tp_grab_mode {
	TP_GRAB_NONE,
	TP_GRAB_MOVE,
	TP_GRAB_RESIZE,
};

struct tp_pointer_grab {
	enum tp_grab_mode mode;
	struct tp_client *client;
	uint32_t button;
	double start_x, start_y;
	struct tp_rect start_geom;
	uint32_t edges;
	bool tiled;
	struct tp_scene_node *move_outline;
	struct tp_scene_node *drop_preview;
	struct tp_rect drop_preview_box;
	struct tp_layout_drag drag;
};

/* Scene layers, bottom to top. */
enum tp_layer {
	TP_LAYER_BACKGROUND,
	TP_LAYER_BOTTOM,
	TP_LAYER_TILE,
	TP_LAYER_FLOAT,
	TP_LAYER_TOP,
	TP_LAYER_FULLSCREEN,
	TP_LAYER_FREEZE,
	TP_LAYER_OVERLAY,
	TP_LAYER_LOCK,
	TP_LAYER_COUNT
};

struct tp_server {
	struct tp_settings settings;
	struct tp_lua *lua;
	struct tp_chord_state chord;
	struct tp_chord_overlay *chord_overlay;
	char config_path[PATH_MAX];
	struct tp_event_queue events;

	struct tam_loop *event_loop;
	struct tp_native_scene *native_scene;
	/* Native backend registry (P6 0.7.56): fixed array, no multi-backend. */
	struct tp_backend_registry backends;
	struct tp_session *session;
	struct tp_hw_renderer *renderer;
	struct tp_hw_allocator *allocator;
	struct tp_listener renderer_lost;
	uint32_t renderer_recoveries;
	struct tp_visuals *visuals;

	/* Sole scene path. Each layer has a below/above root list. */
	struct tp_list scene_before[TP_LAYER_COUNT];
	struct tp_list scene_after[TP_LAYER_COUNT];
	bool layer_enabled[TP_LAYER_COUNT];
	struct tp_output_layout *output_layout;

	struct tp_list monitors;	/* tp_monitor.link */
	enum tp_desktop_mode desktop_mode;
	struct tp_tagview desktop_set, desktop_mirror;
	unsigned int desktop_outputs;
	struct tp_list parked_monitors; /* tp_parked_monitor.link, newest first */
	struct tp_monitor *selmon;	/* monitor that receives new windows */
	struct tp_listener layout_change;

	struct tp_list clients;		/* tp_client.link, stacking-independent */
	struct tp_list presentations;
	struct tp_listener presentation_surface;
	bool presentations_idle;
	struct tp_list focus_stack; /* tp_client.flink, most recent first */
	uint64_t next_client_id;
	struct tp_client *focused_client; /* explicitly focused window, or NULL */
	struct tp_layer_surface *focused_layer;
	bool native_lock, native_idle_inhibited;
	struct tp_scene_node *lock_bg_tree;
	bool locked;

	int idle_blank_timer, idle_suspend_timer, idle_wake_timer;
	struct tp_listener idle_session_active;
	bool idle_inhibited, idle_blanked, idle_wake_pending, idle_suspend_requested;
	unsigned int idle_wake_retries;
	bool output_mgmt_applying;
	uint32_t gamma_temp;
	uint64_t gamma_serial;
	struct tp_color_transform *gamma_transform;
	bool gamma_fallback_warned;
	struct tp_scene_node *freeze_tree;
	bool frozen;

	struct tp_hw_keyboard_group *kb_group;
	struct tam_keymap tam_keymap;
	struct tam_keymap_state tam_kb_state;
	struct tp_listener kb_group_key;
	struct tp_listener kb_group_modifiers;
	struct tp_listener kb_group_leave;
	/* Linux KEY_MAX fits in twelve 64-bit words. */
	uint64_t kb_consumed_keys[(KEY_CNT + 63) / 64];
	/* Lua binding index plus one, or zero when no release is pending. */
	size_t kb_release_bindings[KEY_CNT];
	uint32_t kb_last_layout_group;
	struct tp_list keyboards;     /* tp_keyboard.link */
	struct tp_list input_devices; /* tp_input_device.link */

	struct tp_cursor *cursor;
	const char *cursor_shape_name;
	/* P6 0.7.45: last successfully applied named theme image. Cleared
	 * when a client sets a surface cursor so empty-desktop motion can
	 * restore the theme without skipping the upload. */
	bool cursor_named_live;
	const char *cursor_named_live_name;
	float cursor_named_live_scale;
	struct tp_listener cursor_motion;
	struct tp_listener cursor_motion_absolute;
	struct tp_listener cursor_button;
	struct tp_listener cursor_axis;
	struct tp_listener cursor_frame;
	struct tp_pointer_grab grab;

	bool reload_idle;
	bool arrange_idle;
	bool renderer_lost_idle;
	/* Switch to VT n (1..12) for Ctrl+Alt+F-keys. Set only when tam-pane
	 * owns a session (DRM); NULL nested or headless. Tests may set their
	 * own. */
	bool (*change_vt)(struct tp_server *s, unsigned int vt);
	bool quit_requested; /* set by tp_server_quit */
	bool stopping; /* set while tearing down: no more layout or focus */
	const char *socket;
	bool native_public;
	struct tp_ipc_server *ipc;

#ifndef TP_NATIVE_PRODUCTION
	/* Reference hosts alone own a second display and its protocol managers. */
	struct tp_hw_display *display;
	struct tp_hw_event_loop *loop; /* temporary wlroots display/backend loop */
	int legacy_dispatch_error;
	bool legacy_loop_watched;
	struct wlr_compositor *compositor;
	struct wlr_xdg_shell *xdg_shell;
	struct tp_listener new_toplevel;
	struct tp_listener new_popup;

	struct wlr_layer_shell_v1 *layer_shell;
	struct tp_listener new_layer_surface;
	struct tp_hw_xdg_popup *layer_popup;

	struct wlr_security_context_manager_v1 *security_context_mgr;
	struct tp_hw_client *locker_client; /* granted ext_session_lock_manager_v1 */
	struct tp_listener locker_client_destroy;
	struct tp_list capture_clients; /* tp_capture_client.link */

	struct wlr_foreign_toplevel_manager_v1 *foreign_toplevel_mgr;
	struct wlr_ext_foreign_toplevel_list_v1 *ext_foreign_toplevel_list;

	struct wlr_ext_workspace_manager_v1 *workspace_mgr;
	struct tp_listener workspace_commit;

	struct wlr_session_lock_manager_v1 *session_lock_mgr;
	struct tp_listener new_session_lock;
	struct wlr_session_lock_v1 *active_lock;
	struct tp_listener lock_new_surface;
	struct tp_listener lock_unlock;
	struct tp_listener lock_destroy;
	struct tp_list lock_surfaces; /* tp_lock_surface.link */
	struct wlr_idle_notifier_v1 *idle_notifier;
	struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
	struct tp_listener new_idle_inhibitor;
	struct tp_list idle_inhibitors; /* tp_idle_inhibitor.link */

	struct wlr_keyboard_shortcuts_inhibit_manager_v1 *shortcuts_inhibit_mgr;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *active_shortcut_inhibitor;
	struct tp_listener new_shortcut_inhibitor;
	struct tp_listener kb_focus_change;
	struct tp_list shortcut_inhibitors; /* tp_shortcut_inhibitor.link */

	struct wlr_output_power_manager_v1 *output_power_mgr;
	struct tp_listener output_power_set_mode;

	struct wlr_screencopy_manager_v1 *screencopy_mgr;
	struct wlr_ext_image_copy_capture_manager_v1 *image_copy_capture_mgr;
	struct wlr_ext_output_image_capture_source_manager_v1 *output_capture_source_mgr;

	struct tp_xdg_output_manager *xdg_output_mgr;
	struct wlr_output_manager_v1 *output_mgr;
	struct tp_listener output_mgr_apply;
	struct tp_listener output_mgr_test;
	struct wlr_gamma_control_manager_v1 *gamma_mgr;
	struct tp_listener gamma_set;
	struct wlr_text_input_manager_v3 *text_input_mgr;
	struct wlr_input_method_manager_v2 *input_method_mgr;
	struct tp_text_input_relay *im_relay;

	struct wlr_xdg_activation_v1 *xdg_activation;
	struct tp_listener request_activate;

	struct wlr_primary_selection_v1_device_manager *primary_selection_mgr;
	struct wlr_data_control_manager_v1 *data_control_mgr;
	struct wlr_ext_data_control_manager_v1 *ext_data_control_mgr;

	struct wlr_xdg_decoration_manager_v1 *xdg_decoration_mgr;
	struct tp_listener new_xdg_decoration;

	struct tp_hw_seat *seat;
	bool (*fixture_apply_keymap)(struct tp_server *);
	struct tp_listener request_cursor;
	struct tp_listener request_set_selection;
	struct tp_listener request_set_primary_selection;
	struct tp_listener request_start_drag;
	struct wlr_cursor_shape_manager_v1 *cursor_shape_mgr;
	struct tp_listener request_cursor_shape;
#endif
};

/* Create every global and module. Returns false (after logging) when the
 * compositor cannot run; tp_server_finish is still safe to call. */
bool tp_server_init(struct tp_server *s);

/* Open the Wayland socket, start the backend and export WAYLAND_DISPLAY. */
bool tp_server_start(struct tp_server *s);
#ifndef TP_NATIVE_PRODUCTION
bool tp_server_init_legacy_fixture(struct tp_server *s);
bool tp_fixture_install_protocols(struct tp_server *s);
#endif

/* After starting a single-output headless server. Consumes fd on failure too. */
bool tp_server_adopt_native_scene(struct tp_server *s, int fd);
void tp_server_finish_native_scene(struct tp_server *s);

/* Run until tp_server_quit or SIGTERM/SIGINT. */
bool tp_server_watch_signals(struct tp_server *s);
int tp_server_dispatch(struct tp_server *s, int timeout_ms);
int tp_server_run(struct tp_server *s);
void tp_server_quit(struct tp_server *s);

/* Set the configuration path used for live reloads (empty = default path). */
void tp_server_set_config_path(struct tp_server *s, const char *path);

/*
 * Reload the Lua configuration in place from s->config_path (or the default
 * path if unset). On success, swaps in the new Lua state and settings,
 * applies live changes, and returns true. On failure, keeps the last good
 * configuration, logs the error, writes a diagnostic to err_buf (if non-NULL),
 * and returns false.
 */
bool tp_server_reload(struct tp_server *s, char *err_buf, size_t err_buf_size);

/* Schedule a coalesced reload on the Wayland idle loop (safe from inside key
 * bindings, Lua callbacks, or event hooks). */
void tp_server_request_reload(struct tp_server *s);

/* Tear down in dependency order. */
void tp_server_finish(struct tp_server *s);

#endif
