/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/backend.h"
#include "../src/backend/input_internal.h"
#include <arpa/inet.h>
#include <assert.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_pointer.h>
#include <xkbcommon/xkbcommon.h>

/* ---- Fake tp_input_ops ---- */

struct fake_input {
	char scan_list[8][TP_INPUT_PATH_MAX];
	int scan_count;
	int scan_calls;
	int add_calls;
	int remove_calls;
	char last_added[TP_INPUT_PATH_MAX];
	char last_removed[TP_INPUT_PATH_MAX];
	int suspend_calls;
	int resume_calls;
	int dispatch_calls;
	int led_calls;
	uint32_t last_leds;
};

static int f_scan(void *ctx, char paths[][TP_INPUT_PATH_MAX], size_t max_paths) {
	struct fake_input *f = ctx;
	f->scan_calls++;
	int n = f->scan_count;
	if ((size_t)n > max_paths)
		n = (int)max_paths;
	for (int i = 0; i < n; ++i)
		snprintf(paths[i], TP_INPUT_PATH_MAX, "%s", f->scan_list[i]);
	return n;
}

static int f_add_path(void *ctx, const char *path) {
	struct fake_input *f = ctx;
	f->add_calls++;
	snprintf(f->last_added, sizeof(f->last_added), "%s", path);
	return 0;
}

static void f_remove_path(void *ctx, const char *path) {
	struct fake_input *f = ctx;
	f->remove_calls++;
	snprintf(f->last_removed, sizeof(f->last_removed), "%s", path);
}

static int f_suspend(void *ctx) {
	struct fake_input *f = ctx;
	f->suspend_calls++;
	return 0;
}

static int f_resume(void *ctx) {
	struct fake_input *f = ctx;
	f->resume_calls++;
	return 0;
}

static int f_dispatch(void *ctx) {
	struct fake_input *f = ctx;
	f->dispatch_calls++;
	return 0;
}

static void f_led_update(void *ctx, void *li_dev, uint32_t wlr_leds) {
	(void)li_dev;
	struct fake_input *f = ctx;
	f->led_calls++;
	f->last_leds = wlr_leds;
}

static const struct tp_input_ops fake_ops = {
	.scan_devices = f_scan,
	.add_path = f_add_path,
	.remove_path = f_remove_path,
	.suspend = f_suspend,
	.resume = f_resume,
	.dispatch = f_dispatch,
	.led_update = f_led_update,
};

/* ---- Test listeners ---- */

struct dev_capture {
	struct wlr_keyboard *kb;
	struct wlr_pointer *ptr;
	int kb_added;
	int ptr_added;
	int kb_destroyed;
	int ptr_destroyed;

	struct wl_listener new_input;
	struct wl_listener kb_destroy;
	struct wl_listener ptr_destroy;
	struct wl_listener ptr_motion;
	struct wl_listener ptr_button;
	struct wl_listener ptr_axis;
	struct wl_listener ptr_frame;

	int motion_count;
	double last_dx, last_dy, last_udx, last_udy;
	int button_count;
	uint32_t last_button;
	enum wl_pointer_button_state last_button_state;
	int axis_count;
	enum wl_pointer_axis_source last_axis_source;
	enum wl_pointer_axis last_axis_orient;
	enum wl_pointer_axis_relative_direction last_axis_reldir;
	double last_axis_delta;
	int32_t last_axis_discrete;
	int frame_count;
};

static void on_kb_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct dev_capture *cap = wl_container_of(l, cap, kb_destroy);
	wl_list_remove(&cap->kb_destroy.link);
	cap->kb_destroy.notify = NULL;
	cap->kb = NULL;
	cap->kb_destroyed++;
}

static void on_ptr_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct dev_capture *cap = wl_container_of(l, cap, ptr_destroy);
	wl_list_remove(&cap->ptr_destroy.link);
	cap->ptr_destroy.notify = NULL;
	wl_list_remove(&cap->ptr_motion.link);
	cap->ptr_motion.notify = NULL;
	wl_list_remove(&cap->ptr_button.link);
	cap->ptr_button.notify = NULL;
	wl_list_remove(&cap->ptr_axis.link);
	cap->ptr_axis.notify = NULL;
	wl_list_remove(&cap->ptr_frame.link);
	cap->ptr_frame.notify = NULL;
	cap->ptr = NULL;
	cap->ptr_destroyed++;
}

static void on_ptr_motion(struct wl_listener *l, void *data) {
	struct dev_capture *cap = wl_container_of(l, cap, ptr_motion);
	struct wlr_pointer_motion_event *ev = data;
	cap->motion_count++;
	cap->last_dx = ev->delta_x;
	cap->last_dy = ev->delta_y;
	cap->last_udx = ev->unaccel_dx;
	cap->last_udy = ev->unaccel_dy;
}

static void on_ptr_button(struct wl_listener *l, void *data) {
	struct dev_capture *cap = wl_container_of(l, cap, ptr_button);
	struct wlr_pointer_button_event *ev = data;
	cap->button_count++;
	cap->last_button = ev->button;
	cap->last_button_state = ev->state;
}

static void on_ptr_axis(struct wl_listener *l, void *data) {
	struct dev_capture *cap = wl_container_of(l, cap, ptr_axis);
	struct wlr_pointer_axis_event *ev = data;
	cap->axis_count++;
	cap->last_axis_source = ev->source;
	cap->last_axis_orient = ev->orientation;
	cap->last_axis_reldir = ev->relative_direction;
	cap->last_axis_delta = ev->delta;
	cap->last_axis_discrete = ev->delta_discrete;
}

static void on_ptr_frame(struct wl_listener *l, void *data) {
	(void)data;
	struct dev_capture *cap = wl_container_of(l, cap, ptr_frame);
	cap->frame_count++;
}

static void on_new_input(struct wl_listener *l, void *data) {
	struct dev_capture *cap = wl_container_of(l, cap, new_input);
	struct wlr_input_device *dev = data;
	if (dev->type == WLR_INPUT_DEVICE_KEYBOARD) {
		cap->kb = wlr_keyboard_from_input_device(dev);
		cap->kb_added++;
		cap->kb_destroy.notify = on_kb_destroy;
		wl_signal_add(&dev->events.destroy, &cap->kb_destroy);
	} else if (dev->type == WLR_INPUT_DEVICE_POINTER) {
		cap->ptr = wlr_pointer_from_input_device(dev);
		cap->ptr_added++;
		cap->ptr_destroy.notify = on_ptr_destroy;
		wl_signal_add(&dev->events.destroy, &cap->ptr_destroy);
		cap->ptr_motion.notify = on_ptr_motion;
		wl_signal_add(&cap->ptr->events.motion, &cap->ptr_motion);
		cap->ptr_button.notify = on_ptr_button;
		wl_signal_add(&cap->ptr->events.button, &cap->ptr_button);
		cap->ptr_axis.notify = on_ptr_axis;
		wl_signal_add(&cap->ptr->events.axis, &cap->ptr_axis);
		cap->ptr_frame.notify = on_ptr_frame;
		wl_signal_add(&cap->ptr->events.frame, &cap->ptr_frame);
	}
}

static void test_discovery_combo_and_events(void) {
	struct wl_event_loop *loop = wl_event_loop_create();
	assert(loop != NULL);

	struct fake_input f = {0};
	snprintf(f.scan_list[0], TP_INPUT_PATH_MAX, "/dev/input/event2");
	snprintf(f.scan_list[1], TP_INPUT_PATH_MAX, "/dev/input/event4");
	f.scan_count = 2;

	struct wlr_backend *be = tp_input_backend_create_with_ops(loop, NULL, &fake_ops, &f);
	assert(be != NULL);
	assert(tp_backend_is_tam_input(be));

	struct dev_capture cap = {0};
	cap.new_input.notify = on_new_input;
	wl_signal_add(&be->events.new_input, &cap.new_input);

	assert(wlr_backend_start(be));
	assert(f.scan_calls == 1);
	assert(f.add_calls == 2);
	assert(f.dispatch_calls == 1);

	/* Combo device advertising both keyboard and pointer capabilities. */
	void *combo = tp_input_backend_test_add_device(be, "Combo USB Receiver", true, true);
	assert(combo != NULL);
	assert(cap.kb_added == 1);
	assert(cap.ptr_added == 1);
	assert(cap.kb != NULL && strcmp(cap.kb->base.name, "Combo USB Receiver") == 0);
	assert(cap.ptr != NULL && strcmp(cap.ptr->base.name, "Combo USB Receiver") == 0);

	/* Attach keyboard to a real wlr_keyboard_group + XKB keymap and verify
	 * ev.update_state = true propagates modifiers cleanly. */
	struct wlr_keyboard_group *group = wlr_keyboard_group_create();
	assert(group != NULL);
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	assert(ctx != NULL);
	struct xkb_keymap *km = xkb_keymap_new_from_names(
		ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	assert(km != NULL);
	xkb_context_unref(ctx);
	assert(wlr_keyboard_set_keymap(&group->keyboard, km));
	assert(wlr_keyboard_set_keymap(cap.kb, km));
	xkb_keymap_unref(km);
	assert(wlr_keyboard_group_add_keyboard(group, cap.kb));

	assert(wlr_keyboard_get_modifiers(&group->keyboard) == 0);

	tp_input_backend_test_key(be, combo, 100, KEY_LEFTSHIFT, true);
	assert((wlr_keyboard_get_modifiers(&group->keyboard) & WLR_MODIFIER_SHIFT) != 0);

	tp_input_backend_test_key(be, combo, 101, KEY_LEFTCTRL, true);
	assert((wlr_keyboard_get_modifiers(&group->keyboard) &
		(WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL)) ==
		(WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL));

	tp_input_backend_test_key(be, combo, 102, KEY_LEFTMETA, true);
	assert((wlr_keyboard_get_modifiers(&group->keyboard) & WLR_MODIFIER_LOGO) != 0);

	tp_input_backend_test_key(be, combo, 103, KEY_LEFTMETA, false);
	tp_input_backend_test_key(be, combo, 104, KEY_LEFTCTRL, false);
	tp_input_backend_test_key(be, combo, 105, KEY_LEFTSHIFT, false);
	assert(wlr_keyboard_get_modifiers(&group->keyboard) == 0);

	/* Caps Lock toggle updates locked modifier bit and drives automatic LED update. */
	tp_input_backend_test_key(be, combo, 110, KEY_CAPSLOCK, true);
	tp_input_backend_test_key(be, combo, 111, KEY_CAPSLOCK, false);
	assert((group->keyboard.modifiers.locked & WLR_MODIFIER_CAPS) != 0);
	assert(f.led_calls >= 1);
	assert((f.last_leds & WLR_LED_CAPS_LOCK) != 0);

	/* Explicit LED update reaches ops.led_update. */
	int leds_before = f.led_calls;
	wlr_keyboard_led_update(cap.kb, WLR_LED_CAPS_LOCK | WLR_LED_NUM_LOCK);
	assert(f.led_calls == leds_before + 1);
	assert(f.last_leds == (WLR_LED_CAPS_LOCK | WLR_LED_NUM_LOCK));

	/* Pointer motion + frame. */
	tp_input_backend_test_motion(be, combo, 200, 12.5, -3.25, 10.0, -2.5);
	assert(cap.motion_count == 1);
	assert(fabs(cap.last_dx - 12.5) < 1e-6);
	assert(fabs(cap.last_dy - (-3.25)) < 1e-6);
	assert(fabs(cap.last_udx - 10.0) < 1e-6);
	assert(fabs(cap.last_udy - (-2.5)) < 1e-6);
	assert(cap.frame_count == 1);

	/* Pointer button + frame. */
	tp_input_backend_test_button(be, combo, 201, BTN_LEFT, true);
	assert(cap.button_count == 1);
	assert(cap.last_button == BTN_LEFT);
	assert(cap.last_button_state == WL_POINTER_BUTTON_STATE_PRESSED);
	assert(cap.frame_count == 2);

	/* Scroll wheel (v120 + value) with IDENTICAL relative_direction. */
	tp_input_backend_test_axis(be, combo, 202,
		WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_VERTICAL_SCROLL,
		15.0, 120);
	assert(cap.axis_count == 1);
	assert(cap.last_axis_source == WL_POINTER_AXIS_SOURCE_WHEEL);
	assert(cap.last_axis_orient == WL_POINTER_AXIS_VERTICAL_SCROLL);
	assert(cap.last_axis_reldir == WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
	assert(fabs(cap.last_axis_delta - 15.0) < 1e-6);
	assert(cap.last_axis_discrete == 120);
	assert(cap.frame_count == 3);

	/* Scroll finger (horizontal, discrete=0) with IDENTICAL relative_direction. */
	tp_input_backend_test_axis(be, combo, 203,
		WL_POINTER_AXIS_SOURCE_FINGER, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
		-4.5, 0);
	assert(cap.axis_count == 2);
	assert(cap.last_axis_source == WL_POINTER_AXIS_SOURCE_FINGER);
	assert(cap.last_axis_orient == WL_POINTER_AXIS_HORIZONTAL_SCROLL);
	assert(cap.last_axis_reldir == WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
	assert(fabs(cap.last_axis_delta - (-4.5)) < 1e-6);
	assert(cap.last_axis_discrete == 0);
	assert(cap.frame_count == 4);

	/* Scroll continuous (vertical, discrete=0). */
	tp_input_backend_test_axis(be, combo, 204,
		WL_POINTER_AXIS_SOURCE_CONTINUOUS, WL_POINTER_AXIS_VERTICAL_SCROLL,
		2.0, 0);
	assert(cap.axis_count == 3);
	assert(cap.last_axis_source == WL_POINTER_AXIS_SOURCE_CONTINUOUS);
	assert(cap.last_axis_reldir == WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
	assert(cap.frame_count == 5);

	/* Removing combo device calls wlr_keyboard_finish and wlr_pointer_finish. */
	tp_input_backend_test_remove_device(be, combo);
	assert(cap.kb_destroyed == 1);
	assert(cap.ptr_destroyed == 1);
	assert(cap.kb == NULL && cap.ptr == NULL);

	wl_list_remove(&cap.new_input.link);
	wlr_keyboard_group_destroy(group);
	wlr_backend_destroy(be);
	wl_event_loop_destroy(loop);
}

static void test_vt_pause_idle_resume_and_hotplug(void) {
	struct wl_event_loop *loop = wl_event_loop_create();
	assert(loop != NULL);

	struct fake_input f = {0};
	snprintf(f.scan_list[0], TP_INPUT_PATH_MAX, "/dev/input/event2");
	snprintf(f.scan_list[1], TP_INPUT_PATH_MAX, "/dev/input/event4");
	f.scan_count = 2;

	struct wlr_backend *be = tp_input_backend_create_with_ops(loop, NULL, &fake_ops, &f);
	assert(be != NULL);
	assert(wlr_backend_start(be));
	assert(f.add_calls == 2);

	/* Live hotplug add & remove while active. */
	tp_input_backend_handle_uevent(be, "add", "/dev/input/event5");
	assert(f.add_calls == 3);
	assert(strcmp(f.last_added, "/dev/input/event5") == 0);
	tp_input_backend_handle_uevent(be, "remove", "/dev/input/event5");
	assert(f.remove_calls == 1);
	assert(strcmp(f.last_removed, "/dev/input/event5") == 0);

	/* VT switch away -> immediate suspend. */
	tp_input_backend_set_active(be, false);
	assert(f.suspend_calls == 1);
	assert(f.resume_calls == 0);

	/* Hotplug while paused -> queued, not applied immediately. */
	int adds_before = f.add_calls;
	int removes_before = f.remove_calls;
	snprintf(f.scan_list[0], TP_INPUT_PATH_MAX, "/dev/input/event2");
	snprintf(f.scan_list[1], TP_INPUT_PATH_MAX, "/dev/input/event6");
	f.scan_count = 2;
	tp_input_backend_handle_uevent(be, "remove", "/dev/input/event4");
	tp_input_backend_handle_uevent(be, "add", "/dev/input/event6");
	assert(f.add_calls == adds_before);
	assert(f.remove_calls == removes_before);

	/* VT switch back -> deferred to wl_event_loop_add_idle (zero timers). */
	tp_input_backend_set_active(be, true);
	assert(f.resume_calls == 0);

	/* Dispatching the event loop runs the idle callback: resumes libinput
	 * and reconciles the queued hotplug (removes event4, adds event6). */
	wl_event_loop_dispatch(loop, 0);
	assert(f.resume_calls == 1);
	assert(f.remove_calls == removes_before + 1);
	assert(strcmp(f.last_removed, "/dev/input/event4") == 0);
	assert(f.add_calls == adds_before + 1);
	assert(strcmp(f.last_added, "/dev/input/event6") == 0);

	wlr_backend_destroy(be);
	wl_event_loop_destroy(loop);
}

/* B25: build a libudev monitor message: header, then NUL-separated
 * properties. Returns its length. */
static size_t udev_msg(char *buf, size_t cap, const char *props,
	size_t plen, uint32_t magic) {
	struct {
		char prefix[8];
		uint32_t magic, header_size, properties_off, properties_len;
		uint32_t hashes[4];
	} hdr = {.prefix = "libudev"};
	hdr.magic = htonl(magic);
	hdr.header_size = sizeof(hdr);
	hdr.properties_off = sizeof(hdr);
	hdr.properties_len = (uint32_t)plen;
	assert(sizeof(hdr) + plen <= cap);
	memcpy(buf, &hdr, sizeof(hdr));
	memcpy(buf + sizeof(hdr), props, plen);
	return sizeof(hdr) + plen;
}

static void test_udev_monitor_parse(void) {
	char buf[1024], action[16], path[TP_INPUT_PATH_MAX];
	static const char add[] =
		"ACTION=add\0SUBSYSTEM=input\0DEVNAME=/dev/input/event7\0ID_INPUT=1";
	size_t n = udev_msg(buf, sizeof(buf), add, sizeof(add), 0xfeedcafe);
	assert(tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
	assert(strcmp(action, "add") == 0);
	assert(strcmp(path, "/dev/input/event7") == 0);

	static const char rm[] =
		"ACTION=remove\0SUBSYSTEM=input\0DEVNAME=/dev/input/event7";
	n = udev_msg(buf, sizeof(buf), rm, sizeof(rm), 0xfeedcafe);
	assert(tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
	assert(strcmp(action, "remove") == 0);

	/* Wrong magic, kernel-format text, truncation, a property running
	 * past the end, and non-event nodes are all rejected. */
	n = udev_msg(buf, sizeof(buf), add, sizeof(add), 0xdeadbeef);
	assert(!tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
	static const char kernel[] =
		"add@/devices/x/input/input9/event7\0ACTION=add\0SUBSYSTEM=input\0"
		"DEVNAME=input/event7";
	assert(!tp_input_uevent_parse(kernel, sizeof(kernel), action,
		sizeof(action), path, sizeof(path)));
	n = udev_msg(buf, sizeof(buf), add, sizeof(add), 0xfeedcafe);
	assert(!tp_input_uevent_parse(buf, n - 5, action, sizeof(action), path,
		sizeof(path)));
	n = udev_msg(buf, sizeof(buf), add, sizeof(add) - 1, 0xfeedcafe);
	assert(!tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
	static const char mouse[] =
		"ACTION=add\0SUBSYSTEM=input\0DEVNAME=/dev/input/mouse0";
	n = udev_msg(buf, sizeof(buf), mouse, sizeof(mouse), 0xfeedcafe);
	assert(!tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
	static const char change[] =
		"ACTION=change\0SUBSYSTEM=input\0DEVNAME=/dev/input/event7";
	n = udev_msg(buf, sizeof(buf), change, sizeof(change), 0xfeedcafe);
	assert(!tp_input_uevent_parse(buf, n, action, sizeof(action), path,
		sizeof(path)));
}

int main(void) {
	tam_log_set_level(TAM_LOG_ERROR);
	test_discovery_combo_and_events();
	test_vt_pause_idle_resume_and_hotplug();
	test_udev_monitor_parse();
	printf("test_input_backend: ok\n");
	return 0;
}
