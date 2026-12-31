/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* Exercise input delivery to real Wayland clients on a private compositor. */
#define _GNU_SOURCE
#include "check.h"
#include <assert.h>
#include "tam-pane/capture.h"
#include "tam-pane/chord_overlay.h"
#include "tam-pane/client.h"
#include "test_input_headless_client.h"
#include "tam-pane/input.h"
#include "tam-pane/idle.h"
#include "tam-pane/ipc.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/mirror.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "../src/native_scene_internal.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/server.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/wire/lock_idle.h"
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
#include "tam-pane/scene.h"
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
#include "tam-pane/cursor.h"
#include "tam-pane/output_layout.h"
#include <gbm.h>
#include <glob.h>



/* tests/version.c */
extern const char test_version_reply[];
/* Where things are in Go, from the menu's own corner, in the fixture menu. */
enum {
	GO_RAIL_X = 60, GO_LIST_X = 260,
	GO_LEARN = 3, GO_SYSTEM = 4, GO_ABOUT = 5, /* rail rows, from 0 */
	GO_LOCK = 2, /* after Suspend and Logout */
};
#define GO_ROW_Y(row) (106 + (row) * 34)
struct input_run {
	struct tp_client *c0, *c1;
	struct tp_monitor *m1, *m3, *mon_primary;
	struct tp_server server;
	struct tp_hw_keyboard keyboard;
	struct tp_hw_pointer pointer;
	struct test_client client;
	char lua_cfg[256], lua_dir[64], ipc_sock_path[256];
	struct tp_hw_backend *headless;
};

bool iht_client_roundtrip(struct test_client *client, struct tp_server *host);
bool iht_dock_agents_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, const char *layout, bool bottom);
bool iht_dock_clock_cache(const char *runtime);
bool iht_dock_clock_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom);
bool iht_dock_crowded_layout(const char *path, const char *id, bool bottom);
bool iht_dock_desktop_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *primary, struct tp_monitor *empty, bool bottom_bar);
bool iht_dock_drag_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, struct tp_monitor *other, const char *layout, bool bottom);
bool iht_dock_gear_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *narrow, struct tp_monitor *wide, bool bottom);
bool iht_dock_go_hover_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom);
bool iht_dock_go_rail_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, bool bottom);
bool iht_dock_layer_on_monitor(struct tp_wire_surface *w, struct tp_monitor *m);
bool iht_dock_layer_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *layer, uint32_t seq);
bool iht_dock_layout(const char *path, bool bottom);
bool iht_dock_legacy_select_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_keyboard *keyboard, const char *helper);
bool iht_dock_monitor_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, const char *layout, bool bottom);
bool iht_dock_overlay_pixels(struct tp_wire_surface *layer);
bool iht_dock_park_edge(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_monitor *m, int bar_y);
bool iht_dock_picker_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom);
bool iht_dock_popup_focused(struct tp_server *s, struct tp_wire_surface *popup);
bool iht_dock_prompt_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	const char *dock, bool bottom);
bool iht_dock_redrawn(struct tp_server *s, struct test_client *client,
	struct tp_wire_surface *popup, int x, int y, uint32_t seq);
bool iht_dock_reload(struct tp_server *s, struct test_client *client);
bool iht_dock_settle(struct tp_server *s, struct test_client *client);
bool iht_dock_shortcut_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool bottom);
bool iht_dock_start_height_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard,
	struct tp_monitor *m, const char *dock, bool short_output);
bool iht_dock_surface_pixels(struct tp_wire_surface *w, uint32_t **out,
	int *out_w, int *out_h, uint32_t *out_fmt);
bool iht_dock_tides_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom);
bool iht_dock_version_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout,
	const char *notes, bool bottom);
bool iht_dock_wait_dismissal(struct tp_server *s, struct test_client *client);
bool iht_dock_wait_pixels(struct tp_server *s, struct test_client *client,
	struct tp_monitor *m, int y, uint64_t previous, bool same);
bool iht_dock_weather_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *narrow, struct tp_monitor *other, const char *layout, bool bottom);
bool iht_dock_widget_trial(struct tp_server *s, struct test_client *client,
	struct tp_hw_pointer *pointer, struct tp_hw_keyboard *keyboard, struct tp_monitor *m,
	struct tp_monitor *other, const char *layout, bool bottom);
bool iht_dock_wire_input_nonempty(struct tp_wire_surface *w);
bool iht_dock_wire_is_popup(struct tp_wire_surface *w);
bool iht_dock_write_file(const char *path, const char *text);
bool iht_has_hook_event(const char *prefix);
bool ih_run_controls(struct input_run *run);
bool ih_run_drag(struct input_run *run);
bool ih_run_hooks(struct input_run *run);
bool ih_run_ipc(struct input_run *run);
bool ih_run_keys(struct input_run *run);
bool ih_run_layers(struct input_run *run);
bool ih_run_protocols(struct input_run *run);
bool ih_run_recovery(struct input_run *run);
bool ih_run_shell(struct input_run *run);
bool iht_ipc_test_exchange(struct test_client *tc, struct tp_server *s,
							  const char *path, const char *req, char *out,
							  size_t out_size);
bool iht_ipc_test_insert_text(struct test_client *tc, struct tp_server *s,
								 const char *path, uint64_t wid,
								 const char *text, size_t len,
								 char *out, size_t out_size);
bool iht_key_consumed(struct tp_server *s, uint32_t code);
bool iht_mock_change_vt(struct tp_server *s, unsigned int vt);
bool iht_native_capture_fails(struct tp_server *server,
	struct test_client *capture);
bool iht_pump(struct test_client *client, struct tp_server *server);
bool iht_version_popup_fits(struct tp_wire_surface *popup, struct tp_monitor *m, bool bottom);
bool iht_wait_prompt_command(pid_t pid, int expected, struct tp_server *s,
	struct test_client *client);
const struct tp_wire_layer_state *iht_dock_applet_panel(struct tp_wire_surface *w);
extern char iht_hook_events[32][128];
extern const char *iht_dock_binary;
extern const struct tp_hw_keyboard_impl iht_keyboard_impl;
extern const struct tp_hw_pointer_impl iht_pointer_impl;
extern int iht_hook_event_count;
extern unsigned int iht_last_vt;
int iht_dock_ask(struct tp_server *s, struct test_client *client,
	const char *method, const char *want);
int iht_dock_ask_with(struct tp_server *s, struct test_client *client,
	const char *method, const char *arg, const char *want);
int iht_find_hook_event(const char *prefix);
int iht_ipc_test_connect(const char *path);
int iht_test_bar_drag(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_composer(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_desktop_selector(struct tp_server *s, struct tp_hw_keyboard *keyboard,
		struct tp_hw_pointer *pointer);
int iht_test_dock_popup(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_hw_keyboard *keyboard, const char *dock, const char *menu, const char *preview);
int iht_test_mirror_mode(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer);
int iht_test_native_capture(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_compose(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer, const char *program);
int iht_test_native_data(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_desktop(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_ime(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_lock_idle(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_output_control(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_public(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_native_scene(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_nested_keys(struct tp_server *host, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer, const char *pane);
int iht_test_nested_pointer(struct tp_server *host, struct tp_hw_pointer *pointer,
		const char *pane, float scale);
int iht_test_panel_keyboard(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer);
int iht_test_tiled_drop(struct tp_server *s, struct tp_hw_keyboard *kb,
		struct tp_hw_pointer *pointer);
struct tp_rect iht_dock_card_vertical_bounds(struct tp_wire_surface *surface);
struct tp_rect iht_dock_popup_geometry(struct tp_wire_surface *popup);
struct tp_wire_surface *iht_dock_applet_from_gear(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer, struct tp_monitor *m,
	const char *layout, const char *id, const char *name, bool bottom, int *x, int *y);
struct tp_wire_surface *iht_dock_find_layer_surface(struct tp_server *s,
	const char *name);
struct tp_wire_surface *iht_dock_find_popup_of(struct tp_client *c);
struct tp_wire_surface *iht_dock_hover_panel(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	int x, int y, int inside, uint32_t time);
struct tp_wire_surface *iht_dock_layer_ancestor(struct tp_wire_surface *w);
struct tp_wire_surface *iht_dock_menu_layer(struct tp_server *s);
struct tp_wire_surface *iht_dock_open_at(struct tp_server *s,
	struct test_client *client, struct tp_hw_pointer *pointer,
	struct tp_monitor *m, bool bottom, int *x, int *y);
struct tp_wire_surface *iht_dock_popup_at(struct tp_server *s, int x, int y);
struct tp_wire_surface *iht_dock_replaced(struct tp_server *s,
	struct test_client *client, bool applet, int x, int y);
struct tp_wire_surface *iht_dock_wire_at(struct tp_server *s, int x, int y);
uint32_t iht_dock_wire_seq(struct tp_wire_surface *w);
uint32_t iht_native_capture_pixel(struct tp_server *server,
	struct test_client *capture, unsigned x, unsigned y);
uint64_t iht_dock_bar_pixels(struct tp_server *s, struct tp_monitor *m, int y);
void iht_chord(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl);
void iht_chord_mod(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl, bool alt);
void iht_dock_chord(struct tp_hw_keyboard *keyboard, uint32_t mod, uint32_t key);
void iht_dock_click_in(struct tp_server *s, struct tp_hw_pointer *pointer,
	struct tp_wire_surface *popup, struct tp_monitor *m, int x, int y);
void iht_dock_go_click(struct tp_server *s, struct tp_hw_pointer *pointer, int x, int y);
void iht_dock_key(struct tp_hw_keyboard *keyboard, uint32_t code);
void iht_dock_press(struct tp_server *s, struct tp_hw_pointer *pointer,
	int x, int y, unsigned button);
void iht_emit_button(struct tp_server *s, struct tp_hw_pointer *pointer,
		uint32_t btn, enum tp_hw_pointer_button_state state, uint32_t time);
void iht_emit_motion(struct tp_server *s, struct tp_hw_pointer *pointer,
		double dx, double dy, uint32_t time);
void iht_float_window_at_origin(struct tp_server *server,
	struct test_client *client, const char *app_id, int w, int h);
void iht_native_connect(struct test_client *client, struct tp_server *server,
	unsigned roles, bool public);
void iht_on_hang_alarm(int sig);
void iht_record_hook_spawn(const char *cmd);
void iht_rounds(struct test_client *client, struct tp_server *s);
void iht_send_key(struct tp_hw_keyboard *keyboard, uint32_t code,
		uint32_t state, uint32_t time);
void iht_tap(struct tp_hw_keyboard *keyboard, uint32_t code);
void iht_tap_key(struct tp_hw_keyboard *kb, unsigned int code);
void iht_test_native_seat(struct tp_server *server, struct test_client *native,
	struct test_client *public, struct wl_surface *surface, struct wl_buffer *cursor_buffer,
	struct tp_hw_keyboard *keyboard, struct tp_hw_pointer *pointer);
void iht_watch_desktop_clicks(struct tp_server *s);
