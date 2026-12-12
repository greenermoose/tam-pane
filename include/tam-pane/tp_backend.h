/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_TP_BACKEND_H
#define TAM_PANE_TP_BACKEND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_output.h>
#else
#include "tam-pane/platform/native.h"
#endif

/*
 * Native backend registry (P6 0.7.56), replacing wlr_multi_backend and
 * wlr_backend_autocreate. A session registers at most TP_BACKEND_MAX
 * backends (DRM uses two: KMS outputs + direct libinput; headless and
 * nested use one). Entries are a fixed array embedded in tp_server:
 * no heap, no sub-backend state objects, and no selector heuristics.
 *
 * Each entry caches the DRM fd and buffer caps once at registration
 * (wlroots' multi-backend re-scans its children per query) and holds
 * one forwarder listener per signal feeding a direct callback set by
 * the monitor/input modules. The registry must not be copied or moved
 * after the first add: forwarder listeners point at entries.
 *
 * Grouped test/commit replaces wlroots multi-backend's per-call
 * malloc + qsort + copy: states are collected per registered backend
 * in registry order into a fixed stack array, one pass, zero heap.
 * Semantics match wlr_multi_backend: groups run sequentially, first
 * failure stops the rest, atomicity is the backend's own contract.
 * Decisions: arch/backend.md.
 */
#define TP_BACKEND_MAX 4u
#define TP_BACKEND_STATES_MAX 16u

enum tp_backend_kind {
	TP_BACKEND_KMS,
	TP_BACKEND_INPUT,
	TP_BACKEND_HEADLESS,
	TP_BACKEND_NESTED,
	TP_BACKEND_OTHER,
};

struct tp_backend {
	struct tp_hw_backend *wlr;
	enum tp_backend_kind kind;
	int drm_fd; /* cached at add; -1 when the backend has none */
	uint32_t buffer_caps; /* cached at add */
	bool started;
	struct tp_listener new_output_fwd;
	struct tp_listener new_input_fwd;
	struct tp_listener destroy_fwd;
	void (*on_new_output)(void *data, struct tp_hw_output *output);
	void *on_new_output_data;
	void (*on_new_input)(void *data, struct tp_hw_input_device *device);
	void *on_new_input_data;
};

struct tp_backend_registry {
	struct tp_backend entries[TP_BACKEND_MAX];
	size_t len;
	/* Last callbacks set through the setters, inherited by later adds. */
	void (*new_output_cb)(void *data, struct tp_hw_output *output);
	void *new_output_data;
	void (*new_input_cb)(void *data, struct tp_hw_input_device *device);
	void *new_input_data;
};

void tp_backend_registry_init(struct tp_backend_registry *r);

/* Register wlr (ownership passes to the registry). False when full or
 * wlr is NULL; on false the caller still owns wlr. */
bool tp_backend_registry_add(struct tp_backend_registry *r,
	struct tp_hw_backend *wlr, enum tp_backend_kind kind);

/* Direct callbacks applied to every entry, present and future adds
 * made before the call keep working because setters rewrite entries
 * in place; backends added later inherit the stored pair. */
void tp_backend_registry_set_new_output_callback(
	struct tp_backend_registry *r,
	void (*cb)(void *data, struct tp_hw_output *output), void *data);
void tp_backend_registry_set_new_input_callback(
	struct tp_backend_registry *r,
	void (*cb)(void *data, struct tp_hw_input_device *device), void *data);

/* Start every backend in registration order. False on first failure
 * (already-started backends stay started; destroy cleans up). */
bool tp_backend_registry_start(struct tp_backend_registry *r);

/* Remove forwarders, then destroy backends in reverse order. */
void tp_backend_registry_destroy(struct tp_backend_registry *r);

size_t tp_backend_registry_len(const struct tp_backend_registry *r);

/* First backend with a DRM fd, else the first backend, else NULL.
 * This is the backend renderer/allocator/presentation creation sees:
 * on DRM that is the KMS backend, exactly what the multi-backend's
 * get_drm_fd scan returned. */
struct tp_hw_backend *tp_backend_registry_primary_wlr(
	const struct tp_backend_registry *r);
int tp_backend_registry_drm_fd(const struct tp_backend_registry *r);

/* Grouped backend test/commit with zero heap (see header note).
 * Groups run in registry order; states naming an unregistered
 * backend run one-by-one against output->backend. */
bool tp_backend_registry_test_or_commit(struct tp_backend_registry *r,
	const struct tp_hw_backend_output_state *states, size_t states_len,
	bool commit);

#endif
