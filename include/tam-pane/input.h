/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_INPUT_H
#define TAM_PANE_INPUT_H

#include <stdbool.h>
#include <stdint.h>
#include "tam-pane/platform/native.h"

struct tp_client;
struct tp_monitor;
struct tp_wire_surface;
struct tp_server;
struct tp_hw_input_device;
struct tp_hw_keyboard;
struct tp_hw_surface;

struct tp_keyboard {
	struct tp_list link; /* tp_server.keyboards */
	struct tp_server *server;
	struct tp_hw_keyboard *wlr;
	struct tp_listener destroy;
	bool grouped;
};

/*
 * Native input-device view (P6 0.7.56). kind and name are snapshotted
 * at track time so consumers (devices IPC, focus/caps updates) never
 * dereference the wlroots device for type or name again. The payload
 * stays a wlr_keyboard/wlr_pointer adapter object until the 0.8.4
 * seat cutover replaces wlroots' seat types. Decisions:
 * arch/backend.md.
 */
enum tp_input_device_kind {
	TP_INPUT_DEVICE_KIND_KEYBOARD,
	TP_INPUT_DEVICE_KIND_POINTER,
	TP_INPUT_DEVICE_KIND_TOUCH,
	TP_INPUT_DEVICE_KIND_TABLET,
	TP_INPUT_DEVICE_KIND_TABLET_PAD,
	TP_INPUT_DEVICE_KIND_SWITCH,
	TP_INPUT_DEVICE_KIND_OTHER,
};

struct tp_input_device {
	struct tp_list link; /* tp_server.input_devices */
	struct tp_hw_input_device *wlr;
	enum tp_input_device_kind kind;
	char name[128];
	struct tp_listener destroy;
};

/* Seat, device discovery and seat requests (input.c). */
bool tp_input_init(struct tp_server *s);
void tp_input_finish(struct tp_server *s);
void tp_input_devices_finish(struct tp_server *s);
void tp_input_update_caps(struct tp_server *s);
const char *tp_input_device_type_name(int type);
enum tp_input_device_kind tp_input_device_kind_from_wlr(int wlr_type);
const char *tp_input_device_kind_name(enum tp_input_device_kind kind);
uint32_t tp_wlr_mods_to_tp(uint32_t wlr_mods);

/* Keyboards (keyboard.c). */
bool tp_keyboards_init(struct tp_server *s);
void tp_keyboard_add(struct tp_server *s, struct tp_hw_input_device *dev);
void tp_keyboards_finish(struct tp_server *s);
void tp_keyboards_apply_settings(struct tp_server *s);
bool tp_keyboard_next_layout(struct tp_server *s, const char *name);
bool tp_keyboard_send_key(struct tp_server *s, uint32_t mods,
						  uint32_t sym);
void tp_keyboard_enter_popup(struct tp_server *s, struct tp_hw_surface *surface);
void tp_keyboard_enter(struct tp_server *s, struct tp_hw_surface *surface);
void tp_keyboard_cancel_pending_releases(struct tp_server *s);
bool tp_keyboard_key_consumed(const struct tp_server *s, uint32_t code);

/* Cursor and pointer devices (pointer.c). */
bool tp_pointer_init(struct tp_server *s);
void tp_pointer_finish(struct tp_server *s);
void tp_pointer_add(struct tp_server *s, struct tp_hw_input_device *dev);
void tp_pointer_apply_settings(struct tp_server *s);
/* Re-load the current cursor image at the current maximum output scale
 * (P6 0.7.13). Called when outputs arrive, leave, or change scale. */
void tp_pointer_refresh_cursor(struct tp_server *s);
/* Mark the named theme cursor as not live (P6 0.7.45). Call when a
 * client attaches a surface cursor via wl_pointer.set_cursor. */
void tp_pointer_set_shape(struct tp_server *, uint32_t shape);
void tp_pointer_invalidate_named_cursor(struct tp_server *s);

/* Re-send pointer focus after windows move under a still cursor. */
void tp_pointer_refocus(struct tp_server *s, uint32_t time_msec);
/* The same, stamped with the current CLOCK_MONOTONIC time. */
void tp_pointer_refocus_now(struct tp_server *s);

/* End an active pointer grab if it belongs to `c` (or any client when NULL). */
void tp_pointer_cancel_grab(struct tp_server *s, struct tp_client *c);
/* End a grab of a window or bar on monitor m. */
void tp_pointer_cancel_grab_on(struct tp_server *s, const struct tp_monitor *m);
/* End a drag of this bar, because it moved, resized or closed. */
void tp_pointer_cancel_bar(struct tp_server *s, const struct tp_wire_surface *bar);

#endif
