/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Thin compositor device-session abstraction isolating libtam-session.a
 * (default in 0.7.1) and wlr_session (fallback via TAM_PANE_SESSION=wlr). */
#ifndef TAM_PANE_SESSION_H
#define TAM_PANE_SESSION_H

#include <stdbool.h>
#include <stddef.h>
#include <wayland-server-core.h>

struct tp_session {
	bool active;
	struct {
		struct wl_signal active;   /* data = NULL; read session->active */
		struct wl_signal destroy;  /* data = NULL */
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

/* Validate TAM_PANE_SESSION env var ("tam", "wlr", or unset -> "tam").
 * Returns false and logs a diagnostic on unknown values. */
bool tp_session_env_valid(bool *out_use_tam);

/* Create a DRM session using TAM_PANE_SESSION=tam|wlr (default tam in 0.7.1). */
struct tp_session *tp_session_create(struct wl_event_loop *loop);

/* Create a test session backed by injectable ops (no hardware or logind). */
struct tp_session *tp_session_create_with_ops(struct wl_event_loop *loop,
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
