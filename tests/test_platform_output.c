/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/platform/output.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static unsigned releases, destroys, tests, commits, observed;
static bool allow;

static bool check(struct tp_hw_output *output, const struct tp_hw_output_state *state) {
	assert(!(state->committed & TP_HW_OUTPUT_STATE_ADAPTIVE_SYNC_ENABLED));
	tests++;
	return allow;
}

static bool submit(struct tp_hw_output *output, const struct tp_hw_output_state *state) {
	commits++;
	return allow;
}

static void released(struct tp_listener *l, void *data) {
	releases++;
	tp_list_remove(&l->link);
}

static void destroy(struct tp_hw_buffer *b) {
	tp_hw_buffer_finish(b);
	destroys++;
}

static void observe(struct tp_listener *l, void *data) {
	const struct tp_hw_output_event_commit *e = data;
	assert(e->output->width == 640 && e->output->commit_seq == 1);
	assert(e->state->buffer && e->state->buffer->locks == 1);
	observed++;
	tp_list_remove(&l->link);
}

int main(void) {
	struct tp_hw_backend backend = {0};
	tp_hw_backend_init(&backend, &(const struct tp_hw_backend_impl){0});
	struct tp_hw_output output;
	tp_hw_output_init(&output, &backend, &(const struct tp_hw_output_impl){
		.test = check, .commit = submit,
	}, NULL);
	struct tp_listener listener = {.notify = observe};
	tp_signal_add(&output.events.commit, &listener);
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, true);
	assert(!tp_hw_output_test_state(&output, &state));
	tp_hw_output_state_set_custom_mode(&state, 640, 480, 60000);
	tp_hw_output_state_set_scale(&state, NAN);
	assert(!tp_hw_output_test_state(&output, &state));
	tp_hw_output_state_set_scale(&state, 1.25f);
	tp_hw_output_state_set_transform(&state, WL_OUTPUT_TRANSFORM_90);
	tp_hw_output_state_set_adaptive_sync_enabled(&state, false);
	assert(!tests);

	struct tp_hw_buffer buffer;
	tp_hw_buffer_init(&buffer, &(const struct tp_hw_buffer_impl){.destroy = destroy}, 640, 480);
	struct tp_listener release = {.notify = released};
	tp_signal_add(&buffer.events.release, &release);
	tp_hw_output_state_set_buffer(&state, &buffer);
	tp_hw_output_state_set_buffer(&state, &buffer);
	tp_hw_buffer_drop(&buffer);
	assert(buffer.locks == 1 && !releases);
	assert(!tp_hw_output_test_state(&output, &state));
	assert(!tp_hw_output_commit_state(&output, &state));
	assert(!output.enabled && !output.commit_seq && !observed);
	allow = true;
	assert(tp_hw_output_test_state(&output, &state));
	assert(!output.enabled && !observed);
	assert(tp_hw_output_commit_state(&output, &state));
	assert(tests == 2 && commits == 2 && observed == 1);
	assert(output.enabled && output.frame_pending && !destroys);
	int w, h;
	tp_hw_output_effective_resolution(&output, &w, &h);
	assert(w == 384 && h == 512);
	tp_hw_output_send_frame(&output);
	assert(!output.frame_pending);
	tp_hw_output_state_finish(&state);
	assert(releases == 1 && destroys == 1 && !state.buffer);
	tp_hw_output_finish(&output);
	tp_hw_backend_finish(&backend);
	puts("native output transactions and last lock passed");
}
