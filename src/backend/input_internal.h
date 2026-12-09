/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_INPUT_INTERNAL_H
#define TAM_PANE_INPUT_INTERNAL_H

#include "tam-pane/backend.h"
#include <libinput.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>

/* Fixed bounds, by design until 0.7.56 replaces wlr_input_device with
 * tp_input_device (R2 finding 1): a seat with more than 64 evdev nodes is
 * far past any real desk, and a device past the bound is logged at warn
 * level and ignored whole (its fd is closed), never half-registered. */
#define TP_INPUT_MAX_DEVICES 64
#define TP_INPUT_MAX_OPEN_FDS 64

struct tp_input_backend;

struct tp_input_open_fd {
	bool used;
	int fd;
};

struct tp_input_tracked_path {
	bool used;
	char path[TP_INPUT_PATH_MAX];
	struct libinput_device *li_dev;
};

struct tp_input_dev_slot {
	bool used;
	struct tp_input_backend *backend;
	struct libinput_device *li_dev;
	char name[128];
	bool has_kb;
	struct wlr_keyboard kb;
	bool has_ptr;
	struct wlr_pointer ptr;
};

struct tp_input_backend {
	struct wlr_backend wlr;
	struct wl_event_loop *loop;
	struct tp_session *session;
	struct tp_input_ops ops;
	void *ops_ctx;
	bool use_real_li;

	struct libinput *li;
	struct wl_event_source *li_source;
	int uevent_fd;
	struct wl_event_source *uevent_source;

	struct wl_listener session_active;
	struct wl_listener session_destroy;
	struct wl_listener loop_destroy;
	struct wl_event_source *resume_idle;

	bool started;
	bool active;
	bool suspended;
	bool hotplug_pending;
	bool destroying;

	struct tp_input_open_fd open_fds[TP_INPUT_MAX_OPEN_FDS];
	struct tp_input_tracked_path tracked[TP_INPUT_MAX_DEVICES];
	struct tp_input_dev_slot devices[TP_INPUT_MAX_DEVICES];
	char scan_paths[TP_INPUT_MAX_DEVICES][TP_INPUT_PATH_MAX];
};

/* input_uevent.c */
int tp_input_scan_dev_dir(char paths[][TP_INPUT_PATH_MAX], size_t max_paths);
int tp_input_uevent_open(void);
/* udevd's netlink multicast group (the kernel's own is 1). */
#define TP_UEVENT_GROUP_UDEV 2u
/* Parse one libudev-format monitor message; true for an input eventN add
 * or remove, with the absolute /dev/input/eventN path. */
bool tp_input_uevent_parse(const char *buf, size_t len,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz);
bool tp_input_uevent_read(int netlink_fd,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz);

/* input_backend.c */
void tp_input_track_device(struct tp_input_backend *b,
	struct libinput_device *dev);

/* input_device.c */
struct tp_input_dev_slot *tp_input_slot_register(struct tp_input_backend *b,
	struct libinput_device *li_dev, const char *name,
	bool has_kb, bool has_ptr);
void tp_input_slot_destroy(struct tp_input_dev_slot *slot);
void tp_input_configure_device(struct libinput_device *dev);
void tp_input_handle_li_event(struct tp_input_backend *b,
	struct libinput_event *ev);

void tp_input_emit_key(struct tp_input_dev_slot *slot, uint32_t time_msec,
	uint32_t keycode, bool pressed);
void tp_input_emit_motion(struct tp_input_dev_slot *slot, uint32_t time_msec,
	double dx, double dy, double unaccel_dx, double unaccel_dy);
void tp_input_emit_motion_abs(struct tp_input_dev_slot *slot, uint32_t time_msec,
	double x, double y);
void tp_input_emit_button(struct tp_input_dev_slot *slot, uint32_t time_msec,
	uint32_t button, bool pressed);
void tp_input_emit_axis(struct tp_input_dev_slot *slot, uint32_t time_msec,
	enum wl_pointer_axis_source source, enum wl_pointer_axis orientation,
	double delta, int32_t delta_discrete);
void tp_input_emit_frame(struct tp_input_dev_slot *slot);

#endif
