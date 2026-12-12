/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native backend registry (P6 0.7.56). See tp_backend.h, arch/backend.md. */
#include "tam-pane/input.h"
#include "tam-pane/tp_backend.h"
#include <string.h>
#include <tam.h>

/* tp_input_device kind translation (P6 0.7.56): the one place wlroots
 * device types become native kinds. Declared in tam-pane/input.h. */
enum tp_input_device_kind tp_input_device_kind_from_wlr(int wlr_type) {
	switch (wlr_type) {
	case TP_HW_INPUT_DEVICE_KEYBOARD:
		return TP_INPUT_DEVICE_KIND_KEYBOARD;
	case TP_HW_INPUT_DEVICE_POINTER:
		return TP_INPUT_DEVICE_KIND_POINTER;
	case TP_HW_INPUT_DEVICE_TOUCH:
		return TP_INPUT_DEVICE_KIND_TOUCH;
	case TP_HW_INPUT_DEVICE_TABLET:
		return TP_INPUT_DEVICE_KIND_TABLET;
	case TP_HW_INPUT_DEVICE_TABLET_PAD:
		return TP_INPUT_DEVICE_KIND_TABLET_PAD;
	case TP_HW_INPUT_DEVICE_SWITCH:
		return TP_INPUT_DEVICE_KIND_SWITCH;
	default:
		return TP_INPUT_DEVICE_KIND_OTHER;
	}
}

const char *tp_input_device_kind_name(enum tp_input_device_kind kind) {
	switch (kind) {
	case TP_INPUT_DEVICE_KIND_KEYBOARD:
		return "keyboard";
	case TP_INPUT_DEVICE_KIND_POINTER:
		return "pointer";
	case TP_INPUT_DEVICE_KIND_TOUCH:
		return "touch";
	case TP_INPUT_DEVICE_KIND_TABLET:
		return "tablet";
	case TP_INPUT_DEVICE_KIND_TABLET_PAD:
		return "tablet_pad";
	case TP_INPUT_DEVICE_KIND_SWITCH:
		return "switch";
	default:
		return "unknown";
	}
}

const char *tp_input_device_type_name(int type) {
	return tp_input_device_kind_name(tp_input_device_kind_from_wlr(type));
}

static void fwd_new_output(struct tp_listener *l, void *data) {
	struct tp_backend *e = tp_container_of(l, e, new_output_fwd);
	if (e->on_new_output)
		e->on_new_output(e->on_new_output_data, data);
}

static void fwd_new_input(struct tp_listener *l, void *data) {
	struct tp_backend *e = tp_container_of(l, e, new_input_fwd);
	if (e->on_new_input)
		e->on_new_input(e->on_new_input_data, data);
}

static void fwd_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_backend *e = tp_container_of(l, e, destroy_fwd);
	if (e->new_output_fwd.notify) {
		tp_list_remove(&e->new_output_fwd.link);
		e->new_output_fwd.notify = NULL;
	}
	if (e->new_input_fwd.notify) {
		tp_list_remove(&e->new_input_fwd.link);
		e->new_input_fwd.notify = NULL;
	}
	if (e->destroy_fwd.notify) {
		tp_list_remove(&e->destroy_fwd.link);
		e->destroy_fwd.notify = NULL;
	}
	e->wlr = NULL;
	e->drm_fd = -1;
	e->started = false;
}

void tp_backend_registry_init(struct tp_backend_registry *r) {
	if (r)
		memset(r, 0, sizeof(*r));
}

bool tp_backend_registry_add(struct tp_backend_registry *r,
	struct tp_hw_backend *wlr, enum tp_backend_kind kind) {
	if (!r || !wlr || r->len >= TP_BACKEND_MAX)
		return false;
	struct tp_backend *e = &r->entries[r->len];
	memset(e, 0, sizeof(*e));
	e->wlr = wlr;
	e->kind = kind;
	e->drm_fd = tp_hw_backend_get_drm_fd(wlr);
	e->buffer_caps = wlr->buffer_caps;
	e->on_new_output = r->new_output_cb;
	e->on_new_output_data = r->new_output_data;
	e->on_new_input = r->new_input_cb;
	e->on_new_input_data = r->new_input_data;
	e->new_output_fwd.notify = fwd_new_output;
	tp_signal_add(&wlr->events.new_output, &e->new_output_fwd);
	e->new_input_fwd.notify = fwd_new_input;
	tp_signal_add(&wlr->events.new_input, &e->new_input_fwd);
	e->destroy_fwd.notify = fwd_destroy;
	tp_signal_add(&wlr->events.destroy, &e->destroy_fwd);
	r->len++;
	return true;
}

void tp_backend_registry_set_new_output_callback(
		struct tp_backend_registry *r,
		void (*cb)(void *data, struct tp_hw_output *output), void *data) {
	if (!r)
		return;
	r->new_output_cb = cb;
	r->new_output_data = data;
	for (size_t i = 0; i < r->len; i++) {
		r->entries[i].on_new_output = cb;
		r->entries[i].on_new_output_data = data;
	}
}

void tp_backend_registry_set_new_input_callback(
		struct tp_backend_registry *r,
		void (*cb)(void *data, struct tp_hw_input_device *device), void *data) {
	if (!r)
		return;
	r->new_input_cb = cb;
	r->new_input_data = data;
	for (size_t i = 0; i < r->len; i++) {
		r->entries[i].on_new_input = cb;
		r->entries[i].on_new_input_data = data;
	}
}

bool tp_backend_registry_start(struct tp_backend_registry *r) {
	if (!r || r->len == 0)
		return false;
	for (size_t i = 0; i < r->len; i++) {
		struct tp_backend *e = &r->entries[i];
		if (!e->wlr || e->started)
			continue;
		if (!tp_hw_backend_start(e->wlr)) {
			tam_log_error("tp backend: %s backend failed to start",
				e->kind == TP_BACKEND_KMS ? "KMS" :
				e->kind == TP_BACKEND_INPUT ? "input" :
				e->kind == TP_BACKEND_HEADLESS ? "headless" :
				e->kind == TP_BACKEND_NESTED ? "nested" : "unknown");
			return false;
		}
		e->started = true;
	}
	return true;
}

void tp_backend_registry_destroy(struct tp_backend_registry *r) {
	if (!r)
		return;
	for (size_t i = 0; i < r->len; i++) {
		struct tp_backend *e = &r->entries[i];
		if (e->new_output_fwd.notify)
			tp_list_remove(&e->new_output_fwd.link);
		if (e->new_input_fwd.notify)
			tp_list_remove(&e->new_input_fwd.link);
		if (e->destroy_fwd.notify)
			tp_list_remove(&e->destroy_fwd.link);
		e->new_output_fwd.notify = NULL;
		e->new_input_fwd.notify = NULL;
		e->destroy_fwd.notify = NULL;
	}
	for (size_t i = r->len; i > 0; i--) {
		if (r->entries[i - 1].wlr)
			tp_hw_backend_destroy(r->entries[i - 1].wlr);
	}
	memset(r, 0, sizeof(*r));
}

size_t tp_backend_registry_len(const struct tp_backend_registry *r) {
	return r ? r->len : 0;
}

struct tp_hw_backend *tp_backend_registry_primary_wlr(
	const struct tp_backend_registry *r) {
	if (!r || r->len == 0)
		return NULL;
	for (size_t i = 0; i < r->len; i++) {
		if (r->entries[i].drm_fd >= 0)
			return r->entries[i].wlr;
	}
	return r->entries[0].wlr;
}

int tp_backend_registry_drm_fd(const struct tp_backend_registry *r) {
	if (!r)
		return -1;
	for (size_t i = 0; i < r->len; i++) {
		if (r->entries[i].drm_fd >= 0)
			return r->entries[i].drm_fd;
	}
	return -1;
}

static bool backend_test_or_commit_one(struct tp_hw_backend *backend,
	const struct tp_hw_backend_output_state *states, size_t len, bool commit) {
	return commit ? tp_hw_backend_commit(backend, states, len)
				  : tp_hw_backend_test(backend, states, len);
}

bool tp_backend_registry_test_or_commit(struct tp_backend_registry *r,
	const struct tp_hw_backend_output_state *states, size_t states_len,
	bool commit) {
	if (states_len == 0)
		return true;
	if (!states)
		return false;
	for (size_t i = 0; i < states_len; i++) {
		if (!states[i].output || !states[i].output->backend)
			return false;
	}
	/* Single-backend fast path (0.7.59): 100% of single-GPU KMS, headless,
	 * and nested sessions share one backend; forward states directly with
	 * zero stack copies. */
	struct tp_hw_backend *first = states[0].output->backend;
	bool all_same = true;
	for (size_t i = 1; i < states_len; i++) {
		if (states[i].output->backend != first) {
			all_same = false;
			break;
		}
	}
	if (all_same)
		return backend_test_or_commit_one(first, states, states_len, commit);
	/* Oversized batches: one-by-one against the owning backend. The
	 * grouping below needs a stack array; sessions have at most a
	 * handful of outputs, so this is a correctness fallback only. */
	if (states_len > TP_BACKEND_STATES_MAX) {
		for (size_t i = 0; i < states_len; i++) {
			if (!backend_test_or_commit_one(states[i].output->backend,
					&states[i], 1, commit))
				return false;
		}
		return true;
	}

	size_t matched = 0;
	if (r) {
		for (size_t e = 0; e < r->len; e++) {
			struct tp_hw_backend_output_state grouped[TP_BACKEND_STATES_MAX];
			size_t n = 0;
			for (size_t i = 0; i < states_len; i++) {
				if (states[i].output->backend == r->entries[e].wlr)
					grouped[n++] = states[i];
			}
			if (n == 0)
				continue;
			matched += n;
			if (!backend_test_or_commit_one(r->entries[e].wlr, grouped, n,
					commit))
				return false;
		}
	}
	/* States from an unregistered backend: same one-by-one fallback. */
	if (matched < states_len) {
		for (size_t i = 0; i < states_len; i++) {
			bool registered = false;
			if (r) {
				for (size_t e = 0; e < r->len; e++) {
					if (states[i].output->backend == r->entries[e].wlr)
						registered = true;
				}
			}
			if (!registered &&
				!backend_test_or_commit_one(states[i].output->backend,
					&states[i], 1, commit))
				return false;
		}
	}
	return true;
}
