/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Device-session adapter: wraps wlr_session (default in 0.7.0) or
 * libtam-session.a (TAM_PANE_SESSION=tam), plus an injectable ops seam. */
#include "tam-pane/session.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_session.h>
#include <wlr/backend/session.h>

#define TP_SESSION_MAX_WLR_DEVS 64

enum tp_session_kind {
	TP_SESSION_KIND_WLR = 0,
	TP_SESSION_KIND_TAM,
	TP_SESSION_KIND_OPS,
};

struct tp_wlr_dev_slot {
	bool used;
	int fd;
	struct wlr_device *dev;
};

struct tp_session_impl {
	struct tp_session pub;
	enum tp_session_kind kind;
	struct wl_event_loop *loop;
	bool destroying;

	/* wlr_session backend */
	struct wlr_session *wlr;
	struct wl_listener wlr_active;
	struct wl_listener wlr_destroy;
	struct tp_wlr_dev_slot wlr_devs[TP_SESSION_MAX_WLR_DEVS];

	/* libtam-session backend */
	struct tam_session *tam;
	struct wl_event_source *tam_source;

	/* injectable test ops backend */
	struct tp_session_ops ops;
	void *ops_ctx;
};

static struct tp_session_impl *impl_from_pub(struct tp_session *pub) {
	if (!pub)
		return NULL;
	return wl_container_of(pub, (struct tp_session_impl *)NULL, pub);
}

static const struct tp_session_impl *impl_from_const_pub(
	const struct tp_session *pub) {
	if (!pub)
		return NULL;
	return wl_container_of(pub, (const struct tp_session_impl *)NULL, pub);
}

static void emit_active(struct tp_session_impl *impl, bool active) {
	if (impl->pub.active == active)
		return;
	impl->pub.active = active;
	wl_signal_emit_mutable(&impl->pub.events.active, NULL);
}

/* ---- wlr_session glue (retired in 0.7.2) ---- */

static void on_wlr_active(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_session_impl *impl = wl_container_of(l, impl, wlr_active);
	if (!impl->wlr)
		return;
	emit_active(impl, impl->wlr->active);
}

static void on_wlr_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_session_impl *impl = wl_container_of(l, impl, wlr_destroy);
	impl->wlr = NULL;
	if (!impl->destroying)
		wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
}

static int wlr_track_device(struct tp_session_impl *impl,
	struct wlr_device *dev) {
	if (!dev)
		return -1;
	for (size_t i = 0; i < TP_SESSION_MAX_WLR_DEVS; ++i) {
		if (!impl->wlr_devs[i].used) {
			impl->wlr_devs[i].used = true;
			impl->wlr_devs[i].fd = dev->fd;
			impl->wlr_devs[i].dev = dev;
			return dev->fd;
		}
	}
	tam_log_warn("tp_session(wlr): device table full (%d); closing fd %d",
		TP_SESSION_MAX_WLR_DEVS, dev->fd);
	if (impl->wlr)
		wlr_session_close_file(impl->wlr, dev);
	errno = EMFILE;
	return -1;
}

static int wlr_open_file_impl(struct tp_session_impl *impl, const char *path) {
	if (!impl->wlr || !path)
		return -1;
	struct wlr_device *dev = wlr_session_open_file(impl->wlr, path);
	if (!dev)
		return -1;
	return wlr_track_device(impl, dev);
}

static void wlr_close_file_impl(struct tp_session_impl *impl, int fd) {
	if (!impl->wlr || fd < 0)
		return;
	for (size_t i = 0; i < TP_SESSION_MAX_WLR_DEVS; ++i) {
		if (impl->wlr_devs[i].used && impl->wlr_devs[i].fd == fd) {
			struct wlr_device *dev = impl->wlr_devs[i].dev;
			impl->wlr_devs[i].used = false;
			impl->wlr_devs[i].fd = -1;
			impl->wlr_devs[i].dev = NULL;
			wlr_session_close_file(impl->wlr, dev);
			return;
		}
	}
}

static int wlr_find_gpu_impl(struct tp_session_impl *impl, int *out_fd) {
	if (!impl->wlr || !out_fd)
		return -1;
	*out_fd = -1;
	struct wlr_device *gpus[2] = {0};
	ssize_t ngpus = wlr_session_find_gpus(impl->wlr, 2, gpus);
	if (ngpus <= 0) {
		tam_log_error("tam backend: no DRM GPU found");
		return 0;
	}
	if (ngpus > 1) {
		tam_log_error("tam backend: only one GPU is supported; refusing secondary GPU");
		for (ssize_t i = 0; i < ngpus; ++i)
			wlr_session_close_file(impl->wlr, gpus[i]);
		return -1;
	}
	int fd = wlr_track_device(impl, gpus[0]);
	if (fd < 0)
		return -1;
	*out_fd = fd;
	return 1;
}

/* ---- libtam-session glue ---- */

static int on_tam_session_readable(int fd, uint32_t mask, void *data) {
	(void)fd;
	struct tp_session_impl *impl = data;
	if (!impl || !impl->tam || impl->destroying)
		return 0;

	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		tam_log_warn("tam session: system D-Bus hangup/error");
		if (impl->tam_source) {
			wl_event_source_remove(impl->tam_source);
			impl->tam_source = NULL;
		}
		wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
		return 0;
	}

	struct tam_session_event evs[TAM_SESSION_MAX_EVENTS];
	size_t count = 0;
	struct tam_session_error err;
	enum tam_session_result rc = tam_session_dispatch(impl->tam,
		evs, TAM_SESSION_MAX_EVENTS, &count, &err);
	for (size_t i = 0; i < count; ++i) {
		switch (evs[i].kind) {
		case TAM_SESSION_EVENT_ACTIVE_CHANGED:
			emit_active(impl, evs[i].active);
			break;
		case TAM_SESSION_EVENT_DISCONNECTED:
			tam_log_warn("tam session: disconnected from logind");
			if (impl->tam_source) {
				wl_event_source_remove(impl->tam_source);
				impl->tam_source = NULL;
			}
			wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
			return 0;
		case TAM_SESSION_EVENT_DEVICE_PAUSED:
		case TAM_SESSION_EVENT_DEVICE_RESUMED:
		case TAM_SESSION_EVENT_DEVICE_GONE:
			break;
		}
	}
	if (rc == TAM_SESSION_DISCONNECTED && !impl->destroying) {
		if (impl->tam_source) {
			wl_event_source_remove(impl->tam_source);
			impl->tam_source = NULL;
		}
		wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
	}
	return 0;
}

static int tam_open_file_impl(struct tp_session_impl *impl, const char *path) {
	if (!impl->tam || !path)
		return -1;
	int fd = -1;
	struct tam_session_error err;
	enum tam_session_result rc = tam_session_open_device(impl->tam, path,
		&fd, &err);
	if (rc != TAM_SESSION_OK) {
		errno = err.system_errno ? err.system_errno : EACCES;
		return -1;
	}
	return fd;
}

static void tam_close_file_impl(struct tp_session_impl *impl, int fd) {
	if (!impl->tam || fd < 0)
		return;
	struct tam_session_error err;
	(void)tam_session_close_device(impl->tam, fd, &err);
}

static int tam_find_gpu_impl(struct tp_session_impl *impl, int *out_fd) {
	if (!impl->tam || !out_fd)
		return -1;
	*out_fd = -1;
	struct tam_session_gpu_info gpus[2];
	size_t count = 0;
	struct tam_session_error err;
	enum tam_session_result rc = tam_session_find_gpus(gpus, 2, &count, &err);
	if (rc != TAM_SESSION_OK || count == 0) {
		tam_log_error("tam session: no DRM GPU found (%s)",
			rc != TAM_SESSION_OK ? err.message : "none");
		return 0;
	}
	if (count > 1) {
		tam_log_error("tam backend: only one GPU is supported; refusing secondary GPU");
		return -1;
	}
	int fd = -1;
	rc = tam_session_open_device(impl->tam, gpus[0].path, &fd, &err);
	if (rc != TAM_SESSION_OK || fd < 0) {
		tam_log_error("tam session: cannot take GPU '%s': %s (errno=%d)",
			gpus[0].path, err.message, err.system_errno);
		return -1;
	}
	*out_fd = fd;
	return 1;
}

/* ---- Public API ---- */

bool tp_session_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = false;
	const char *choice = getenv("TAM_PANE_SESSION");
	if (!choice || !*choice || strcmp(choice, "wlr") == 0)
		return true;
	if (strcmp(choice, "tam") == 0) {
		if (out_use_tam)
			*out_use_tam = true;
		return true;
	}
	tam_log_error("unknown TAM_PANE_SESSION='%s' (expected 'wlr' or 'tam')",
		choice);
	return false;
}

struct tp_session *tp_session_create(struct wl_event_loop *loop) {
	if (!loop)
		return NULL;
	bool use_tam = false;
	if (!tp_session_env_valid(&use_tam))
		return NULL;

	struct tp_session_impl *impl = calloc(1, sizeof(*impl));
	if (!impl)
		return NULL;
	impl->loop = loop;
	wl_signal_init(&impl->pub.events.active);
	wl_signal_init(&impl->pub.events.destroy);

	if (use_tam) {
		impl->kind = TP_SESSION_KIND_TAM;
		struct tam_session_error err;
		enum tam_session_result rc = tam_session_open(NULL, &impl->tam, &err);
		if (rc != TAM_SESSION_OK || !impl->tam) {
			tam_log_error("tam session: cannot open logind session: %s (errno=%d)",
				err.message, err.system_errno);
			free(impl);
			return NULL;
		}
		impl->pub.active = tam_session_is_active(impl->tam);
		int sfd = tam_session_fd(impl->tam);
		if (sfd >= 0) {
			impl->tam_source = wl_event_loop_add_fd(loop, sfd,
				WL_EVENT_READABLE, on_tam_session_readable, impl);
			if (!impl->tam_source) {
				tam_log_error("tam session: cannot watch D-Bus fd");
				tam_session_close(impl->tam);
				free(impl);
				return NULL;
			}
		}
		tam_log_info("session: libtam-session (seat=%s vt=%u active=%d)",
			tam_session_seat_name(impl->tam),
			tam_session_vt(impl->tam),
			impl->pub.active ? 1 : 0);
		return &impl->pub;
	}

	impl->kind = TP_SESSION_KIND_WLR;
	impl->wlr = wlr_session_create(loop);
	if (!impl->wlr) {
		tam_log_error("tam backend: cannot create wlr_session");
		free(impl);
		return NULL;
	}
	impl->pub.active = impl->wlr->active;
	impl->wlr_active.notify = on_wlr_active;
	wl_signal_add(&impl->wlr->events.active, &impl->wlr_active);
	impl->wlr_destroy.notify = on_wlr_destroy;
	wl_signal_add(&impl->wlr->events.destroy, &impl->wlr_destroy);
	return &impl->pub;
}

struct tp_session *tp_session_create_with_ops(struct wl_event_loop *loop,
	bool initial_active, const struct tp_session_ops *ops, void *ops_ctx) {
	if (!ops)
		return NULL;
	struct tp_session_impl *impl = calloc(1, sizeof(*impl));
	if (!impl)
		return NULL;
	impl->kind = TP_SESSION_KIND_OPS;
	impl->loop = loop;
	impl->pub.active = initial_active;
	impl->ops = *ops;
	impl->ops_ctx = ops_ctx;
	wl_signal_init(&impl->pub.events.active);
	wl_signal_init(&impl->pub.events.destroy);
	return &impl->pub;
}

void tp_session_destroy(struct tp_session *session) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || impl->destroying)
		return;
	impl->destroying = true;

	wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);

	if (impl->kind == TP_SESSION_KIND_WLR) {
		if (impl->wlr_active.notify) {
			wl_list_remove(&impl->wlr_active.link);
			impl->wlr_active.notify = NULL;
		}
		if (impl->wlr_destroy.notify) {
			wl_list_remove(&impl->wlr_destroy.link);
			impl->wlr_destroy.notify = NULL;
		}
		if (impl->wlr) {
			for (size_t i = 0; i < TP_SESSION_MAX_WLR_DEVS; ++i) {
				if (impl->wlr_devs[i].used && impl->wlr_devs[i].dev) {
					wlr_session_close_file(impl->wlr, impl->wlr_devs[i].dev);
					impl->wlr_devs[i].used = false;
					impl->wlr_devs[i].dev = NULL;
				}
			}
			wlr_session_destroy(impl->wlr);
			impl->wlr = NULL;
		}
	} else if (impl->kind == TP_SESSION_KIND_TAM) {
		if (impl->tam_source) {
			wl_event_source_remove(impl->tam_source);
			impl->tam_source = NULL;
		}
		if (impl->tam) {
			tam_session_close(impl->tam);
			impl->tam = NULL;
		}
	} else if (impl->kind == TP_SESSION_KIND_OPS) {
		if (impl->ops.destroy)
			impl->ops.destroy(impl->ops_ctx);
	}
	free(impl);
}

bool tp_session_is_active(const struct tp_session *session) {
	return session ? session->active : true;
}

bool tp_session_is_tam(const struct tp_session *session) {
	const struct tp_session_impl *impl = impl_from_const_pub(session);
	return impl && impl->kind == TP_SESSION_KIND_TAM;
}

int tp_session_open_file(struct tp_session *session, const char *path) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || !path)
		return -1;
	switch (impl->kind) {
	case TP_SESSION_KIND_WLR:
		return wlr_open_file_impl(impl, path);
	case TP_SESSION_KIND_TAM:
		return tam_open_file_impl(impl, path);
	case TP_SESSION_KIND_OPS:
		return impl->ops.open_file ?
			impl->ops.open_file(impl->ops_ctx, path) : -1;
	}
	return -1;
}

void tp_session_close_file(struct tp_session *session, int fd) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || fd < 0)
		return;
	switch (impl->kind) {
	case TP_SESSION_KIND_WLR:
		wlr_close_file_impl(impl, fd);
		break;
	case TP_SESSION_KIND_TAM:
		tam_close_file_impl(impl, fd);
		break;
	case TP_SESSION_KIND_OPS:
		if (impl->ops.close_file)
			impl->ops.close_file(impl->ops_ctx, fd);
		break;
	}
}

int tp_session_find_gpu(struct tp_session *session, int *out_fd) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || !out_fd)
		return -1;
	switch (impl->kind) {
	case TP_SESSION_KIND_WLR:
		return wlr_find_gpu_impl(impl, out_fd);
	case TP_SESSION_KIND_TAM:
		return tam_find_gpu_impl(impl, out_fd);
	case TP_SESSION_KIND_OPS:
		return impl->ops.find_gpu ?
			impl->ops.find_gpu(impl->ops_ctx, out_fd) : -1;
	}
	return -1;
}

bool tp_session_change_vt(struct tp_session *session, unsigned int vt) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || vt == 0u)
		return false;
	switch (impl->kind) {
	case TP_SESSION_KIND_WLR:
		return impl->wlr ? wlr_session_change_vt(impl->wlr, vt) : false;
	case TP_SESSION_KIND_TAM: {
		if (!impl->tam)
			return false;
		struct tam_session_error err;
		enum tam_session_result rc = tam_session_switch_vt(impl->tam, vt, &err);
		if (rc != TAM_SESSION_OK) {
			tam_log_warn("tam session: SwitchTo(%u) failed: %s (errno=%d)",
				vt, err.message, err.system_errno);
			return false;
		}
		return true;
	}
	case TP_SESSION_KIND_OPS:
		return impl->ops.change_vt ?
			impl->ops.change_vt(impl->ops_ctx, vt) : false;
	}
	return false;
}

void tp_session_test_set_active(struct tp_session *session, bool active) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || impl->kind != TP_SESSION_KIND_OPS)
		return;
	emit_active(impl, active);
}

void tp_session_test_disconnect(struct tp_session *session) {
	struct tp_session_impl *impl = impl_from_pub(session);
	if (!impl || impl->kind != TP_SESSION_KIND_OPS || impl->destroying)
		return;
	wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
}
