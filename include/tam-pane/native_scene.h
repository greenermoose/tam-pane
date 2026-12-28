/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_NATIVE_SCENE_H
#define TAM_PANE_NATIVE_SCENE_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "tam-pane/wire/ime.h"

struct tp_server;
struct tp_monitor;
struct tp_client;
struct tp_wire_scroll;
struct tp_wire_surface;
struct tp_hw_output_event_commit;
struct tp_hw_output_event_present;

const char *tp_server_listen_native(struct tp_server *);
void tp_native_focus_client(struct tp_server *, struct tp_client *);
struct tp_rect;
bool tp_native_layer_usable(const struct tp_monitor *, struct tp_rect *);
bool tp_server_adopt_native_peer(struct tp_server *, int fd, unsigned roles);
bool tp_native_locker_running(const struct tp_server *);
void tp_native_drop_locker(struct tp_server *);
bool tp_native_lock_has_owner(const struct tp_server *);
size_t tp_native_lock_surface_count(const struct tp_server *);
void tp_native_idle_activity(struct tp_server *);
void tp_native_idle_external(struct tp_server *, bool);
bool tp_native_shortcuts_inhibited(const struct tp_server *);
/* The pointer is over the window that holds the inhibitor. */
bool tp_native_mouse_inhibited(struct tp_server *);
void tp_native_frame_begin(struct tp_monitor *);
void tp_native_frame_sample(struct tp_monitor *, struct tp_wire_surface *, bool direct);
void tp_native_frame_sample_cursor(struct tp_monitor *);
void tp_native_frame_failed(struct tp_monitor *);
void tp_native_frame_presented(struct tp_monitor *, const struct tp_hw_output_event_present *);
void tp_native_output_committed(struct tp_monitor *, const struct tp_hw_output_event_commit *);
struct tp_hw_keyboard_modifiers;

void tp_native_outputs_changed(struct tp_server *);
void tp_native_output_removed(struct tp_monitor *);
void tp_native_tags_changed(struct tp_server *);
void tp_native_lock_changed(struct tp_server *);
bool tp_native_has_keyboard_focus(const struct tp_server *);
bool tp_native_has_client_cursor(struct tp_server *);
void tp_native_input_caps(struct tp_server *, uint32_t);
void tp_native_keymap(struct tp_server *);
bool tp_native_ime_owns_key(const struct tp_server *, uint32_t key);
bool tp_native_key(struct tp_server *, uint32_t time, uint32_t key, bool pressed);
bool tp_native_modifiers(struct tp_server *, const struct tp_hw_keyboard_modifiers *);
bool tp_native_drag_active(const struct tp_server *);
/* True when the surface is a member of the given hardware output. */
struct tp_hw_output;
bool tp_native_surface_on_output(const struct tp_server *,
	struct tp_wire_surface *, const struct tp_hw_output *);
/* Test accessors: the grabbing popup window and the surface that receives
 * keys (a grabbing popup or layer before the focused window), or NULL. */
struct tp_wire_window *tp_native_grab_window(const struct tp_server *);
struct tp_wire_surface *tp_native_keyboard_surface(const struct tp_server *);
/* Changes each time keyboard focus moves. */
uint64_t tp_native_focus_generation(const struct tp_server *);
/* Give the named surface keyboard focus (test support). */
void tp_native_focus_surface(struct tp_server *, struct tp_wire_surface *);
bool tp_native_pointer_busy(const struct tp_server *);
bool tp_native_desktop_at(struct tp_server *);
/* A layer surface, such as a bar or panel, is under the pointer. */
bool tp_native_layer_at(struct tp_server *);
/* A panel that took the keyboard still has it. A press elsewhere than on a
 * layer surface dismisses it, as it would a popup. */
bool tp_native_panel_open(const struct tp_server *);
void tp_native_panel_dismiss(struct tp_server *);
/* A bar: a layer surface as wide as its display, on the top or bottom edge. */
struct tp_native_bar {
	struct tp_wire_surface *surface;
	struct tp_monitor *monitor;
	const char *name;
	int32_t x, y, w, h;
	bool bottom;
};
/* The bar under the cursor, unless something else is in front of it. */
bool tp_native_bar_at(struct tp_server *, struct tp_native_bar *);
/* Take the pointer from clients for a bar drag. Closes an open popup, as a
 * press elsewhere would. False while a client holds a button. */
bool tp_native_bar_hold(struct tp_server *, uint32_t time);
/* Draw the bar at y without telling its client. */
void tp_native_bar_draw_at(struct tp_server *, struct tp_wire_surface *, int32_t y);
bool tp_native_pointer_motion(struct tp_server *, uint32_t time);
bool tp_native_pointer_button(struct tp_server *, uint32_t time, uint32_t button, bool pressed);
bool tp_native_pointer_scroll(struct tp_server *, const struct tp_wire_scroll *);
void tp_native_pointer_frame(struct tp_server *);
void tp_native_frame_done(struct tp_monitor *, uint32_t time);
enum tp_wire_ime_insert_result tp_native_ime_insert(struct tp_server *,
	const struct tp_client *expected_focus, const char *text, size_t len);
bool tp_native_set_clipboard_text(struct tp_server *, const char *text, size_t len);

#endif
