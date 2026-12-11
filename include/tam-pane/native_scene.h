/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_NATIVE_SCENE_H
#define TAM_PANE_NATIVE_SCENE_H

#include <stdbool.h>
#include <stdint.h>

struct tp_server;
struct tp_monitor;
struct tp_wire_scroll;
struct wlr_keyboard_modifiers;

void tp_native_outputs_changed(struct tp_server *);
void tp_native_output_removed(struct tp_monitor *);
void tp_native_lock_changed(struct tp_server *);
bool tp_native_has_keyboard_focus(const struct tp_server *);
bool tp_native_has_client_cursor(struct tp_server *);
void tp_native_input_caps(struct tp_server *, uint32_t);
void tp_native_keymap(struct tp_server *);
bool tp_native_key(struct tp_server *, uint32_t time, uint32_t key, bool pressed);
bool tp_native_modifiers(struct tp_server *, const struct wlr_keyboard_modifiers *);
bool tp_native_pointer_motion(struct tp_server *, uint32_t time);
bool tp_native_pointer_button(struct tp_server *, uint32_t time, uint32_t button, bool pressed);
bool tp_native_pointer_scroll(struct tp_server *, const struct tp_wire_scroll *);
void tp_native_pointer_frame(struct tp_server *);
void tp_native_cursor_frame(struct tp_monitor *, uint32_t time);

#endif
