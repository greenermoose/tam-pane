/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_internal.h"
#include <drm.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <tam.h>
#include <unistd.h>

/* ---- Production ops wrapping libtam-kms ---- */

static enum tam_kms_result prod_snapshot_read(void *ctx, int fd,
	struct tam_kms_snapshot **out, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_snapshot_read(fd, out, err);
}

static void prod_snapshot_free(void *ctx, struct tam_kms_snapshot *snap) {
	(void)ctx;
	tam_kms_snapshot_free(snap);
}

static enum tam_kms_result prod_apply(void *ctx, int fd,
	const struct tam_kms_request *req, unsigned int flags,
	uint64_t user_data, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_apply(fd, req, flags, user_data, err);
}

static enum tam_kms_result prod_blob_create_mode(void *ctx, int fd,
	const struct tam_kms_mode *mode, struct tam_kms_blob *out,
	struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_blob_create_mode(fd, mode, out, err);
}

static enum tam_kms_result prod_blob_create_gamma(void *ctx, int fd,
	const struct tam_kms_gamma_lut_entry *lut, size_t count,
	struct tam_kms_blob *out, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_blob_create_gamma(fd, lut, count, out, err);
}

static enum tam_kms_result prod_blob_destroy(void *ctx, int fd,
	struct tam_kms_blob *blob, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_blob_destroy(fd, blob, err);
}

static enum tam_kms_result prod_fb_import_dmabuf(void *ctx, int fd,
	const struct tam_kms_dmabuf *buf, struct tam_kms_fb *out,
	struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_fb_import_dmabuf(fd, buf, out, err);
}

static enum tam_kms_result prod_fb_destroy(void *ctx, int fd,
	struct tam_kms_fb *fb, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_fb_destroy(fd, fb, err);
}

static enum tam_kms_result prod_dispatch_events(void *ctx, int fd,
	tam_kms_flip_cb cb, void *cb_ctx, size_t *out_dispatched,
	struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_dispatch_events(fd, cb, cb_ctx, out_dispatched, err);
}

static int prod_uevent_open(void *ctx, struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_uevent_open(err);
}

static enum tam_kms_result prod_uevent_read(void *ctx, int netlink_fd,
	struct tam_kms_uevent *out, bool *out_got_event,
	struct tam_kms_error *err) {
	(void)ctx;
	return tam_kms_uevent_read(netlink_fd, out, out_got_event, err);
}

static bool prod_is_master(void *ctx, int fd) {
	(void)ctx;
	if (fd < 0)
		return false;
	/* Standard Linux DRM master probe (same as libdrm drmIsMaster):
	 * DRM_IOCTL_AUTH_MAGIC with magic=0 returns EINVAL when master and
	 * EACCES when not master. */
	struct drm_auth auth = {.magic = 0};
	if (ioctl(fd, DRM_IOCTL_AUTH_MAGIC, &auth) == 0)
		return true;
	return errno == EINVAL;
}

static bool prod_set_master(void *ctx, int fd) {
	(void)ctx;
	if (fd < 0)
		return false;
	/* Take master if unowned (kernel auto-grants on open at startup,
	 * but after a VT switch nothing re-grants it to our already-open
	 * fd; session compositors normally do this on resume). Fails
	 * EBUSY when another master exists; never displaces one. */
	return ioctl(fd, DRM_IOCTL_SET_MASTER, NULL) == 0;
}

const struct tp_kms_ops tp_kms_prod_ops = {
	.snapshot_read = prod_snapshot_read,
	.snapshot_free = prod_snapshot_free,
	.apply = prod_apply,
	.blob_create_mode = prod_blob_create_mode,
	.blob_create_gamma = prod_blob_create_gamma,
	.blob_destroy = prod_blob_destroy,
	.fb_import_dmabuf = prod_fb_import_dmabuf,
	.fb_destroy = prod_fb_destroy,
	.dispatch_events = prod_dispatch_events,
	.uevent_open = prod_uevent_open,
	.uevent_read = prod_uevent_read,
	.is_master = prod_is_master,
	.set_master = prod_set_master,
};

/* ---- wlr_backend_impl ---- */

static const struct wlr_backend_impl tp_kms_backend_impl;

static struct tp_kms_backend *backend_from_wlr(struct wlr_backend *wlr) {
	if (!wlr || wlr->impl != &tp_kms_backend_impl)
		return NULL;
	struct tp_kms_backend *b = wl_container_of(wlr, b, wlr);
	return b;
}

bool tp_backend_is_tam(const struct wlr_backend *backend) {
	return backend && backend->impl == &tp_kms_backend_impl;
}

static void on_flip_cb(const struct tam_kms_flip_event *ev, void *ctx) {
	tp_kms_on_flip((struct tp_kms_backend *)ctx, ev);
}

static int on_drm_readable(int fd, uint32_t mask, void *data) {
	(void)fd;
	struct tp_kms_backend *b = data;
	if (!b || !b->ops.dispatch_events)
		return 0;
	if (mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) {
		tam_log_warn("tam_kms: DRM fd error/hangup; disarming event source");
		if (b->drm_event) {
			wl_event_source_remove(b->drm_event);
			b->drm_event = NULL;
		}
		return 0;
	}
	struct tam_kms_error err = {0};
	size_t dispatched = 0;
	enum tam_kms_result rc = b->ops.dispatch_events(b->ops_ctx, b->drm_fd,
		on_flip_cb, b, &dispatched, &err);
	if (rc != TAM_KMS_OK && (err.system_errno == ENODEV ||
			err.system_errno == EBADF)) {
		tam_log_warn("tam_kms: DRM device lost (%s); disarming event source",
			err.message);
		if (b->drm_event) {
			wl_event_source_remove(b->drm_event);
			b->drm_event = NULL;
		}
	}
	return 0;
}

static int on_uevent_readable(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	struct tp_kms_backend *b = data;
	if (!b || !b->ops.uevent_read)
		return 0;
	for (int i = 0; i < 16; ++i) {
		struct tam_kms_uevent uev;
		bool got = false;
		struct tam_kms_error err;
		if (b->ops.uevent_read(b->ops_ctx, b->uevent_fd, &uev, &got, &err) != TAM_KMS_OK || !got)
			break;
		if (strcmp(uev.subsystem, "drm") == 0 && uev.hotplug)
			tp_kms_on_hotplug(b);
	}
	return 0;
}

static void on_session_active(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_kms_backend *b = wl_container_of(l, b, session_active);
	if (b->session->active)
		tp_kms_on_resume(b);
	else
		tp_kms_on_pause(b);
}

static void on_session_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_kms_backend *b = wl_container_of(l, b, session_destroy);
	wlr_backend_destroy(&b->wlr);
}

static void on_loop_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_kms_backend *b = wl_container_of(l, b, loop_destroy);
	wlr_backend_destroy(&b->wlr);
}

static bool backend_start(struct wlr_backend *wlr) {
	struct tp_kms_backend *b = backend_from_wlr(wlr);
	if (!b)
		return false;
	if (b->started)
		return true;
	if (!tp_kms_refresh_snapshot(b))
		return false;
	b->started = true;
	tp_kms_rescan_connectors(b);
	return true;
}

static void backend_destroy(struct wlr_backend *wlr) {
	struct tp_kms_backend *b = backend_from_wlr(wlr);
	if (!b || b->destroying)
		return;
	b->destroying = true;

	struct tp_kms_output *out, *tmp;
	wl_list_for_each_safe(out, tmp, &b->outputs, link) {
		wlr_output_destroy(&out->wlr);
	}

	wlr_backend_finish(&b->wlr);
	tp_kms_fb_cache_finish(b);

	if (b->drm_event)
		wl_event_source_remove(b->drm_event);
	if (b->uevent_source)
		wl_event_source_remove(b->uevent_source);
	if (b->resume_idle)
		wl_event_source_remove(b->resume_idle);
	if (b->resume_timer)
		wl_event_source_remove(b->resume_timer);
	if (b->uevent_fd >= 0)
		close(b->uevent_fd);

	if (b->session_active.notify)
		wl_list_remove(&b->session_active.link);
	if (b->session_destroy.notify)
		wl_list_remove(&b->session_destroy.link);
	if (b->loop_destroy.notify)
		wl_list_remove(&b->loop_destroy.link);

	if (b->snap && b->ops.snapshot_free)
		b->ops.snapshot_free(b->ops_ctx, b->snap);
	free(b->scratch_req);
	if (b->session && b->drm_fd >= 0) {
		tp_session_close_file(b->session, b->drm_fd);
		b->drm_fd = -1;
	}

	free(b);
}

static int backend_get_drm_fd(struct wlr_backend *wlr) {
	struct tp_kms_backend *b = backend_from_wlr(wlr);
	return b ? b->drm_fd : -1;
}

static bool backend_test(struct wlr_backend *wlr,
	const struct wlr_backend_output_state *states, size_t states_len) {
	struct tp_kms_backend *b = backend_from_wlr(wlr);
	return tp_kms_test_or_commit(b, states, states_len, false);
}

static bool backend_commit(struct wlr_backend *wlr,
	const struct wlr_backend_output_state *states, size_t states_len) {
	struct tp_kms_backend *b = backend_from_wlr(wlr);
	return tp_kms_test_or_commit(b, states, states_len, true);
}

static const struct wlr_backend_impl tp_kms_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
	.get_drm_fd = backend_get_drm_fd,
	.test = backend_test,
	.commit = backend_commit,
};

struct wlr_backend *tp_kms_backend_create_with_ops(struct wl_event_loop *loop,
	struct tp_session *session, int drm_fd,
	const struct tp_kms_ops *ops, void *ops_ctx) {
	if (!loop || !ops || !ops->snapshot_read || !ops->apply)
		return NULL;

	struct tp_kms_backend *b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;

	wlr_backend_init(&b->wlr, &tp_kms_backend_impl);
	b->wlr.buffer_caps = WLR_BUFFER_CAP_DMABUF;
	b->loop = loop;
	b->session = session;
	b->drm_fd = drm_fd;
	b->uevent_fd = -1;
	b->ops = *ops;
	b->ops_ctx = ops_ctx;
	b->active = session ? session->active : true;
	wl_list_init(&b->outputs);
	wl_list_init(&b->fb_cache);
	wl_list_init(&b->fb_poison);
	b->scratch_req = calloc(1, sizeof(*b->scratch_req));
	if (!b->scratch_req) {
		free(b);
		return NULL;
	}

	b->loop_destroy.notify = on_loop_destroy;
	wl_event_loop_add_destroy_listener(loop, &b->loop_destroy);

	if (session) {
		b->session_active.notify = on_session_active;
		wl_signal_add(&session->events.active, &b->session_active);
		b->session_destroy.notify = on_session_destroy;
		wl_signal_add(&session->events.destroy, &b->session_destroy);
	}

	if (drm_fd >= 0 && ops->dispatch_events) {
		b->drm_event = wl_event_loop_add_fd(loop, drm_fd,
			WL_EVENT_READABLE, on_drm_readable, b);
		if (!b->drm_event) {
			tam_log_error("tam_kms: failed to register DRM event fd");
			backend_destroy(&b->wlr);
			return NULL;
		}
	}
	if (ops->uevent_open && ops->uevent_read) {
		struct tam_kms_error err;
		b->uevent_fd = ops->uevent_open(ops_ctx, &err);
		if (b->uevent_fd >= 0) {
			b->uevent_source = wl_event_loop_add_fd(loop, b->uevent_fd,
				WL_EVENT_READABLE, on_uevent_readable, b);
		}
	}

	return &b->wlr;
}

struct wlr_backend *tp_kms_backend_create(struct wl_event_loop *loop,
	struct tp_session *session, int drm_fd) {
	if (!loop || !session || drm_fd < 0)
		return NULL;
	return tp_kms_backend_create_with_ops(
		loop, session, drm_fd, &tp_kms_prod_ops, NULL);
}

void tp_kms_backend_set_active(struct wlr_backend *backend, bool active) {
	struct tp_kms_backend *b = backend_from_wlr(backend);
	if (!b)
		return;
	if (active)
		tp_kms_on_resume(b);
	else
		tp_kms_on_pause(b);
}

void tp_kms_backend_handle_hotplug(struct wlr_backend *backend) {
	struct tp_kms_backend *b = backend_from_wlr(backend);
	if (b)
		tp_kms_on_hotplug(b);
}

void tp_kms_backend_handle_flip(struct wlr_backend *backend,
	const struct tam_kms_flip_event *ev) {
	struct tp_kms_backend *b = backend_from_wlr(backend);
	if (b)
		tp_kms_on_flip(b, ev);
}
