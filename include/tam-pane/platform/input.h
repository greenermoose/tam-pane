/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Input devices, pointers, keyboards and keyboard groups (0.8.29).
 * Keyboards track only held keys and publish modifier changes once per
 * transition. See arch/platform.md. */
#ifndef TAM_PANE_PLATFORM_INPUT_H
#define TAM_PANE_PLATFORM_INPUT_H

#include "tam-pane/platform/events.h"
#include <linux/input-event-codes.h>
#include <tam_keymap.h>

/* Core Wayland wire values shared with the nested backend. */
enum tp_hw_pointer_axis { WL_POINTER_AXIS_VERTICAL_SCROLL, WL_POINTER_AXIS_HORIZONTAL_SCROLL };
enum tp_hw_pointer_axis_source {
	WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_SOURCE_FINGER,
	WL_POINTER_AXIS_SOURCE_CONTINUOUS, WL_POINTER_AXIS_SOURCE_WHEEL_TILT,
};
enum tp_hw_pointer_axis_relative_direction {
	WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL, WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED,
};
enum tp_hw_pointer_button_state { WL_POINTER_BUTTON_STATE_RELEASED, WL_POINTER_BUTTON_STATE_PRESSED };
enum tp_hw_keyboard_key_state { WL_KEYBOARD_KEY_STATE_RELEASED, WL_KEYBOARD_KEY_STATE_PRESSED };
enum { WL_SEAT_CAPABILITY_POINTER = 1, WL_SEAT_CAPABILITY_KEYBOARD = 2 };
enum { TP_HW_POINTER_AXIS_DISCRETE_STEP = 120 };

enum tp_hw_input_device_type {
	TP_HW_INPUT_DEVICE_KEYBOARD, TP_HW_INPUT_DEVICE_POINTER, TP_HW_INPUT_DEVICE_TOUCH,
	TP_HW_INPUT_DEVICE_TABLET, TP_HW_INPUT_DEVICE_TABLET_PAD, TP_HW_INPUT_DEVICE_SWITCH,
};

struct tp_hw_input_device {
	enum tp_hw_input_device_type type;
	char *name;
	struct { struct tp_signal destroy; } events;
};

struct tp_hw_pointer_impl { const char *name; };
struct tp_hw_pointer {
	struct tp_hw_input_device base;
	const struct tp_hw_pointer_impl *impl;
	char *output_name;
	uint64_t buttons[(KEY_CNT + 63) / 64];
	struct { struct tp_signal motion, motion_absolute, button, axis, frame; } events;
};
struct tp_hw_pointer_motion_event {
	struct tp_hw_pointer *pointer;
	uint32_t time_msec;
	double delta_x, delta_y, unaccel_dx, unaccel_dy;
};
struct tp_hw_pointer_motion_absolute_event {
	struct tp_hw_pointer *pointer;
	uint32_t time_msec;
	double x, y;
};
struct tp_hw_pointer_button_event {
	struct tp_hw_pointer *pointer;
	uint32_t time_msec, button;
	enum tp_hw_pointer_button_state state;
};
struct tp_hw_pointer_axis_event {
	struct tp_hw_pointer *pointer;
	uint32_t time_msec;
	enum tp_hw_pointer_axis_source source;
	enum tp_hw_pointer_axis orientation;
	enum tp_hw_pointer_axis_relative_direction relative_direction;
	double delta;
	int32_t delta_discrete;
};
void tp_hw_pointer_init(struct tp_hw_pointer *, const struct tp_hw_pointer_impl *, const char *);
struct tp_hw_pointer *tp_hw_pointer_from_input_device(struct tp_hw_input_device *);
void tp_hw_pointer_notify_button(struct tp_hw_pointer *, struct tp_hw_pointer_button_event *);
void tp_hw_pointer_finish(struct tp_hw_pointer *);
const char *tp_hw_cursor_shape_v1_name(uint32_t shape);

struct tp_hw_keyboard;
struct tp_hw_keyboard_impl {
	const char *name;
	void (*led_update)(struct tp_hw_keyboard *, uint32_t);
};
struct tp_hw_keyboard_modifiers {
	uint32_t depressed, latched, locked, group;
};
struct tp_hw_keyboard_key_event {
	uint32_t time_msec, keycode;
	bool update_state;
	enum tp_hw_keyboard_key_state state;
};
struct tp_hw_keyboard {
	struct tp_hw_input_device base;
	const struct tp_hw_keyboard_impl *impl;
	struct tp_hw_keyboard_group *group;
	struct tp_list link;
	struct tp_hw_keyboard_modifiers modifiers;
	struct { int32_t rate, delay; } repeat_info;
	uint16_t keycodes[KEY_CNT];
	size_t num_keycodes;
	struct { struct tp_signal key, modifiers; } events;
};
struct tp_key_list {
	size_t count;
	uint32_t codes[KEY_CNT];
};
struct tp_hw_keyboard_group {
	struct tp_hw_keyboard keyboard;
	struct tp_list devices;
	size_t holders[KEY_CNT];
	struct { struct tp_signal leave; } events;
};
void tp_hw_keyboard_init(struct tp_hw_keyboard *, const struct tp_hw_keyboard_impl *, const char *);
void tp_hw_keyboard_finish(struct tp_hw_keyboard *);
struct tp_hw_keyboard *tp_hw_keyboard_from_input_device(struct tp_hw_input_device *);
uint32_t tp_hw_keyboard_get_modifiers(const struct tp_hw_keyboard *);
void tp_hw_keyboard_set_repeat_info(struct tp_hw_keyboard *, int32_t rate, int32_t delay);
void tp_hw_keyboard_led_update(struct tp_hw_keyboard *, uint32_t leds);
void tp_hw_keyboard_notify_key(struct tp_hw_keyboard *, struct tp_hw_keyboard_key_event *);
void tp_hw_keyboard_notify_modifiers(struct tp_hw_keyboard *, uint32_t depressed,
	uint32_t latched, uint32_t locked, uint32_t group);
struct tp_hw_keyboard_group *tp_hw_keyboard_group_create(void);
void tp_hw_keyboard_group_destroy(struct tp_hw_keyboard_group *);
bool tp_hw_keyboard_group_add_keyboard(struct tp_hw_keyboard_group *, struct tp_hw_keyboard *);
void tp_hw_keyboard_group_remove_keyboard(struct tp_hw_keyboard_group *, struct tp_hw_keyboard *);

enum {
	TP_HW_MODIFIER_SHIFT = TAM_KEYMAP_MOD_SHIFT, TP_HW_MODIFIER_CAPS = TAM_KEYMAP_MOD_LOCK,
	TP_HW_MODIFIER_CTRL = TAM_KEYMAP_MOD_CTRL, TP_HW_MODIFIER_ALT = TAM_KEYMAP_MOD_MOD1,
	TP_HW_MODIFIER_MOD2 = TAM_KEYMAP_MOD_MOD2, TP_HW_MODIFIER_LOGO = TAM_KEYMAP_MOD_MOD4,
	TP_HW_LED_CAPS_LOCK = TAM_KEYMAP_LED_CAPS, TP_HW_LED_NUM_LOCK = TAM_KEYMAP_LED_NUM,
	TP_HW_LED_SCROLL_LOCK = TAM_KEYMAP_LED_SCROLL,
};

typedef tam_keysym_t tp_keysym_t;
#define TP_KEYSYM_Alt_L TAM_KEYSYM_Alt_L
#define TP_KEYSYM_Alt_R TAM_KEYSYM_Alt_R
#define TP_KEYSYM_BackSpace TAM_KEYSYM_BackSpace
#define TP_KEYSYM_Caps_Lock TAM_KEYSYM_Caps_Lock
#define TP_KEYSYM_Control_L TAM_KEYSYM_Control_L
#define TP_KEYSYM_Control_R TAM_KEYSYM_Control_R
#define TP_KEYSYM_Down TAM_KEYSYM_Down
#define TP_KEYSYM_Escape TAM_KEYSYM_Escape
#define TP_KEYSYM_ISO_Level3_Shift TAM_KEYSYM_ISO_Level3_Shift
#define TP_KEYSYM_KP_Enter TAM_KEYSYM_KP_Enter
#define TP_KEYSYM_Meta_L TAM_KEYSYM_Meta_L
#define TP_KEYSYM_Meta_R TAM_KEYSYM_Meta_R
#define TP_KEYSYM_NoSymbol TAM_KEYSYM_NO_SYMBOL
#define TP_KEYSYM_Page_Down TAM_KEYSYM_Next
#define TP_KEYSYM_Page_Up TAM_KEYSYM_Prior
#define TP_KEYSYM_Return TAM_KEYSYM_Return
#define TP_KEYSYM_Shift_L TAM_KEYSYM_Shift_L
#define TP_KEYSYM_Shift_R TAM_KEYSYM_Shift_R
#define TP_KEYSYM_Super_L TAM_KEYSYM_Super_L
#define TP_KEYSYM_Super_R TAM_KEYSYM_Super_R
#define TP_KEYSYM_Up TAM_KEYSYM_Up
#define TP_KEYSYM_XF86Switch_VT_1 TAM_KEYSYM_XF86Switch_VT_1
#define TP_KEYSYM_XF86Switch_VT_12 TAM_KEYSYM_XF86Switch_VT_12
#define TP_KEYSYM_a 'a'
#define TP_KEYSYM_comma TAM_KEYSYM_comma
#define TP_KEYSYM_equal '='
#define TP_KEYSYM_minus TAM_KEYSYM_minus
#define TP_KEYSYM_period TAM_KEYSYM_period
#define TP_KEYSYM_plus TAM_KEYSYM_plus
#define TP_KEYSYM_slash TAM_KEYSYM_slash
#define TP_KEYSYM_space TAM_KEYSYM_space
#define TP_KEYSYM_z 'z'

#endif
