/* SPDX-License-Identifier: GPL-3.0-or-later */
/* wlr_keyboard / wlr_pointer adapters and zero-allocation libinput event
 * translation. */
#include "input_internal.h"
#include <stdio.h>
#include <string.h>
#include <tam.h>

static void kb_led_update(struct wlr_keyboard *wlr_kb, uint32_t wlr_leds) {
	struct tp_input_dev_slot *slot = wl_container_of(wlr_kb, slot, kb);
	if (!slot || !slot->used || !slot->backend)
		return;
	if (slot->backend->ops.led_update)
		slot->backend->ops.led_update(slot->backend->ops_ctx,
			slot->li_dev, wlr_leds);
}

static const struct wlr_keyboard_impl tp_kb_impl = {
	.name = "tam-libinput-keyboard",
	.led_update = kb_led_update,
};

static const struct wlr_pointer_impl tp_ptr_impl = {
	.name = "tam-libinput-pointer",
};

void tp_input_configure_device(struct libinput_device *dev) {
	if (!dev)
		return;
	if (libinput_device_config_tap_get_finger_count(dev) > 0) {
		libinput_device_config_tap_set_enabled(dev, LIBINPUT_CONFIG_TAP_ENABLED);
	}
	if (libinput_device_config_dwt_is_available(dev)) {
		libinput_device_config_dwt_set_enabled(dev, LIBINPUT_CONFIG_DWT_ENABLED);
	}
}

struct tp_input_dev_slot *tp_input_slot_register(struct tp_input_backend *b,
	struct libinput_device *li_dev, const char *name,
	bool has_kb, bool has_ptr) {
	if (!b || (!has_kb && !has_ptr))
		return NULL;

	struct tp_input_dev_slot *slot = NULL;
	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (!b->devices[i].used) {
			slot = &b->devices[i];
			break;
		}
	}
	if (!slot) {
		tam_log_warn("tam input: device table full (%d); ignoring '%s'",
			TP_INPUT_MAX_DEVICES, name ? name : "?");
		return NULL;
	}

	memset(slot, 0, sizeof(*slot));
	slot->used = true;
	slot->backend = b;
	slot->li_dev = li_dev;
	snprintf(slot->name, sizeof(slot->name), "%s",
		(name && *name) ? name : "unknown");

	if (has_kb) {
		slot->has_kb = true;
		wlr_keyboard_init(&slot->kb, &tp_kb_impl, slot->name);
		wl_signal_emit_mutable(&b->wlr.events.new_input, &slot->kb.base);
	}
	if (has_ptr) {
		slot->has_ptr = true;
		wlr_pointer_init(&slot->ptr, &tp_ptr_impl, slot->name);
		wl_signal_emit_mutable(&b->wlr.events.new_input, &slot->ptr.base);
	}
	return slot;
}

void tp_input_slot_destroy(struct tp_input_dev_slot *slot) {
	if (!slot || !slot->used)
		return;
	if (slot->has_kb) {
		wlr_keyboard_finish(&slot->kb);
		slot->has_kb = false;
	}
	if (slot->has_ptr) {
		wlr_pointer_finish(&slot->ptr);
		slot->has_ptr = false;
	}
	slot->li_dev = NULL;
	slot->backend = NULL;
	slot->used = false;
}

void tp_input_emit_key(struct tp_input_dev_slot *slot, uint32_t time_msec,
	uint32_t keycode, bool pressed) {
	if (!slot || !slot->used || !slot->has_kb)
		return;
	struct wlr_keyboard_key_event kev = {
		.time_msec = time_msec,
		.keycode = keycode,
		.update_state = true,
		.state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED
						 : WL_KEYBOARD_KEY_STATE_RELEASED,
	};
	wlr_keyboard_notify_key(&slot->kb, &kev);
}

void tp_input_emit_motion(struct tp_input_dev_slot *slot, uint32_t time_msec,
	double dx, double dy, double unaccel_dx, double unaccel_dy) {
	if (!slot || !slot->used || !slot->has_ptr)
		return;
	struct wlr_pointer_motion_event mev = {
		.pointer = &slot->ptr,
		.time_msec = time_msec,
		.delta_x = dx,
		.delta_y = dy,
		.unaccel_dx = unaccel_dx,
		.unaccel_dy = unaccel_dy,
	};
	wl_signal_emit_mutable(&slot->ptr.events.motion, &mev);
	wl_signal_emit_mutable(&slot->ptr.events.frame, &slot->ptr);
}

void tp_input_emit_motion_abs(struct tp_input_dev_slot *slot, uint32_t time_msec,
	double x, double y) {
	if (!slot || !slot->used || !slot->has_ptr)
		return;
	struct wlr_pointer_motion_absolute_event mev = {
		.pointer = &slot->ptr,
		.time_msec = time_msec,
		.x = x,
		.y = y,
	};
	wl_signal_emit_mutable(&slot->ptr.events.motion_absolute, &mev);
	wl_signal_emit_mutable(&slot->ptr.events.frame, &slot->ptr);
}

void tp_input_emit_button(struct tp_input_dev_slot *slot, uint32_t time_msec,
	uint32_t button, bool pressed) {
	if (!slot || !slot->used || !slot->has_ptr)
		return;
	struct wlr_pointer_button_event bev = {
		.pointer = &slot->ptr,
		.time_msec = time_msec,
		.button = button,
		.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED
						 : WL_POINTER_BUTTON_STATE_RELEASED,
	};
	wlr_pointer_notify_button(&slot->ptr, &bev);
	wl_signal_emit_mutable(&slot->ptr.events.frame, &slot->ptr);
}

void tp_input_emit_axis(struct tp_input_dev_slot *slot, uint32_t time_msec,
	enum wl_pointer_axis_source source, enum wl_pointer_axis orientation,
	double delta, int32_t delta_discrete) {
	if (!slot || !slot->used || !slot->has_ptr)
		return;
	struct wlr_pointer_axis_event aev = {
		.pointer = &slot->ptr,
		.time_msec = time_msec,
		.source = source,
		.orientation = orientation,
		.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL,
		.delta = delta,
		.delta_discrete = delta_discrete,
	};
	wl_signal_emit_mutable(&slot->ptr.events.axis, &aev);
}

void tp_input_emit_frame(struct tp_input_dev_slot *slot) {
	if (!slot || !slot->used || !slot->has_ptr)
		return;
	wl_signal_emit_mutable(&slot->ptr.events.frame, &slot->ptr);
}

static void handle_pointer_scroll(struct tp_input_dev_slot *slot,
	struct libinput_event_pointer *pev, enum wl_pointer_axis_source source,
	bool is_wheel) {
	static const struct {
		enum libinput_pointer_axis li_axis;
		enum wl_pointer_axis wl_axis;
	} axes[2] = {
		{LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL,
		 WL_POINTER_AXIS_VERTICAL_SCROLL},
		{LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL,
		 WL_POINTER_AXIS_HORIZONTAL_SCROLL},
	};

	uint32_t time_msec = libinput_event_pointer_get_time(pev);
	bool emitted = false;
	for (size_t i = 0; i < 2; ++i) {
		if (!libinput_event_pointer_has_axis(pev, axes[i].li_axis))
			continue;
		double delta =
			libinput_event_pointer_get_scroll_value(pev, axes[i].li_axis);
		int32_t discrete = is_wheel
			? (int32_t)libinput_event_pointer_get_scroll_value_v120(
				pev, axes[i].li_axis)
			: 0;
		tp_input_emit_axis(slot, time_msec, source, axes[i].wl_axis,
			delta, discrete);
		emitted = true;
	}
	if (emitted)
		tp_input_emit_frame(slot);
}

void tp_input_handle_li_event(struct tp_input_backend *b,
	struct libinput_event *ev) {
	if (!b || !ev)
		return;
	enum libinput_event_type type = libinput_event_get_type(ev);
	struct libinput_device *li_dev = libinput_event_get_device(ev);

	switch (type) {
	case LIBINPUT_EVENT_DEVICE_ADDED: {
		if (!li_dev)
			break;
		tp_input_configure_device(li_dev);
		bool has_kb = libinput_device_has_capability(
			li_dev, LIBINPUT_DEVICE_CAP_KEYBOARD);
		bool has_ptr = libinput_device_has_capability(
			li_dev, LIBINPUT_DEVICE_CAP_POINTER);
		if (!has_kb && !has_ptr)
			break;
		const char *name = libinput_device_get_name(li_dev);
		struct tp_input_dev_slot *slot =
			tp_input_slot_register(b, li_dev, name, has_kb, has_ptr);
		if (slot) {
			libinput_device_ref(li_dev);
			libinput_device_set_user_data(li_dev, slot);
		}
		break;
	}
	case LIBINPUT_EVENT_DEVICE_REMOVED: {
		if (!li_dev)
			break;
		struct tp_input_dev_slot *slot = libinput_device_get_user_data(li_dev);
		if (slot) {
			tp_input_slot_destroy(slot);
			libinput_device_set_user_data(li_dev, NULL);
			libinput_device_unref(li_dev);
		}
		break;
	}
	case LIBINPUT_EVENT_KEYBOARD_KEY: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_keyboard *kev =
			libinput_event_get_keyboard_event(ev);
		if (!slot || !kev)
			break;
		tp_input_emit_key(slot, libinput_event_keyboard_get_time(kev),
			libinput_event_keyboard_get_key(kev),
			libinput_event_keyboard_get_key_state(kev) ==
				LIBINPUT_KEY_STATE_PRESSED);
		break;
	}
	case LIBINPUT_EVENT_POINTER_MOTION: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (!slot || !pev)
			break;
		tp_input_emit_motion(slot, libinput_event_pointer_get_time(pev),
			libinput_event_pointer_get_dx(pev),
			libinput_event_pointer_get_dy(pev),
			libinput_event_pointer_get_dx_unaccelerated(pev),
			libinput_event_pointer_get_dy_unaccelerated(pev));
		break;
	}
	case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (!slot || !pev)
			break;
		tp_input_emit_motion_abs(slot, libinput_event_pointer_get_time(pev),
			libinput_event_pointer_get_absolute_x_transformed(pev, 1),
			libinput_event_pointer_get_absolute_y_transformed(pev, 1));
		break;
	}
	case LIBINPUT_EVENT_POINTER_BUTTON: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (!slot || !pev)
			break;
		tp_input_emit_button(slot, libinput_event_pointer_get_time(pev),
			libinput_event_pointer_get_button(pev),
			libinput_event_pointer_get_button_state(pev) ==
				LIBINPUT_BUTTON_STATE_PRESSED);
		break;
	}
	case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (slot && pev)
			handle_pointer_scroll(slot, pev, WL_POINTER_AXIS_SOURCE_WHEEL, true);
		break;
	}
	case LIBINPUT_EVENT_POINTER_SCROLL_FINGER: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (slot && pev)
			handle_pointer_scroll(slot, pev, WL_POINTER_AXIS_SOURCE_FINGER, false);
		break;
	}
	case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
		struct tp_input_dev_slot *slot =
			li_dev ? libinput_device_get_user_data(li_dev) : NULL;
		struct libinput_event_pointer *pev =
			libinput_event_get_pointer_event(ev);
		if (slot && pev)
			handle_pointer_scroll(slot, pev,
				WL_POINTER_AXIS_SOURCE_CONTINUOUS, false);
		break;
	}
	default:
		break;
	}
}
