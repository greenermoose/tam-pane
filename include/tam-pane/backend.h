/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_BACKEND_H
#define TAM_PANE_BACKEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tam_kms.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>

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
};

/* Create the Tamlinux KMS output backend for a single DRM GPU opened via
 * wlr_session. Plugs into wlr_multi_backend alongside wlr_libinput_backend. */
struct wlr_backend *tp_kms_backend_create(struct wl_event_loop *loop,
	struct wlr_session *session, struct wlr_device *dev);

/* Test constructor: uses custom ops and optional fd (may be -1 for pure tests). */
struct wlr_backend *tp_kms_backend_create_with_ops(struct wl_event_loop *loop,
	struct wlr_session *session, int drm_fd,
	const struct tp_kms_ops *ops, void *ops_ctx);

bool tp_backend_is_tam(const struct wlr_backend *backend);

/* Test helpers for driving session pause/resume, hotplugs, and flip events. */
void tp_kms_backend_set_active(struct wlr_backend *backend, bool active);
void tp_kms_backend_handle_hotplug(struct wlr_backend *backend);
void tp_kms_backend_handle_flip(struct wlr_backend *backend,
	const struct tam_kms_flip_event *ev);

#endif
