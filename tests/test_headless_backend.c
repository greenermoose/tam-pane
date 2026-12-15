/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for src/backend/headless.c (P6 0.7.24). */
#include "check.h"
#include "tam-pane/headless.h"
#include <stdlib.h>
#include <string.h>

struct output_watch {
	struct tp_listener frame;
	struct tp_listener present;
	int frames;
	int presents;
};

static void on_output_frame(struct tp_listener *l, void *data) {
	(void)data;
	struct output_watch *w = tp_container_of(l, w, frame);
	w->frames++;
}

static void on_output_present(struct tp_listener *l, void *data) {
	(void)data;
	struct output_watch *w = tp_container_of(l, w, present);
	w->presents++;
}

struct backend_watch {
	struct tp_listener new_output;
	int count;
	struct tp_hw_output *last;
};

static void on_new_output(struct tp_listener *l, void *data) {
	struct backend_watch *w = tp_container_of(l, w, new_output);
	w->count++;
	w->last = data;
}

static void test_env_matrix(void) {
	bool use_tam = false;

	unsetenv("TAM_PANE_HEADLESS");
	CHECK(tp_headless_env_valid(&use_tam) && use_tam);
	CHECK(tp_headless_env_use_tam());

	setenv("TAM_PANE_HEADLESS", "", 1);
	use_tam = false;
	CHECK(tp_headless_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_HEADLESS", "wlr", 1);
	CHECK(!tp_headless_env_valid(&use_tam));
	CHECK(!tp_headless_env_use_tam());

	setenv("TAM_PANE_HEADLESS", "WLR", 1);
	CHECK(!tp_headless_env_valid(&use_tam));
	CHECK(!tp_headless_env_use_tam());

	setenv("TAM_PANE_HEADLESS", "tam", 1);
	use_tam = false;
	CHECK(tp_headless_env_valid(&use_tam) && use_tam);
	CHECK(tp_headless_env_use_tam());

	setenv("TAM_PANE_HEADLESS", "bogus", 1);
	CHECK(!tp_headless_env_valid(&use_tam));
	CHECK(!tp_headless_env_use_tam());

	unsetenv("TAM_PANE_HEADLESS");
}

static void test_lifecycle(void) {
	unsetenv("TAM_PANE_HEADLESS");
	setenv("WLR_HEADLESS_OUTPUTS", "1", 1);

	tam_loop_t *dispatch = tam_loop_new();
	CHECK(dispatch != NULL);

	struct tp_hw_backend *backend = tp_headless_backend_create(dispatch, NULL);
	CHECK(backend != NULL);
	CHECK(tp_backend_is_tam_headless(backend));

	struct backend_watch bw = {0};
	bw.new_output.notify = on_new_output;
	tp_signal_add(&backend->events.new_output, &bw.new_output);

	CHECK(tp_hw_backend_start(backend));
	CHECK(bw.count == 1);
	CHECK(bw.last != NULL);
	CHECK(strcmp(bw.last->name, "HEADLESS-1") == 0);
	CHECK(bw.last->width == 1280);
	CHECK(bw.last->height == 720);

	struct tp_hw_output *first = bw.last;
	struct output_watch ow = {0};
	ow.frame.notify = on_output_frame;
	ow.present.notify = on_output_present;
	tp_signal_add(&first->events.frame, &ow.frame);
	tp_signal_add(&first->events.present, &ow.present);

	/* Enable commit schedules deferred present + frame timer. */
	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, true);
	CHECK(tp_hw_output_commit_state(first, &state));
	tp_hw_output_state_finish(&state);

	CHECK(tam_loop_iterate(dispatch, 0) >= 0); /* idle present */
	CHECK(ow.presents >= 1);

	/* Wait for the ~16 ms frame timer. */
	CHECK(tam_loop_iterate(dispatch, 30) >= 0);
	CHECK(ow.frames >= 1);

	/* Disable does not schedule another frame/present on this path. */
	int presents_before = ow.presents;
	int frames_before = ow.frames;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, false);
	CHECK(tp_hw_output_commit_state(first, &state));
	tp_hw_output_state_finish(&state);
	CHECK(tam_loop_iterate(dispatch, 0) >= 0);
	CHECK(tam_loop_iterate(dispatch, 30) >= 0);
	CHECK(ow.presents == presents_before);
	CHECK(ow.frames == frames_before);

	/* Add / destroy naming never reuses indices. */
	bw.count = 0;
	struct tp_hw_output *second = tp_headless_add_output(backend, 800, 600);
	CHECK(second != NULL);
	CHECK(bw.count == 1);
	CHECK(strcmp(second->name, "HEADLESS-2") == 0);
	CHECK(second->width == 800);
	CHECK(second->height == 600);

	tp_hw_output_destroy(second);
	bw.count = 0;
	struct tp_hw_output *third = tp_headless_add_output(backend, 640, 480);
	CHECK(third != NULL);
	CHECK(strcmp(third->name, "HEADLESS-3") == 0);

	/* Custom mode with refresh 0 keeps 60 Hz frame delay behaviour. */
	ow.frames = 0;
	ow.presents = 0;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_enabled(&state, true);
	tp_hw_output_state_set_custom_mode(&state, 1024, 768, 0);
	CHECK(tp_hw_output_commit_state(first, &state));
	tp_hw_output_state_finish(&state);
	CHECK(first->width == 1024);
	CHECK(first->height == 768);
	CHECK(tam_loop_iterate(dispatch, 0) >= 0);
	CHECK(ow.presents >= 1);
	CHECK(tam_loop_iterate(dispatch, 30) >= 0);
	CHECK(ow.frames >= 1);

	tp_list_remove(&ow.frame.link);
	tp_list_remove(&ow.present.link);
	tp_list_remove(&bw.new_output.link);
	tp_hw_backend_destroy(backend);
	tam_loop_free(dispatch);
	unsetenv("WLR_HEADLESS_OUTPUTS");
}

int main(void) {
	test_env_matrix();
	test_lifecycle();
	CHECK_DONE("test_headless_backend");
}
