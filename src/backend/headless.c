/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own headless test backend (P6 0.7.26): TAM_PANE_HEADLESS=tam only. */
#include "tam-pane/headless.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layer.h>
#else
#include "tam-pane/platform/native.h"
#endif

#define TP_HEADLESS_DEFAULT_REFRESH (60 * 1000) /* 60 Hz, mHz */
#define TP_HEADLESS_DEFAULT_WIDTH 1280
#define TP_HEADLESS_DEFAULT_HEIGHT 720

static const uint32_t TP_HEADLESS_SUPPORTED_STATE =
	TP_HW_OUTPUT_STATE_BACKEND_OPTIONAL |
	TP_HW_OUTPUT_STATE_BUFFER |
	TP_HW_OUTPUT_STATE_ENABLED |
	TP_HW_OUTPUT_STATE_MODE;

struct tp_headless_backend {
	struct tp_hw_backend wlr;
	struct tp_hw_event_loop *event_loop; /* wlroots output ABI */
	tam_loop_t *loop;
	struct tp_list outputs;
	struct tp_listener event_loop_destroy;
	bool started;
	bool destroying;
	size_t initial_outputs;
};

struct tp_headless_output {
	struct tp_hw_output wlr;
	struct tp_headless_backend *backend;
	struct tp_list link;
	int frame_timer;
	uint32_t pending_present_seq;
	bool present_pending;
	int frame_delay; /* ms */
};

static const struct tp_hw_backend_impl tp_headless_backend_impl;
static const struct tp_hw_output_impl tp_headless_output_impl;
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

static struct tp_headless_backend *backend_from_wlr(struct tp_hw_backend *wlr) {
	if (!wlr || wlr->impl != &tp_headless_backend_impl)
		return NULL;
	struct tp_headless_backend *b = tp_container_of(wlr, b, wlr);
	return b;
}

bool tp_backend_is_tam_headless(const struct tp_hw_backend *backend) {
	return backend && backend->impl == &tp_headless_backend_impl;
}

static struct tp_headless_output *output_from_wlr(struct tp_hw_output *wlr) {
	if (!wlr || wlr->impl != &tp_headless_output_impl)
		return NULL;
	struct tp_headless_output *o = tp_container_of(wlr, o, wlr);
	return o;
}

static bool output_pending_enabled(struct tp_hw_output *output,
	const struct tp_hw_output_state *state) {
	if (state->committed & TP_HW_OUTPUT_STATE_ENABLED)
		return state->enabled;
	return output->enabled;
}

static int frame_delay_ms(int32_t refresh) {
	if (refresh <= 0)
		refresh = TP_HEADLESS_DEFAULT_REFRESH;
	int delay = 1000000 / refresh;
	return delay > 0 ? delay : 1;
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

static void on_present_idle(void *data);

static void clear_present_idle(struct tp_headless_output *output) {
	tam_loop_defer_cancel(output->backend->loop, on_present_idle, output);
	output->present_pending = false;
}

static void on_present_idle(void *data) {
	struct tp_headless_output *output = data;
	if (!output->present_pending)
		return;
	output->present_pending = false;
	struct tp_hw_output_event_present event = {
		.commit_seq = output->pending_present_seq,
		.presented = true,
	};
	tp_hw_output_send_present(&output->wlr, &event);
}

static bool signal_frame(void *data) {
	struct tp_headless_output *output = data;
	output->frame_timer = 0;
	tp_hw_output_send_frame(&output->wlr);
	return false;
}

static bool output_test(struct tp_hw_output *tp_hw_output,
	const struct tp_hw_output_state *state) {
	(void)tp_hw_output;
	uint32_t unsupported = state->committed & ~TP_HEADLESS_SUPPORTED_STATE;
	if (unsupported != 0)
		return false;

	if (state->committed & TP_HW_OUTPUT_STATE_MODE) {
		if (state->mode_type != TP_HW_OUTPUT_STATE_MODE_CUSTOM)
			return false;
	}

	if (state->committed & TP_HW_OUTPUT_STATE_LAYERS) {
		for (size_t i = 0; i < state->layers_len; i++)
			state->layers[i].accepted = true;
	}

	return true;
}

static bool output_commit(struct tp_hw_output *tp_hw_output,
	const struct tp_hw_output_state *state) {
	struct tp_headless_output *output = output_from_wlr(tp_hw_output);
	if (!output || !output_test(tp_hw_output, state))
		return false;

	int delay = output->frame_delay;
	if (state->committed & TP_HW_OUTPUT_STATE_MODE)
		delay = frame_delay_ms(state->custom_mode.refresh);

	tam_loop_t *loop = output->backend->loop;
	int timer = 0;
	if (output_pending_enabled(tp_hw_output, state)) {
		timer = tam_loop_timer(loop, delay, signal_frame, output);
		if (timer < 0)
			return false;
		if (tam_loop_defer(loop, on_present_idle, output) < 0) {
			tam_loop_timer_cancel(loop, timer);
			return false;
		}
		output->pending_present_seq = tp_hw_output->commit_seq + 1;
		output->present_pending = true;
	} else {
		clear_present_idle(output);
	}
	tam_loop_timer_cancel(loop, output->frame_timer);
	output->frame_timer = timer;
	output->frame_delay = delay;

	return true;
}

static bool output_set_cursor(struct tp_hw_output *tp_hw_output,
	struct tp_hw_buffer *buffer, int hotspot_x, int hotspot_y) {
	(void)tp_hw_output;
	(void)buffer;
	(void)hotspot_x;
	(void)hotspot_y;
	return true;
}

static bool output_move_cursor(struct tp_hw_output *tp_hw_output, int x, int y) {
	(void)tp_hw_output;
	(void)x;
	(void)y;
	return true;
}

static void output_destroy(struct tp_hw_output *tp_hw_output) {
	struct tp_headless_output *output = output_from_wlr(tp_hw_output);
	if (!output)
		return;

	clear_present_idle(output);
	tp_hw_output_finish(tp_hw_output);
	tp_list_remove(&output->link);
	tam_loop_timer_cancel(output->backend->loop, output->frame_timer);
	free(output);
}

static const struct tp_hw_output_impl tp_headless_output_impl = {
	.destroy = output_destroy,
	.test = output_test,
	.commit = output_commit,
	.set_cursor = output_set_cursor,
	.move_cursor = output_move_cursor,
};

static struct tp_hw_output *add_output(struct tp_headless_backend *backend,
	unsigned int width, unsigned int height) {
	struct tp_headless_output *output = calloc(1, sizeof(*output));
	if (!output) {
		tam_log_error("tam headless: failed to allocate output");
		return NULL;
	}
	output->backend = backend;

	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_custom_mode(&state, (int32_t)width, (int32_t)height, 0);

#ifndef TP_NATIVE_PRODUCTION
	tp_hw_output_init(&output->wlr, &backend->wlr, &tp_headless_output_impl,
		backend->event_loop, &state);
#else
	tp_hw_output_init(&output->wlr, &backend->wlr, &tp_headless_output_impl, &state);
#endif
	tp_hw_output_state_finish(&state);

	output->frame_delay = frame_delay_ms(0);

	size_t output_num = ++tp_headless_last_output_num;
	char name[64];
	snprintf(name, sizeof(name), "HEADLESS-%zu", output_num);
	tp_hw_output_set_name(&output->wlr, name);

	char description[128];
	snprintf(description, sizeof(description), "Headless output %zu",
		output_num);
	tp_hw_output_set_description(&output->wlr, description);

	tp_list_insert(&backend->outputs, &output->link);

	if (backend->started)
		tp_signal_emit_mutable(&backend->wlr.events.new_output, &output->wlr);

	return &output->wlr;
}

struct tp_hw_output *tp_headless_add_output(struct tp_hw_backend *backend,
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

static bool backend_start(struct tp_hw_backend *wlr) {
	struct tp_headless_backend *backend = backend_from_wlr(wlr);
	if (!backend)
		return false;
	if (backend->started)
		return true;

	tam_log_info("Starting headless backend");
	backend->started = true;

	struct tp_headless_output *output, *tmp;
	tp_list_for_each_safe(output, tmp, &backend->outputs, link) {
		tp_signal_emit_mutable(&backend->wlr.events.new_output, &output->wlr);
	}

	return true;
}

static void backend_destroy(struct tp_hw_backend *wlr) {
	struct tp_headless_backend *backend = backend_from_wlr(wlr);
	if (!backend || backend->destroying)
		return;
	backend->destroying = true;

	struct tp_headless_output *output, *tmp;
	tp_list_for_each_safe(output, tmp, &backend->outputs, link) {
		tp_hw_output_destroy(&output->wlr);
	}

	if (backend->event_loop_destroy.link.prev) {
		tp_list_remove(&backend->event_loop_destroy.link);
		backend->event_loop_destroy.link.prev = NULL;
	}

	tp_hw_backend_finish(wlr);
	free(backend);
}

static const struct tp_hw_backend_impl tp_headless_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_headless_backend *backend =
		tp_container_of(listener, backend, event_loop_destroy);
	backend_destroy(&backend->wlr);
}

struct tp_hw_backend *tp_headless_backend_create(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop) {
#ifndef TP_NATIVE_PRODUCTION
	if (!loop || !output_loop)
#else
	if (!loop)
#endif
		return NULL;

	struct tp_headless_backend *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		tam_log_error("tam headless: failed to allocate backend");
		return NULL;
	}

	tp_hw_backend_init(&backend->wlr, &tp_headless_backend_impl);
	backend->wlr.buffer_caps = TP_HW_BUFFER_CAP_DATA_PTR |
		TP_HW_BUFFER_CAP_DMABUF | TP_HW_BUFFER_CAP_SHM;
#ifndef TP_NATIVE_PRODUCTION
	backend->wlr.features.timeline = true;
#endif
	backend->event_loop = output_loop;
	backend->loop = loop;
	tp_list_init(&backend->outputs);

#ifndef TP_NATIVE_PRODUCTION
	backend->event_loop_destroy.notify = handle_event_loop_destroy;
	wl_event_loop_add_destroy_listener(output_loop, &backend->event_loop_destroy);
#endif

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
