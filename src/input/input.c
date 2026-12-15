/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdio.h>
/* The seat, input-device discovery and the seat's client requests. */
#include "tam-pane/bindings.h"
#include "tam-pane/cursor.h"
#include "tam-pane/input.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/server.h"
#include <stdlib.h>
#include <tam.h>
#include "tam-pane/platform/native.h"

uint32_t tp_wlr_mods_to_tp(uint32_t wlr_mods) {
	uint32_t mods = 0;
	if (wlr_mods & TP_HW_MODIFIER_SHIFT)
		mods |= TP_MOD_SHIFT;
	if (wlr_mods & TP_HW_MODIFIER_CTRL)
		mods |= TP_MOD_CTRL;
	if (wlr_mods & TP_HW_MODIFIER_ALT)
		mods |= TP_MOD_ALT;
	if (wlr_mods & TP_HW_MODIFIER_LOGO)
		mods |= TP_MOD_META;
	return mods;
}

static void on_input_device_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_input_device *d = tp_container_of(l, d, destroy);
	tp_list_remove(&d->destroy.link);
	tp_list_remove(&d->link);
	free(d);
}

static struct tp_input_device *track_input_device(struct tp_server *s,
							   struct tp_hw_input_device *dev) {
	struct tp_input_device *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->wlr = dev;
	d->kind = tp_input_device_kind_from_wlr(dev->type);
	snprintf(d->name, sizeof(d->name), "%s", dev->name ? dev->name : "");
	d->destroy.notify = on_input_device_destroy;
	tp_signal_add(&dev->events.destroy, &d->destroy);
	tp_list_insert(s->input_devices.prev, &d->link);
	return d;
}

void tp_input_devices_finish(struct tp_server *s) {
	struct tp_input_device *d, *tmp;
	tp_list_for_each_safe(d, tmp, &s->input_devices, link) {
		tp_list_remove(&d->destroy.link);
		tp_list_remove(&d->link);
		free(d);
	}
}

void tp_input_update_caps(struct tp_server *s) {
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!tp_list_empty(&s->keyboards))
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	tp_native_input_caps(s, caps);
}

/* Registry new-input callback (P6 0.7.56): data is the server. The
 * kind/name snapshot in track_input_device is the native view; the
 * wlr device still goes to keyboard/pointer until the 0.8.4 seat cut. */
static void on_new_input(void *data, struct tp_hw_input_device *dev) {
	struct tp_server *s = data;
	struct tp_input_device *tracked = track_input_device(s, dev);
	enum tp_input_device_kind kind =
		tracked ? tracked->kind : tp_input_device_kind_from_wlr(dev->type);

	switch (kind) {
	case TP_INPUT_DEVICE_KIND_KEYBOARD:
		tp_keyboard_add(s, dev);
		break;
	case TP_INPUT_DEVICE_KIND_POINTER:
		tp_pointer_add(s, dev);
		break;
	default:
		tam_log_debug("input %s: type %d not handled yet",
					  tracked ? tracked->name : "",
					  (int)dev->type);
		break;
	}
	tp_input_update_caps(s);
}

bool tp_input_init(struct tp_server *s) {
	if (!tp_keyboards_init(s))
		return false;
	tp_backend_registry_set_new_input_callback(&s->backends, on_new_input, s);
	return true;
}

void tp_input_finish(struct tp_server *s) {
}
