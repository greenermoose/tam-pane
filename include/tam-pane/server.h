/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * The server: one instance holds every piece of compositor state. Modules
 * receive it explicitly; there are no global variables. Each module owns
 * the listeners it sets up here and removes them in its own finish call.
 */
#ifndef TAM_PANE_SERVER_H
#define TAM_PANE_SERVER_H

#include <linux/input-event-codes.h>
#include "tam-pane/actions.h"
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
#include "tam-pane/platform/native.h"

struct tp_color_transform;
struct tp_hw_allocator;
struct tp_hw_backend;
struct tp_cursor;
struct tp_hw_keyboard_group;
struct tp_output_layout;
struct tp_hw_renderer;
struct tp_hw_seat;
struct tp_session;
struct tp_hw_xdg_popup;
struct tp_chord_overlay;
struct tp_wallpaper;
struct tp_client;
struct tp_ipc_server;
struct tp_layer_surface;
struct tp_lua;
struct tp_monitor;
struct tp_scene_node;
struct tp_visuals;

/* Interactive pointer drag state (explicit in tp_server, no globals). */
enum tp_grab_mode {
	TP_GRAB_NONE,
	TP_GRAB_MOVE,
	TP_GRAB_RESIZE,
	TP_GRAB_BAR, /* a bar, between the top and bottom edges */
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
	/* TP_GRAB_BAR has no client. start_geom is the bar's resting box. */
	struct tp_wire_surface *bar;
	struct tp_monitor *bar_monitor;
	bool from_bottom, to_bottom;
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
	struct tp_actions actions;
	struct tp_chord_state chord;
	struct tp_chord_overlay *chord_overlay;
	struct tp_wallpaper *wallpaper;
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
	struct tp_tagview desktop_tuple, desktop_mirror;
	struct tp_monitor *mirror_lead[TP_TAG_SLOTS]; /* see mirror.h */
	unsigned int desktop_outputs;
	struct tp_list parked_monitors; /* tp_parked_monitor.link, newest first */
	struct tp_monitor *selmon;	/* monitor that receives new windows */
	struct tp_monitor *cursor_mon; /* last monitor observed under the cursor */
	struct tp_listener layout_change;

	struct tp_launches *launches; /* programs that are starting (launch.h) */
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
	/* Action ID pending release for held text-macro chords, or empty. */
	char kb_release_action[KEY_CNT][TAM_ACTIONS_MAX_ID + 1];
	/* For a release binding with no press partner: where the keys went. */
	bool kb_release_lone[KEY_CNT];
	uint64_t kb_release_focus[KEY_CNT];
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

	int screen_fd;
	char screen_buf[128];
	size_t screen_len;
	int screen_retry_timer;
	int screen_retry_left;

};

/* Create every global and module. Returns false (after logging) when the
 * compositor cannot run; tp_server_finish is still safe to call. */
bool tp_server_init(struct tp_server *s);

/* Open the Wayland socket, start the backend and export WAYLAND_DISPLAY. */
bool tp_server_start(struct tp_server *s);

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
