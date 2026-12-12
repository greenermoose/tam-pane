/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Device-session adapter: backed unconditionally by libtam-session.a
 * (wlr_session retired in P6 0.7.2), plus an injectable ops seam for tests. */
#include "tam-pane/session.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_session.h>

enum tp_session_kind {
	TP_SESSION_KIND_TAM = 0,
	TP_SESSION_KIND_OPS,
};

struct tp_session_impl {
	struct tp_session pub;
	enum tp_session_kind kind;
	tam_loop_t *loop;
	bool destroying;
	bool disconnected;
	bool in_dispatch;

	/* libtam-session backend */
	struct tam_session *tam;
	bool tam_watched;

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

/* ---- libtam-session glue ---- */

static void session_emit_disconnect(struct tp_session_impl *impl) {
	if (impl->disconnected || impl->destroying)
		return;
	impl->disconnected = true;
	if (impl->tam_watched) {
		tam_loop_unwatch(impl->loop, tam_session_fd(impl->tam));
		impl->tam_watched = false;
	}
	wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
}

static void on_tam_session_readable(int fd, unsigned mask, void *data) {
	(void)fd;
	struct tp_session_impl *impl = data;
	if (!impl || !impl->tam || impl->destroying)
		return;

	impl->in_dispatch = true;

	if (mask & TAM_FD_ERROR) {
		tam_log_warn("tam session: system D-Bus hangup/error");
		session_emit_disconnect(impl);
		goto done;
	}

	struct tam_session_event evs[TAM_SESSION_MAX_EVENTS];
	size_t count = 0;
	struct tam_session_error err;
	enum tam_session_result rc = tam_session_dispatch(impl->tam,
		evs, TAM_SESSION_MAX_EVENTS, &count, &err);
	for (size_t i = 0; i < count && !impl->destroying; ++i) {
		switch (evs[i].kind) {
		case TAM_SESSION_EVENT_ACTIVE_CHANGED:
			emit_active(impl, evs[i].active);
			break;
		case TAM_SESSION_EVENT_DISCONNECTED:
			tam_log_warn("tam session: disconnected from logind");
			session_emit_disconnect(impl);
			goto done;
		case TAM_SESSION_EVENT_DEVICE_PAUSED:
		case TAM_SESSION_EVENT_DEVICE_RESUMED:
		case TAM_SESSION_EVENT_DEVICE_GONE:
			break;
		}
	}
	if (rc == TAM_SESSION_DISCONNECTED && !impl->destroying)
		session_emit_disconnect(impl);

done:
	impl->in_dispatch = false;
	if (impl->destroying)
		free(impl);
}

static void on_tam_session_deferred(void *data) {
	on_tam_session_readable(-1, 0, data);
}

/* A blocking libtam call (SwitchTo, TakeDevice, ReleaseDevice) reads the
 * bus while it waits for its reply and queues the logind signals it reads
 * there, such as the PauseDevice and Active=false that SwitchTo itself
 * causes. The socket is then empty, so the fd watch stays quiet until
 * logind's next message, which is the return to this VT: tam-pane kept
 * drawing on a VT it no longer owned (B49). Deliver the queue on the next
 * loop pass instead. */
static void after_blocking_call(struct tp_session_impl *impl) {
	if (impl->destroying || !impl->tam_watched)
		return;
	if (tam_loop_defer(impl->loop, on_tam_session_deferred, impl) < 0)
		tam_log_error("tam session: cannot queue logind event dispatch");
}

static int tam_open_file_impl(struct tp_session_impl *impl, const char *path) {
	if (!impl->tam || !path)
		return -1;
	int fd = -1;
	struct tam_session_error err;
	enum tam_session_result rc = tam_session_open_device(impl->tam, path,
		&fd, &err);
	after_blocking_call(impl);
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
	after_blocking_call(impl);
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
	after_blocking_call(impl);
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
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_SESSION");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_SESSION=wlr was retired in P6 0.7.2; "
			"libtam-session is the only DRM session backend");
		return false;
	}
	tam_log_error("unknown TAM_PANE_SESSION='%s' "
		"(wlr_session was retired in P6 0.7.2)", choice);
	return false;
}

struct tp_session *tp_session_create(tam_loop_t *loop) {
	if (!loop || !tp_session_env_valid(NULL))
		return NULL;
	return tp_session_create_with_transport(loop, NULL, NULL);
}

struct tp_session *tp_session_create_with_transport(tam_loop_t *loop,
	const struct tam_session_transport_ops *transport, void *transport_ctx) {
	if (!loop)
		return NULL;

	struct tp_session_impl *impl = calloc(1, sizeof(*impl));
	if (!impl)
		return NULL;
	impl->loop = loop;
	impl->kind = TP_SESSION_KIND_TAM;
	wl_signal_init(&impl->pub.events.active);
	wl_signal_init(&impl->pub.events.destroy);

	struct tam_session_error err;
	enum tam_session_result rc = transport ?
		tam_session_open_with(NULL, transport, transport_ctx, &impl->tam, &err) :
		tam_session_open(NULL, &impl->tam, &err);
	if (rc != TAM_SESSION_OK || !impl->tam) {
		tam_log_error("tam session: cannot open logind session: %s (errno=%d)",
			err.message, err.system_errno);
		free(impl);
		return NULL;
	}
	impl->pub.active = tam_session_is_active(impl->tam);
	int sfd = tam_session_fd(impl->tam);
	if (sfd >= 0) {
		impl->tam_watched = tam_loop_watch(loop, sfd, TAM_FD_READ,
			on_tam_session_readable, impl) == 0;
		if (!impl->tam_watched) {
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

struct tp_session *tp_session_create_with_ops(tam_loop_t *loop,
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

	if (!impl->disconnected) {
		impl->disconnected = true;
		wl_signal_emit_mutable(&impl->pub.events.destroy, NULL);
	}

	if (impl->kind == TP_SESSION_KIND_TAM) {
		tam_loop_defer_cancel(impl->loop, on_tam_session_deferred, impl);
		if (impl->tam_watched) {
			tam_loop_unwatch(impl->loop, tam_session_fd(impl->tam));
			impl->tam_watched = false;
		}
		if (impl->tam) {
			tam_session_close(impl->tam);
			impl->tam = NULL;
		}
	} else if (impl->kind == TP_SESSION_KIND_OPS) {
		if (impl->ops.destroy)
			impl->ops.destroy(impl->ops_ctx);
	}
	if (!impl->in_dispatch)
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
	case TP_SESSION_KIND_TAM: {
		if (!impl->tam)
			return false;
		struct tam_session_error err;
		enum tam_session_result rc = tam_session_switch_vt(impl->tam, vt, &err);
		after_blocking_call(impl);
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
