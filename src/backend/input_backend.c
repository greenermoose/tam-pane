/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Direct libinput wlroots backend adapter: path context + netlink uevent
 * hotplug + narrow wlr_session open/close seam + idle-deferred VT resume. */
#include "input_internal.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <unistd.h>

/* ---- Production ops over tp_session + libinput ---- */

static int prod_open_restricted(void *ctx, const char *path, int flags) {
	(void)flags;
	struct tp_input_backend *b = ctx;
	if (!b || !b->session || !path)
		return -EINVAL;
	int fd = tp_session_open_file(b->session, path);
	if (fd < 0)
		return errno ? -errno : -EACCES;
	for (size_t i = 0; i < TP_INPUT_MAX_OPEN_FDS; ++i) {
		if (!b->open_fds[i].used) {
			b->open_fds[i].used = true;
			b->open_fds[i].fd = fd;
			return fd;
		}
	}
	tam_log_warn("tam input: open_fds table full (%d); closing '%s'",
		TP_INPUT_MAX_OPEN_FDS, path);
	tp_session_close_file(b->session, fd);
	return -EMFILE;
}

static void prod_close_restricted(void *ctx, int fd) {
	struct tp_input_backend *b = ctx;
	if (!b || !b->session || fd < 0)
		return;
	for (size_t i = 0; i < TP_INPUT_MAX_OPEN_FDS; ++i) {
		if (b->open_fds[i].used && b->open_fds[i].fd == fd) {
			b->open_fds[i].used = false;
			b->open_fds[i].fd = -1;
			tp_session_close_file(b->session, fd);
			return;
		}
	}
}

static int prod_uevent_open(void *ctx) {
	(void)ctx;
	return tp_input_uevent_open();
}

static bool prod_uevent_read(void *ctx, int netlink_fd,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz) {
	(void)ctx;
	return tp_input_uevent_read(netlink_fd, out_action, action_sz,
		out_devpath, devpath_sz);
}

static int prod_scan_devices(void *ctx, char paths[][TP_INPUT_PATH_MAX],
	size_t max_paths) {
	(void)ctx;
	return tp_input_scan_dev_dir(paths, max_paths);
}

static void prod_led_update(void *ctx, void *li_dev, uint32_t wlr_leds) {
	(void)ctx;
	if (!li_dev)
		return;
	enum libinput_led leds = 0;
	if (wlr_leds & WLR_LED_NUM_LOCK)
		leds |= LIBINPUT_LED_NUM_LOCK;
	if (wlr_leds & WLR_LED_CAPS_LOCK)
		leds |= LIBINPUT_LED_CAPS_LOCK;
	if (wlr_leds & WLR_LED_SCROLL_LOCK)
		leds |= LIBINPUT_LED_SCROLL_LOCK;
	libinput_device_led_update((struct libinput_device *)li_dev, leds);
}

/* ---- libinput_interface bridge ---- */

static int li_open_restricted(const char *path, int flags, void *user_data) {
	struct tp_input_backend *b = user_data;
	if (!b || !b->ops.open_restricted)
		return -ENOSYS;
	return b->ops.open_restricted(b->ops_ctx, path, flags);
}

static void li_close_restricted(int fd, void *user_data) {
	struct tp_input_backend *b = user_data;
	if (!b || !b->ops.close_restricted)
		return;
	b->ops.close_restricted(b->ops_ctx, fd);
}

static const struct libinput_interface tp_li_iface = {
	.open_restricted = li_open_restricted,
	.close_restricted = li_close_restricted,
};

/* ---- Device path tracking & dispatch ---- */

static void dispatch_events(struct tp_input_backend *b) {
	if (!b)
		return;
	if (b->use_real_li) {
		if (!b->li)
			return;
		if (libinput_dispatch(b->li) < 0)
			return;
		struct libinput_event *ev;
		while ((ev = libinput_get_event(b->li)) != NULL) {
			tp_input_handle_li_event(b, ev);
			libinput_event_destroy(ev);
		}
	} else if (b->ops.dispatch) {
		b->ops.dispatch(b->ops_ctx);
	}
}

static struct tp_input_tracked_path *find_tracked(struct tp_input_backend *b,
	const char *path) {
	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (b->tracked[i].used && strcmp(b->tracked[i].path, path) == 0)
			return &b->tracked[i];
	}
	return NULL;
}

static void add_device_path(struct tp_input_backend *b, const char *path) {
	if (!b || !path || !*path)
		return;
	if (find_tracked(b, path))
		return;

	struct tp_input_tracked_path *tp = NULL;
	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (!b->tracked[i].used) {
			tp = &b->tracked[i];
			break;
		}
	}
	if (!tp) {
		tam_log_warn("tam input: tracked path table full (%d); ignoring '%s'",
			TP_INPUT_MAX_DEVICES, path);
		return;
	}

	if (b->use_real_li) {
		if (!b->li)
			return;
		struct libinput_device *dev = libinput_path_add_device(b->li, path);
		if (!dev)
			return;
		tp->used = true;
		snprintf(tp->path, sizeof(tp->path), "%s", path);
		tp->li_dev = libinput_device_ref(dev);
	} else {
		if (b->ops.add_path && b->ops.add_path(b->ops_ctx, path) < 0)
			return;
		tp->used = true;
		snprintf(tp->path, sizeof(tp->path), "%s", path);
		tp->li_dev = NULL;
	}
}

/* B26: libinput_resume() re-creates every path device as a new object, so
 * a tracked reference taken at add time goes stale after a VT switch and
 * libinput_path_remove_device() on it no longer removes the live device.
 * Re-point the tracked entry at each newly added device object. */
void tp_input_track_device(struct tp_input_backend *b,
	struct libinput_device *dev) {
	if (!b || !dev || !b->use_real_li)
		return;
	char path[TP_INPUT_PATH_MAX];
	int n = snprintf(path, sizeof(path), "/dev/input/%s",
		libinput_device_get_sysname(dev));
	if (n <= 0 || (size_t)n >= sizeof(path))
		return;
	struct tp_input_tracked_path *tp = find_tracked(b, path);
	if (!tp || tp->li_dev == dev)
		return;
	libinput_device_ref(dev);
	if (tp->li_dev)
		libinput_device_unref(tp->li_dev);
	tp->li_dev = dev;
}

static void remove_device_path(struct tp_input_backend *b, const char *path) {
	if (!b || !path || !*path)
		return;
	struct tp_input_tracked_path *tp = find_tracked(b, path);
	if (!tp)
		return;

	if (b->use_real_li) {
		if (tp->li_dev) {
			libinput_path_remove_device(tp->li_dev);
			libinput_device_unref(tp->li_dev);
		}
	} else if (b->ops.remove_path) {
		b->ops.remove_path(b->ops_ctx, path);
	}
	tp->used = false;
	tp->path[0] = '\0';
	tp->li_dev = NULL;
}

static void reconcile_devices(struct tp_input_backend *b) {
	if (!b || !b->ops.scan_devices)
		return;
	int n = b->ops.scan_devices(b->ops_ctx, b->scan_paths, TP_INPUT_MAX_DEVICES);
	if (n < 0)
		return;

	/* Remove tracked paths that no longer exist. */
	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (!b->tracked[i].used)
			continue;
		bool still_present = false;
		for (int j = 0; j < n; ++j) {
			if (strcmp(b->tracked[i].path, b->scan_paths[j]) == 0) {
				still_present = true;
				break;
			}
		}
		if (!still_present)
			remove_device_path(b, b->tracked[i].path);
	}

	/* Add newly present paths. */
	for (int j = 0; j < n; ++j)
		add_device_path(b, b->scan_paths[j]);

	dispatch_events(b);
}

/* ---- VT pause / idle-deferred resume ---- */

static void on_resume_idle(void *data) {
	struct tp_input_backend *b = data;
	if (!b)
		return;
	b->resume_idle = NULL;
	if (!b->active || !b->started || b->destroying)
		return;

	if (b->suspended) {
		int rc = 0;
		if (b->use_real_li) {
			if (b->li)
				rc = libinput_resume(b->li);
		} else if (b->ops.resume) {
			rc = b->ops.resume(b->ops_ctx);
		}
		if (rc < 0) {
			tam_log_warn("tam input: libinput_resume failed (rc=%d)", rc);
		} else {
			b->suspended = false;
		}
	}

	if (b->hotplug_pending) {
		b->hotplug_pending = false;
		reconcile_devices(b);
	} else {
		dispatch_events(b);
	}
}

static void handle_active_change(struct tp_input_backend *b, bool active) {
	if (!b || b->active == active)
		return;
	b->active = active;
	if (!b->started)
		return;

	if (!active) {
		if (b->resume_idle) {
			wl_event_source_remove(b->resume_idle);
			b->resume_idle = NULL;
		}
		if (!b->suspended) {
			if (b->use_real_li) {
				if (b->li)
					libinput_suspend(b->li);
			} else if (b->ops.suspend) {
				b->ops.suspend(b->ops_ctx);
			}
			b->suspended = true;
		}
		return;
	}

	/* Defer resume to event-loop idle (matching kms_state.c eac2501, zero
	 * timers) so libseat drains queued D-Bus ResumeDevice messages first. */
	if (b->loop && !b->resume_idle) {
		b->resume_idle = wl_event_loop_add_idle(b->loop, on_resume_idle, b);
	} else if (!b->loop) {
		on_resume_idle(b);
	}
}

static void handle_uevent_action(struct tp_input_backend *b,
	const char *action, const char *devpath) {
	if (!b || !action || !devpath)
		return;
	if (!b->active || b->suspended) {
		b->hotplug_pending = true;
		return;
	}
	if (strcmp(action, "add") == 0) {
		add_device_path(b, devpath);
		dispatch_events(b);
	} else if (strcmp(action, "remove") == 0) {
		remove_device_path(b, devpath);
		dispatch_events(b);
	}
}

/* ---- Event-loop callbacks ---- */

static int on_li_readable(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	dispatch_events((struct tp_input_backend *)data);
	return 0;
}

static int on_uevent_readable(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	struct tp_input_backend *b = data;
	if (!b || !b->ops.uevent_read)
		return 0;
	for (int i = 0; i < 16; ++i) {
		char action[16];
		char devpath[TP_INPUT_PATH_MAX];
		if (!b->ops.uevent_read(b->ops_ctx, b->uevent_fd,
				action, sizeof(action), devpath, sizeof(devpath)))
			break;
		handle_uevent_action(b, action, devpath);
	}
	return 0;
}

static void on_session_active(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_input_backend *b = wl_container_of(l, b, session_active);
	if (!b || !b->session)
		return;
	handle_active_change(b, b->session->active);
}

static void on_session_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_input_backend *b = wl_container_of(l, b, session_destroy);
	wlr_backend_destroy(&b->wlr);
}

/* ---- wlr_backend_impl ---- */

static const struct wlr_backend_impl tp_input_backend_impl;

static struct tp_input_backend *backend_from_wlr(struct wlr_backend *wlr) {
	if (!wlr || wlr->impl != &tp_input_backend_impl)
		return NULL;
	struct tp_input_backend *b = wl_container_of(wlr, b, wlr);
	return b;
}

bool tp_backend_is_tam_input(const struct wlr_backend *backend) {
	return backend && backend->impl == &tp_input_backend_impl;
}

static bool backend_start(struct wlr_backend *wlr) {
	struct tp_input_backend *b = backend_from_wlr(wlr);
	if (!b)
		return false;
	if (b->started)
		return true;

	if (b->use_real_li) {
		b->li = libinput_path_create_context(&tp_li_iface, b);
		if (!b->li) {
			tam_log_error("tam input: libinput_path_create_context failed");
			return false;
		}
		int li_fd = libinput_get_fd(b->li);
		if (li_fd >= 0 && b->loop) {
			b->li_source = wl_event_loop_add_fd(b->loop, li_fd,
				WL_EVENT_READABLE, on_li_readable, b);
			if (!b->li_source) {
				tam_log_error("tam input: cannot watch libinput fd");
				libinput_unref(b->li);
				b->li = NULL;
				return false;
			}
		}
	}

	if (b->ops.uevent_open) {
		b->uevent_fd = b->ops.uevent_open(b->ops_ctx);
		if (b->uevent_fd >= 0 && b->loop) {
			b->uevent_source = wl_event_loop_add_fd(b->loop, b->uevent_fd,
				WL_EVENT_READABLE, on_uevent_readable, b);
		}
	}

	b->started = true;
	if (b->active) {
		reconcile_devices(b);
	} else {
		if (b->use_real_li && b->li)
			libinput_suspend(b->li);
		else if (b->ops.suspend)
			b->ops.suspend(b->ops_ctx);
		b->suspended = true;
		b->hotplug_pending = true;
	}
	return true;
}

static void backend_destroy(struct wlr_backend *wlr) {
	struct tp_input_backend *b = backend_from_wlr(wlr);
	if (!b || b->destroying)
		return;
	b->destroying = true;

	if (b->resume_idle) {
		wl_event_source_remove(b->resume_idle);
		b->resume_idle = NULL;
	}
	if (b->li_source) {
		wl_event_source_remove(b->li_source);
		b->li_source = NULL;
	}
	if (b->uevent_source) {
		wl_event_source_remove(b->uevent_source);
		b->uevent_source = NULL;
	}
	if (b->uevent_fd >= 0) {
		close(b->uevent_fd);
		b->uevent_fd = -1;
	}
	if (b->session_active.notify) {
		wl_list_remove(&b->session_active.link);
		b->session_active.notify = NULL;
	}
	if (b->session_destroy.notify) {
		wl_list_remove(&b->session_destroy.link);
		b->session_destroy.notify = NULL;
	}
	if (b->loop_destroy.notify) {
		wl_list_remove(&b->loop_destroy.link);
		b->loop_destroy.notify = NULL;
	}

	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (b->devices[i].used) {
			struct libinput_device *li_dev = b->devices[i].li_dev;
			tp_input_slot_destroy(&b->devices[i]);
			if (li_dev) {
				libinput_device_set_user_data(li_dev, NULL);
				libinput_device_unref(li_dev);
			}
		}
	}

	wlr_backend_finish(wlr);

	for (size_t i = 0; i < TP_INPUT_MAX_DEVICES; ++i) {
		if (b->tracked[i].used) {
			if (b->use_real_li && b->tracked[i].li_dev) {
				libinput_path_remove_device(b->tracked[i].li_dev);
				libinput_device_unref(b->tracked[i].li_dev);
			}
			b->tracked[i].used = false;
			b->tracked[i].li_dev = NULL;
		}
	}

	if (b->li) {
		libinput_unref(b->li);
		b->li = NULL;
	}

	/* Defensive cleanup for any open_fds not closed by libinput_unref. */
	for (size_t i = 0; i < TP_INPUT_MAX_OPEN_FDS; ++i) {
		if (b->open_fds[i].used && b->session && b->open_fds[i].fd >= 0) {
			tp_session_close_file(b->session, b->open_fds[i].fd);
			b->open_fds[i].used = false;
			b->open_fds[i].fd = -1;
		}
	}

	free(b);
}

static void on_loop_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_input_backend *b = wl_container_of(l, b, loop_destroy);
	wlr_backend_destroy(&b->wlr);
}

static const struct wlr_backend_impl tp_input_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

/* ---- Constructors ---- */

static struct wlr_backend *create_common(struct wl_event_loop *loop,
	struct tp_session *session, const struct tp_input_ops *ops,
	void *ops_ctx, bool use_real_li) {
	struct tp_input_backend *b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;

	wlr_backend_init(&b->wlr, &tp_input_backend_impl);
	b->loop = loop;
	b->session = session;
	b->use_real_li = use_real_li;
	b->uevent_fd = -1;
	b->active = session ? session->active : true;

	if (ops) {
		b->ops = *ops;
		b->ops_ctx = ops_ctx;
	} else {
		b->ops.open_restricted = prod_open_restricted;
		b->ops.close_restricted = prod_close_restricted;
		b->ops.uevent_open = prod_uevent_open;
		b->ops.uevent_read = prod_uevent_read;
		b->ops.scan_devices = prod_scan_devices;
		b->ops.led_update = prod_led_update;
		b->ops_ctx = b;
	}

	if (session) {
		b->session_active.notify = on_session_active;
		wl_signal_add(&session->events.active, &b->session_active);
		b->session_destroy.notify = on_session_destroy;
		wl_signal_add(&session->events.destroy, &b->session_destroy);
	}
	if (loop) {
		b->loop_destroy.notify = on_loop_destroy;
		wl_event_loop_add_destroy_listener(loop, &b->loop_destroy);
	}
	return &b->wlr;
}

struct wlr_backend *tp_input_backend_create(struct wl_event_loop *loop,
	struct tp_session *session) {
	if (!loop || !session)
		return NULL;
	return create_common(loop, session, NULL, NULL, true);
}

struct wlr_backend *tp_input_backend_create_with_ops(struct wl_event_loop *loop,
	struct tp_session *session, const struct tp_input_ops *ops, void *ops_ctx) {
	if (!ops)
		return NULL;
	return create_common(loop, session, ops, ops_ctx, false);
}

/* ---- Test helpers ---- */

void tp_input_backend_set_active(struct wlr_backend *backend, bool active) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	if (b)
		handle_active_change(b, active);
}

void tp_input_backend_handle_uevent(struct wlr_backend *backend,
	const char *action, const char *devpath) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	if (b)
		handle_uevent_action(b, action, devpath);
}

void *tp_input_backend_test_add_device(struct wlr_backend *backend,
	const char *name, bool has_kb, bool has_ptr) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	if (!b)
		return NULL;
	return tp_input_slot_register(b, NULL, name, has_kb, has_ptr);
}

void tp_input_backend_test_remove_device(struct wlr_backend *backend,
	void *handle) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	struct tp_input_dev_slot *slot = handle;
	if (!b || !slot || slot->backend != b)
		return;
	tp_input_slot_destroy(slot);
}

void tp_input_backend_test_key(struct wlr_backend *backend, void *handle,
	uint32_t time_msec, uint32_t keycode, bool pressed) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	struct tp_input_dev_slot *slot = handle;
	if (!b || !slot || slot->backend != b)
		return;
	tp_input_emit_key(slot, time_msec, keycode, pressed);
}

void tp_input_backend_test_motion(struct wlr_backend *backend, void *handle,
	uint32_t time_msec, double dx, double dy,
	double unaccel_dx, double unaccel_dy) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	struct tp_input_dev_slot *slot = handle;
	if (!b || !slot || slot->backend != b)
		return;
	tp_input_emit_motion(slot, time_msec, dx, dy, unaccel_dx, unaccel_dy);
}

void tp_input_backend_test_button(struct wlr_backend *backend, void *handle,
	uint32_t time_msec, uint32_t button, bool pressed) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	struct tp_input_dev_slot *slot = handle;
	if (!b || !slot || slot->backend != b)
		return;
	tp_input_emit_button(slot, time_msec, button, pressed);
}

void tp_input_backend_test_axis(struct wlr_backend *backend, void *handle,
	uint32_t time_msec, enum wl_pointer_axis_source source,
	enum wl_pointer_axis orientation, double delta, int32_t delta_discrete) {
	struct tp_input_backend *b = backend_from_wlr(backend);
	struct tp_input_dev_slot *slot = handle;
	if (!b || !slot || slot->backend != b)
		return;
	tp_input_emit_axis(slot, time_msec, source, orientation,
		delta, delta_discrete);
	tp_input_emit_frame(slot);
}
