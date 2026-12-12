/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/input.h"
#include <assert.h>
#include <stdio.h>

struct observations {
	struct tp_listener key, leave, mods, button, frame;
	unsigned keys, leaves, masks, presses, releases, frames;
};

static void key(struct tp_listener *l, void *data) {
	struct observations *o = tp_container_of(l, o, key);
	const struct tp_hw_keyboard_key_event *ev = data;
	assert(ev->keycode == KEY_LEFTSHIFT || ev->keycode == KEY_A);
	o->keys++;
}

static void leave(struct tp_listener *l, void *data) {
	struct observations *o = tp_container_of(l, o, leave);
	const struct tp_key_list *keys = data;
	assert(keys->count == 1 && keys->codes[0] == KEY_LEFTSHIFT);
	o->leaves++;
}

static void mods(struct tp_listener *l, void *data) {
	struct observations *o = tp_container_of(l, o, mods);
	const struct tp_hw_keyboard *kb = data;
	assert(kb->modifiers.group == 2);
	assert(tp_hw_keyboard_get_modifiers(kb) == (TP_HW_MODIFIER_SHIFT | TP_HW_MODIFIER_CTRL));
	o->masks++;
}

static void button(struct tp_listener *l, void *data) {
	struct observations *o = tp_container_of(l, o, button);
	const struct tp_hw_pointer_button_event *ev = data;
	if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED)
		o->presses++;
	else
		o->releases++;
}

static void frame(struct tp_listener *l, void *data) {
	(void)data;
	struct observations *o = tp_container_of(l, o, frame);
	o->frames++;
}

int main(void) {
	struct observations o = {
		.key.notify = key, .leave.notify = leave, .mods.notify = mods,
		.button.notify = button, .frame.notify = frame,
	};
	struct tp_hw_keyboard_group *group = tp_hw_keyboard_group_create();
	assert(group);
	struct tp_hw_keyboard a, b;
	tp_hw_keyboard_init(&a, NULL, "physical");
	tp_hw_keyboard_init(&b, NULL, "nested");
	assert(tp_hw_keyboard_group_add_keyboard(group, &a));
	assert(tp_hw_keyboard_group_add_keyboard(group, &b));
	assert(!tp_hw_keyboard_group_add_keyboard(group, &a));
	tp_signal_add(&group->keyboard.events.key, &o.key);
	tp_signal_add(&group->keyboard.events.modifiers, &o.mods);
	tp_signal_add(&group->events.leave, &o.leave);

	struct tp_hw_keyboard_key_event ev = {
		.keycode = KEY_LEFTSHIFT, .state = WL_KEYBOARD_KEY_STATE_PRESSED, .update_state = true,
	};
	tp_hw_keyboard_notify_key(&a, &ev);
	tp_hw_keyboard_notify_key(&a, &ev);
	ev.update_state = false;
	tp_hw_keyboard_notify_key(&b, &ev);
	assert(o.keys == 1 && group->keyboard.num_keycodes == 1);
	tp_hw_keyboard_notify_modifiers(&b, TP_HW_MODIFIER_SHIFT, TP_HW_MODIFIER_CTRL, 0, 2);
	tp_hw_keyboard_notify_modifiers(&b, TP_HW_MODIFIER_SHIFT, TP_HW_MODIFIER_CTRL, 0, 2);
	assert(o.masks == 1);
	tp_hw_keyboard_finish(&b);
	assert(!o.leaves && group->keyboard.num_keycodes == 1);
	ev.keycode = UINT32_MAX;
	tp_hw_keyboard_notify_key(&a, &ev);
	ev.keycode = KEY_A;
	tp_hw_keyboard_notify_key(&a, &ev);
	ev.state = WL_KEYBOARD_KEY_STATE_RELEASED;
	tp_hw_keyboard_notify_key(&a, &ev);
	tp_hw_keyboard_notify_key(&a, &ev);
	assert(o.keys == 3);
	tp_hw_keyboard_finish(&a);
	assert(o.leaves == 1 && group->keyboard.num_keycodes == 0);
	tp_list_remove(&o.key.link);
	tp_list_remove(&o.mods.link);
	tp_list_remove(&o.leave.link);
	tp_hw_keyboard_group_destroy(group);

	struct tp_hw_pointer p;
	tp_hw_pointer_init(&p, NULL, "mouse");
	tp_signal_add(&p.events.button, &o.button);
	tp_signal_add(&p.events.frame, &o.frame);
	struct tp_hw_pointer_button_event click = {
		.pointer = &p, .button = BTN_LEFT, .state = WL_POINTER_BUTTON_STATE_PRESSED,
	};
	tp_hw_pointer_notify_button(&p, &click);
	click.button = BTN_RIGHT;
	tp_hw_pointer_notify_button(&p, &click);
	tp_hw_pointer_finish(&p);
	assert(o.presses == 2 && o.releases == 2 && o.frames == 1);
	tp_list_remove(&o.button.link);
	tp_list_remove(&o.frame.link);
	puts("platform input: duplicate keys, holders, nested masks and device removal passed");
}
