/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Thin compositor device-session abstraction backed by libtam-session.a
 * (wlr_session retired in P6 0.7.2), plus an injectable ops seam for tests. */
#ifndef TAM_PANE_SESSION_H
#define TAM_PANE_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <tam_loop.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_session {
	bool active;
	struct {
		struct tp_signal active;   /* data = NULL; read session->active */
		struct tp_signal destroy;  /* data = NULL */
	} events;
};

/* Injectable operations seam for hardware-free unit tests. */
struct tp_session_ops {
	int (*open_file)(void *ctx, const char *path);
	void (*close_file)(void *ctx, int fd);
	int (*find_gpu)(void *ctx, int *out_fd);
	bool (*change_vt)(void *ctx, unsigned int vt);
	void (*destroy)(void *ctx);
};

/* Validate TAM_PANE_SESSION env var ("tam" or unset).
 * Rejects retired "wlr" and unknown values with a diagnostic. */
bool tp_session_env_valid(bool *out_use_tam);

/* Create a DRM session backed by libtam-session.a. */
struct tp_session *tp_session_create(tam_loop_t *loop);

/* Create a libtam-session over a test transport (a fake logind). NULL
 * transport uses the system bus, as tp_session_create does. */
struct tam_session_transport_ops;
struct tp_session *tp_session_create_with_transport(tam_loop_t *loop,
	const struct tam_session_transport_ops *transport, void *transport_ctx);

/* Create a test session backed by injectable ops (no hardware or logind). */
struct tp_session *tp_session_create_with_ops(tam_loop_t *loop,
	bool initial_active, const struct tp_session_ops *ops, void *ops_ctx);

void tp_session_destroy(struct tp_session *session);

bool tp_session_is_active(const struct tp_session *session);
bool tp_session_is_tam(const struct tp_session *session);

int tp_session_open_file(struct tp_session *session, const char *path);
void tp_session_close_file(struct tp_session *session, int fd);

/* Find and open the single primary DRM GPU fd.
 * Returns 1 on success (with *out_fd set), 0 if none found, -1 on error
 * (including >1 GPU refusal). */
int tp_session_find_gpu(struct tp_session *session, int *out_fd);

bool tp_session_change_vt(struct tp_session *session, unsigned int vt);

/* Test helpers for driving state transitions on ops-backed sessions. */
void tp_session_test_set_active(struct tp_session *session, bool active);
void tp_session_test_disconnect(struct tp_session *session);

#endif
