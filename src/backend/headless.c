/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own headless test backend (P6 0.7.26): TAM_PANE_HEADLESS=tam only. */
#include "tam-pane/headless.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layer.h>

#define TP_HEADLESS_DEFAULT_REFRESH (60 * 1000) /* 60 Hz, mHz */
#define TP_HEADLESS_DEFAULT_WIDTH 1280
#define TP_HEADLESS_DEFAULT_HEIGHT 720

static const uint32_t TP_HEADLESS_SUPPORTED_STATE =
	WLR_OUTPUT_STATE_BACKEND_OPTIONAL |
	WLR_OUTPUT_STATE_BUFFER |
	WLR_OUTPUT_STATE_ENABLED |
	WLR_OUTPUT_STATE_MODE;

struct tp_headless_backend {
	struct wlr_backend wlr;
	struct wl_event_loop *event_loop;
	struct wl_list outputs;
	struct wl_listener event_loop_destroy;
	bool started;
	bool destroying;
	size_t initial_outputs;
};

struct tp_headless_output {
	struct wlr_output wlr;
	struct tp_headless_backend *backend;
	struct wl_list link;
	struct wl_event_source *frame_timer;
	struct wl_event_source *present_idle;
	uint32_t pending_present_seq;
	bool present_pending;
	int frame_delay; /* ms */
};

static const struct wlr_backend_impl tp_headless_backend_impl;
static const struct wlr_output_impl tp_headless_output_impl;
static size_t tp_headless_last_output_num;

bool tp_headless_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_HEADLESS");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_HEADLESS=wlr was retired in P6 0.7.26; "
			"tam-pane owns the headless test backend");
		return false;
	}
	tam_log_error("unknown TAM_PANE_HEADLESS='%s' (expected 'tam')",
		choice);
	return false;
}

bool tp_headless_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_headless_env_valid(&use_tam))
		return false;
	return use_tam;
}

static struct tp_headless_backend *backend_from_wlr(struct wlr_backend *wlr) {
	if (!wlr || wlr->impl != &tp_headless_backend_impl)
		return NULL;
	struct tp_headless_backend *b = wl_container_of(wlr, b, wlr);
	return b;
}

bool tp_backend_is_tam_headless(const struct wlr_backend *backend) {
	return backend && backend->impl == &tp_headless_backend_impl;
}

static struct tp_headless_output *output_from_wlr(struct wlr_output *wlr) {
	if (!wlr || wlr->impl != &tp_headless_output_impl)
		return NULL;
	struct tp_headless_output *o = wl_container_of(wlr, o, wlr);
	return o;
}

static bool output_pending_enabled(struct wlr_output *output,
	const struct wlr_output_state *state) {
	if (state->committed & WLR_OUTPUT_STATE_ENABLED)
		return state->enabled;
	return output->enabled;
}

static void output_update_refresh(struct tp_headless_output *output,
	int32_t refresh) {
	if (refresh <= 0)
		refresh = TP_HEADLESS_DEFAULT_REFRESH;
	output->frame_delay = 1000000 / refresh;
	if (output->frame_delay < 1)
		output->frame_delay = 1;
}

static size_t parse_headless_outputs_env(void) {
	const char *outputs_str = getenv("WLR_HEADLESS_OUTPUTS");
	if (outputs_str == NULL)
		return 1;
	char *end = NULL;
	long outputs = strtol(outputs_str, &end, 10);
	if (end == outputs_str || *end || outputs < 0) {
		tam_log_error("WLR_HEADLESS_OUTPUTS specified with invalid integer, "
			"ignoring");
		return 1;
	}
	return (size_t)outputs;
}

static void clear_present_idle(struct tp_headless_output *output) {
	if (output->present_idle) {
		wl_event_source_remove(output->present_idle);
		output->present_idle = NULL;
	}
	output->present_pending = false;
}

static void on_present_idle(void *data) {
	struct tp_headless_output *output = data;
	output->present_idle = NULL;
	if (!output->present_pending)
		return;
	output->present_pending = false;
	struct wlr_output_event_present event = {
		.commit_seq = output->pending_present_seq,
		.presented = true,
	};
	wlr_output_send_present(&output->wlr, &event);
}

static void defer_present(struct tp_headless_output *output,
	uint32_t commit_seq) {
	output->pending_present_seq = commit_seq;
	output->present_pending = true;
	if (output->present_idle)
		return;
	output->present_idle = wl_event_loop_add_idle(output->backend->event_loop,
		on_present_idle, output);
}

static int signal_frame(void *data) {
	struct tp_headless_output *output = data;
	wlr_output_send_frame(&output->wlr);
	return 0;
}

static bool output_test(struct wlr_output *wlr_output,
	const struct wlr_output_state *state) {
	(void)wlr_output;
	uint32_t unsupported = state->committed & ~TP_HEADLESS_SUPPORTED_STATE;
	if (unsupported != 0)
		return false;

	if (state->committed & WLR_OUTPUT_STATE_MODE) {
		if (state->mode_type != WLR_OUTPUT_STATE_MODE_CUSTOM)
			return false;
	}

	if (state->committed & WLR_OUTPUT_STATE_LAYERS) {
		for (size_t i = 0; i < state->layers_len; i++)
			state->layers[i].accepted = true;
	}

	return true;
}

static bool output_commit(struct wlr_output *wlr_output,
	const struct wlr_output_state *state) {
	struct tp_headless_output *output = output_from_wlr(wlr_output);
	if (!output || !output_test(wlr_output, state))
		return false;

	if (state->committed & WLR_OUTPUT_STATE_MODE)
		output_update_refresh(output, state->custom_mode.refresh);

	if (output_pending_enabled(wlr_output, state)) {
		defer_present(output, wlr_output->commit_seq + 1);
		wl_event_source_timer_update(output->frame_timer, output->frame_delay);
	} else {
		clear_present_idle(output);
		if (output->frame_timer)
			wl_event_source_timer_update(output->frame_timer, 0);
	}

	return true;
}

static bool output_set_cursor(struct wlr_output *wlr_output,
	struct wlr_buffer *buffer, int hotspot_x, int hotspot_y) {
	(void)wlr_output;
	(void)buffer;
	(void)hotspot_x;
	(void)hotspot_y;
	return true;
}

static bool output_move_cursor(struct wlr_output *wlr_output, int x, int y) {
	(void)wlr_output;
	(void)x;
	(void)y;
	return true;
}

static void output_destroy(struct wlr_output *wlr_output) {
	struct tp_headless_output *output = output_from_wlr(wlr_output);
	if (!output)
		return;

	clear_present_idle(output);
	wlr_output_finish(wlr_output);
	wl_list_remove(&output->link);
	if (output->frame_timer) {
		wl_event_source_remove(output->frame_timer);
		output->frame_timer = NULL;
	}
	free(output);
}

static const struct wlr_output_impl tp_headless_output_impl = {
	.destroy = output_destroy,
	.test = output_test,
	.commit = output_commit,
	.set_cursor = output_set_cursor,
	.move_cursor = output_move_cursor,
};

static struct wlr_output *add_output(struct tp_headless_backend *backend,
	unsigned int width, unsigned int height) {
	struct tp_headless_output *output = calloc(1, sizeof(*output));
	if (!output) {
		tam_log_error("tam headless: failed to allocate output");
		return NULL;
	}
	output->backend = backend;

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_custom_mode(&state, (int32_t)width, (int32_t)height, 0);

	wlr_output_init(&output->wlr, &backend->wlr, &tp_headless_output_impl,
		backend->event_loop, &state);
	wlr_output_state_finish(&state);

	output_update_refresh(output, 0);

	size_t output_num = ++tp_headless_last_output_num;
	char name[64];
	snprintf(name, sizeof(name), "HEADLESS-%zu", output_num);
	wlr_output_set_name(&output->wlr, name);

	char description[128];
	snprintf(description, sizeof(description), "Headless output %zu",
		output_num);
	wlr_output_set_description(&output->wlr, description);

	output->frame_timer = wl_event_loop_add_timer(backend->event_loop,
		signal_frame, output);
	if (!output->frame_timer) {
		tam_log_error("tam headless: cannot add frame timer");
		wlr_output_finish(&output->wlr);
		free(output);
		return NULL;
	}

	wl_list_insert(&backend->outputs, &output->link);

	if (backend->started)
		wl_signal_emit_mutable(&backend->wlr.events.new_output, &output->wlr);

	return &output->wlr;
}

struct wlr_output *tp_headless_add_output(struct wlr_backend *backend,
	unsigned int width, unsigned int height) {
	if (!backend)
		return NULL;

	struct tp_headless_backend *tam = backend_from_wlr(backend);
	if (!tam) {
		tam_log_error("tp_headless_add_output: backend is not headless");
		return NULL;
	}
	return add_output(tam, width, height);
}

static bool backend_start(struct wlr_backend *wlr) {
	struct tp_headless_backend *backend = backend_from_wlr(wlr);
	if (!backend)
		return false;
	if (backend->started)
		return true;

	tam_log_info("Starting headless backend");
	backend->started = true;

	struct tp_headless_output *output, *tmp;
	wl_list_for_each_safe(output, tmp, &backend->outputs, link) {
		wl_signal_emit_mutable(&backend->wlr.events.new_output, &output->wlr);
	}

	return true;
}

static void backend_destroy(struct wlr_backend *wlr) {
	struct tp_headless_backend *backend = backend_from_wlr(wlr);
	if (!backend || backend->destroying)
		return;
	backend->destroying = true;

	struct tp_headless_output *output, *tmp;
	wl_list_for_each_safe(output, tmp, &backend->outputs, link) {
		wlr_output_destroy(&output->wlr);
	}

	if (backend->event_loop_destroy.link.prev) {
		wl_list_remove(&backend->event_loop_destroy.link);
		backend->event_loop_destroy.link.prev = NULL;
	}

	wlr_backend_finish(wlr);
	free(backend);
}

static const struct wlr_backend_impl tp_headless_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_headless_backend *backend =
		wl_container_of(listener, backend, event_loop_destroy);
	backend_destroy(&backend->wlr);
}

struct wlr_backend *tp_headless_backend_create(struct wl_event_loop *loop) {
	if (!loop)
		return NULL;

	struct tp_headless_backend *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		tam_log_error("tam headless: failed to allocate backend");
		return NULL;
	}

	wlr_backend_init(&backend->wlr, &tp_headless_backend_impl);
	backend->wlr.buffer_caps = WLR_BUFFER_CAP_DATA_PTR |
		WLR_BUFFER_CAP_DMABUF | WLR_BUFFER_CAP_SHM;
	backend->wlr.features.timeline = true;
	backend->event_loop = loop;
	wl_list_init(&backend->outputs);

	backend->event_loop_destroy.notify = handle_event_loop_destroy;
	wl_event_loop_add_destroy_listener(loop, &backend->event_loop_destroy);

	size_t outputs = parse_headless_outputs_env();
	backend->initial_outputs = outputs;
	for (size_t i = 0; i < outputs; ++i) {
		if (!add_output(backend, TP_HEADLESS_DEFAULT_WIDTH,
				TP_HEADLESS_DEFAULT_HEIGHT)) {
			backend_destroy(&backend->wlr);
			return NULL;
		}
	}

	tam_log_info("headless: tam (%zu outputs)", outputs);
	return &backend->wlr;
}
