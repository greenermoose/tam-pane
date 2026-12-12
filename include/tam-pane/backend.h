/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_BACKEND_H
#define TAM_PANE_BACKEND_H

#include "tam-pane/session.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tam_kms.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_pointer.h>
#else
#include "tam-pane/platform/native.h"
#endif

/* Injectable KMS operations for testing the adapter state machine against
 * a fake tam_kms without hardware or DRM file descriptors. */
struct tp_kms_ops {
	enum tam_kms_result (*snapshot_read)(void *ctx, int fd,
		struct tam_kms_snapshot **out, struct tam_kms_error *err);
	void (*snapshot_free)(void *ctx, struct tam_kms_snapshot *snap);
	enum tam_kms_result (*apply)(void *ctx, int fd,
		const struct tam_kms_request *req, unsigned int flags,
		uint64_t user_data, struct tam_kms_error *err);
	enum tam_kms_result (*blob_create_mode)(void *ctx, int fd,
		const struct tam_kms_mode *mode, struct tam_kms_blob *out,
		struct tam_kms_error *err);
	enum tam_kms_result (*blob_create_gamma)(void *ctx, int fd,
		const struct tam_kms_gamma_lut_entry *lut, size_t count,
		struct tam_kms_blob *out, struct tam_kms_error *err);
	enum tam_kms_result (*blob_destroy)(void *ctx, int fd,
		struct tam_kms_blob *blob, struct tam_kms_error *err);
	enum tam_kms_result (*fb_import_dmabuf)(void *ctx, int fd,
		const struct tam_kms_dmabuf *buf, struct tam_kms_fb *out,
		struct tam_kms_error *err);
	enum tam_kms_result (*fb_destroy)(void *ctx, int fd,
		struct tam_kms_fb *fb, struct tam_kms_error *err);
	enum tam_kms_result (*dispatch_events)(void *ctx, int fd,
		tam_kms_flip_cb cb, void *cb_ctx, size_t *out_dispatched,
		struct tam_kms_error *err);
	int (*uevent_open)(void *ctx, struct tam_kms_error *err);
	enum tam_kms_result (*uevent_read)(void *ctx, int netlink_fd,
		struct tam_kms_uevent *out, bool *out_got_event,
		struct tam_kms_error *err);
	/* Direct DRM master probe (optional; defaults to true when NULL). */
	bool (*is_master)(void *ctx, int fd);
	/* Take DRM master (optional; NULL means never try). Cannot
	 * displace an existing master. Used on resume (B42). */
	bool (*set_master)(void *ctx, int fd);
};

/* Create the Tamlinux KMS output backend for a single DRM GPU opened via
 * tp_session. Registered alongside tp_input_backend in the native
 * tp_backend registry (P6 0.7.56; see tp_backend.h). */
struct tp_hw_backend *tp_kms_backend_create(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop,
	struct tp_session *session, int drm_fd);

/* Test constructor: uses custom ops and optional fd (may be -1 for pure tests). */
struct tp_hw_backend *tp_kms_backend_create_with_ops(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop,
	struct tp_session *session, int drm_fd,
	const struct tp_kms_ops *ops, void *ops_ctx);

bool tp_backend_is_tam(const struct tp_hw_backend *backend);

struct tp_color_transform;

/* Pending gamma side channel (P6 0.7.54): set the gamma LUT the next
 * commit or test on a tam KMS output must apply. tr may be NULL to
 * clear the LUT. The backend takes its own reference. Returns false
 * when output is not a tam KMS output (nothing was pushed). Pair every
 * successful set with tp_backend_clear_pending_gamma after the commit
 * attempt, or the LUT reapplies on later commits. */
bool tp_backend_set_pending_gamma(struct tp_hw_output *output,
	struct tp_color_transform *tr);
void tp_backend_clear_pending_gamma(struct tp_hw_output *output);

/* Test helpers for driving session pause/resume, hotplugs, and flip events. */
void tp_kms_backend_set_active(struct tp_hw_backend *backend, bool active);
void tp_kms_backend_handle_hotplug(struct tp_hw_backend *backend);
void tp_kms_backend_handle_flip(struct tp_hw_backend *backend,
	const struct tam_kms_flip_event *ev);

/* ---- Direct libinput backend (P6 0.6.x) ---- */

#define TP_INPUT_PATH_MAX 64

/* Injectable operations for testing the direct libinput backend without
 * hardware or a real wlr_session, and for swapping wlr_session for
 * libtam-session.a in 0.7.x. */
struct tp_input_ops {
	int (*open_restricted)(void *ctx, const char *path, int flags);
	void (*close_restricted)(void *ctx, int fd);
	int (*uevent_open)(void *ctx);
	bool (*uevent_read)(void *ctx, int netlink_fd,
		char *out_action, size_t action_sz,
		char *out_devpath, size_t devpath_sz);
	int (*scan_devices)(void *ctx, char paths[][TP_INPUT_PATH_MAX],
		size_t max_paths);
	void (*led_update)(void *ctx, void *li_dev, uint32_t wlr_leds);
	/* Optional lifecycle overrides for hardware-free unit tests. When NULL,
	 * production ops drive a real libinput_path context. */
	int (*suspend)(void *ctx);
	int (*resume)(void *ctx);
	int (*add_path)(void *ctx, const char *path);
	void (*remove_path)(void *ctx, const char *path);
	int (*dispatch)(void *ctx);
};

/* Create tam-pane's direct libinput backend backed by tp_session. */
struct tp_hw_backend *tp_input_backend_create(tam_loop_t *loop,
	struct tp_session *session);

/* Test constructor using injectable ops (no hardware or session required). */
struct tp_hw_backend *tp_input_backend_create_with_ops(tam_loop_t *loop,
	struct tp_session *session, const struct tp_input_ops *ops, void *ops_ctx);

bool tp_backend_is_tam_input(const struct tp_hw_backend *backend);

/* Test helpers for driving VT pause/resume, hotplugs, and synthetic input. */
void tp_input_backend_set_active(struct tp_hw_backend *backend, bool active);
void tp_input_backend_handle_uevent(struct tp_hw_backend *backend,
	const char *action, const char *devpath);
void *tp_input_backend_test_add_device(struct tp_hw_backend *backend,
	const char *name, bool has_kb, bool has_ptr);
void tp_input_backend_test_remove_device(struct tp_hw_backend *backend,
	void *handle);
void tp_input_backend_test_key(struct tp_hw_backend *backend, void *handle,
	uint32_t time_msec, uint32_t keycode, bool pressed);
void tp_input_backend_test_motion(struct tp_hw_backend *backend, void *handle,
	uint32_t time_msec, double dx, double dy,
	double unaccel_dx, double unaccel_dy);
void tp_input_backend_test_button(struct tp_hw_backend *backend, void *handle,
	uint32_t time_msec, uint32_t button, bool pressed);
void tp_input_backend_test_axis(struct tp_hw_backend *backend, void *handle,
	uint32_t time_msec, enum tp_hw_pointer_axis_source source,
	enum tp_hw_pointer_axis orientation, double delta, int32_t delta_discrete);

#endif
