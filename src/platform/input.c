/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/input.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void device_init(struct tp_hw_input_device *dev, enum tp_hw_input_device_type type,
	const char *name) {
	dev->type = type;
	dev->name = strdup(name ? name : "unknown");
	tp_signal_init(&dev->events.destroy);
}

static void device_finish(struct tp_hw_input_device *dev) {
	tp_signal_emit_mutable(&dev->events.destroy, dev);
	free(dev->name);
	dev->name = NULL;
}

struct tp_hw_pointer *tp_hw_pointer_from_input_device(struct tp_hw_input_device *dev) {
	return dev && dev->type == TP_HW_INPUT_DEVICE_POINTER ? (struct tp_hw_pointer *)dev : NULL;
}

void tp_hw_pointer_init(struct tp_hw_pointer *p, const struct tp_hw_pointer_impl *impl,
	const char *name) {
	*p = (struct tp_hw_pointer){.impl = impl};
	device_init(&p->base, TP_HW_INPUT_DEVICE_POINTER, name);
	tp_signal_init(&p->events.motion);
	tp_signal_init(&p->events.motion_absolute);
	tp_signal_init(&p->events.button);
	tp_signal_init(&p->events.axis);
	tp_signal_init(&p->events.frame);
}

void tp_hw_pointer_notify_button(struct tp_hw_pointer *p, struct tp_hw_pointer_button_event *ev) {
	if (ev->button >= KEY_CNT)
		return;
	uint64_t mask = UINT64_C(1) << (ev->button % 64);
	uint64_t *bits = &p->buttons[ev->button / 64];
	if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED)
		*bits |= mask;
	else if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED)
		*bits &= ~mask;
	else
		return;
	tp_signal_emit_mutable(&p->events.button, ev);
}

void tp_hw_pointer_finish(struct tp_hw_pointer *p) {
	struct timespec now = {0};
	clock_gettime(CLOCK_MONOTONIC, &now);
	bool changed = false;
	for (size_t i = 0; i < sizeof(p->buttons) / sizeof(*p->buttons); i++) {
		while (p->buttons[i]) {
			struct tp_hw_pointer_button_event ev = {
				.pointer = p, .button = i * 64 + __builtin_ctzll(p->buttons[i]),
				.state = WL_POINTER_BUTTON_STATE_RELEASED,
				.time_msec = (uint32_t)now.tv_sec * 1000u + now.tv_nsec / 1000000,
			};
			tp_hw_pointer_notify_button(p, &ev);
			changed = true;
		}
	}
	if (changed)
		tp_signal_emit_mutable(&p->events.frame, p);
	device_finish(&p->base);
	free(p->output_name);
	p->output_name = NULL;
}

/* cursor-shape-v1.xml orders CSS names from 1. The two non-CSS names
 * arrived with version 2. */
const char *tp_hw_cursor_shape_v1_name(uint32_t shape) {
	static const char *const names[] = {
		NULL, "default", "context-menu", "help", "pointer", "progress", "wait",
		"cell", "crosshair", "text", "vertical-text", "alias", "copy", "move",
		"no-drop", "not-allowed", "grab", "grabbing", "e-resize", "n-resize",
		"ne-resize", "nw-resize", "s-resize", "se-resize", "sw-resize", "w-resize",
		"ew-resize", "ns-resize", "nesw-resize", "nwse-resize", "col-resize",
		"row-resize", "all-scroll", "zoom-in", "zoom-out", "dnd-ask", "all-resize",
	};
	return shape < sizeof(names) / sizeof(*names) ? names[shape] : NULL;
}

struct tp_hw_keyboard *tp_hw_keyboard_from_input_device(struct tp_hw_input_device *dev) {
	return dev && dev->type == TP_HW_INPUT_DEVICE_KEYBOARD ? (struct tp_hw_keyboard *)dev : NULL;
}

void tp_hw_keyboard_init(struct tp_hw_keyboard *kb, const struct tp_hw_keyboard_impl *impl,
	const char *name) {
	*kb = (struct tp_hw_keyboard){.impl = impl};
	device_init(&kb->base, TP_HW_INPUT_DEVICE_KEYBOARD, name);
	tp_signal_init(&kb->events.key);
	tp_signal_init(&kb->events.modifiers);
}

void tp_hw_keyboard_finish(struct tp_hw_keyboard *kb) {
	if (kb->group)
		tp_hw_keyboard_group_remove_keyboard(kb->group, kb);
	device_finish(&kb->base);
}

void tp_hw_keyboard_set_repeat_info(struct tp_hw_keyboard *kb, int32_t rate, int32_t delay) {
	kb->repeat_info.rate = rate;
	kb->repeat_info.delay = delay;
}

void tp_hw_keyboard_led_update(struct tp_hw_keyboard *kb, uint32_t leds) {
	if (kb->impl && kb->impl->led_update)
		kb->impl->led_update(kb, leds);
}

uint32_t tp_hw_keyboard_get_modifiers(const struct tp_hw_keyboard *kb) {
	return kb->modifiers.depressed | kb->modifiers.latched | kb->modifiers.locked;
}

static void publish_modifiers(struct tp_hw_keyboard *kb, struct tp_hw_keyboard_modifiers mods) {
	const struct tp_hw_keyboard_modifiers *old = &kb->modifiers;
	if (old->depressed == mods.depressed && old->latched == mods.latched &&
			old->locked == mods.locked && old->group == mods.group)
		return;
	kb->modifiers = mods;
	tp_signal_emit_mutable(&kb->events.modifiers, kb);
}

void tp_hw_keyboard_notify_modifiers(struct tp_hw_keyboard *kb, uint32_t depressed,
	uint32_t latched, uint32_t locked, uint32_t group) {
	struct tp_hw_keyboard_modifiers mods = {depressed, latched, locked, group};
	/* Nested input supplies authoritative masks. Physical input updates the
	 * group directly after dispatch, through the compositor keymap. */
	if (kb->group)
		publish_modifiers(&kb->group->keyboard, mods);
	publish_modifiers(kb, mods);
}

/* Only held keys need enumeration on focus changes and nested leave.
 * Insertion and removal touch at most the number currently down. */
static bool set_key(struct tp_hw_keyboard *kb, uint32_t code, bool pressed) {
	for (size_t i = 0; i < kb->num_keycodes; i++) {
		if (kb->keycodes[i] != code)
			continue;
		if (pressed)
			return false;
		kb->keycodes[i] = kb->keycodes[--kb->num_keycodes];
		return true;
	}
	if (!pressed)
		return false;
	kb->keycodes[kb->num_keycodes++] = code;
	return true;
}

void tp_hw_keyboard_notify_key(struct tp_hw_keyboard *kb, struct tp_hw_keyboard_key_event *ev) {
	if (ev->keycode >= KEY_CNT || (ev->state != WL_KEYBOARD_KEY_STATE_PRESSED &&
			ev->state != WL_KEYBOARD_KEY_STATE_RELEASED))
		return;
	bool pressed = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	if (!set_key(kb, ev->keycode, pressed))
		return;
	struct tp_hw_keyboard_group *group = kb->group;
	if (group) {
		size_t *count = &group->holders[ev->keycode];
		if (pressed ? (*count)++ == 0 : --*count == 0) {
			set_key(&group->keyboard, ev->keycode, pressed);
			tp_signal_emit_mutable(&group->keyboard.events.key, ev);
		}
	}
	tp_signal_emit_mutable(&kb->events.key, ev);
}

static void group_leds(struct tp_hw_keyboard *kb, uint32_t leds) {
	struct tp_hw_keyboard_group *group = tp_container_of(kb, group, keyboard);
	struct tp_hw_keyboard *member;
	tp_list_for_each(member, &group->devices, link)
		tp_hw_keyboard_led_update(member, leds);
}

struct tp_hw_keyboard_group *tp_hw_keyboard_group_create(void) {
	static const struct tp_hw_keyboard_impl impl = {.name = "group", .led_update = group_leds};
	struct tp_hw_keyboard_group *group = calloc(1, sizeof(*group));
	if (!group)
		return NULL;
	tp_hw_keyboard_init(&group->keyboard, &impl, "seat0");
	tp_list_init(&group->devices);
	tp_signal_init(&group->events.leave);
	return group;
}

bool tp_hw_keyboard_group_add_keyboard(struct tp_hw_keyboard_group *group, struct tp_hw_keyboard *kb) {
	if (kb->group || kb == &group->keyboard || kb->num_keycodes)
		return false;
	kb->group = group;
	tp_list_insert(&group->devices, &kb->link);
	return true;
}

void tp_hw_keyboard_group_remove_keyboard(struct tp_hw_keyboard_group *group, struct tp_hw_keyboard *kb) {
	if (kb->group != group)
		return;
	tp_list_remove(&kb->link);
	kb->group = NULL;
	/* Only the final holder releases a key. Report unplugged keys separately
	 * so that disconnecting a device can never execute release bindings. */
	struct tp_key_list keys;
	keys.count = 0;
	while (kb->num_keycodes) {
		uint32_t code = kb->keycodes[--kb->num_keycodes];
		if (--group->holders[code] == 0) {
			set_key(&group->keyboard, code, false);
			keys.codes[keys.count++] = code;
		}
	}
	if (keys.count)
		tp_signal_emit_mutable(&group->events.leave, &keys);
}

void tp_hw_keyboard_group_destroy(struct tp_hw_keyboard_group *group) {
	struct tp_hw_keyboard *kb, *next;
	tp_list_for_each_safe(kb, next, &group->devices, link)
		tp_hw_keyboard_group_remove_keyboard(group, kb);
	tp_hw_keyboard_finish(&group->keyboard);
	free(group);
}
