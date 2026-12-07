/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/session.c (tp_session adapter). */
#include "tam-pane/session.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct fake_session_ctx {
	int next_fd;
	int open_count;
	int close_count;
	int last_closed_fd;
	char last_path[64];
	int gpu_fd;
	int gpu_result;
	unsigned int last_vt;
	int vt_calls;
	int destroy_calls;
};

static int fake_open(void *ctx, const char *path) {
	struct fake_session_ctx *f = ctx;
	f->open_count++;
	snprintf(f->last_path, sizeof(f->last_path), "%s", path ? path : "");
	return f->next_fd++;
}

static void fake_close(void *ctx, int fd) {
	struct fake_session_ctx *f = ctx;
	f->close_count++;
	f->last_closed_fd = fd;
}

static int fake_find_gpu(void *ctx, int *out_fd) {
	struct fake_session_ctx *f = ctx;
	if (f->gpu_result > 0)
		*out_fd = f->gpu_fd;
	return f->gpu_result;
}

static bool fake_change_vt(void *ctx, unsigned int vt) {
	struct fake_session_ctx *f = ctx;
	f->vt_calls++;
	f->last_vt = vt;
	return true;
}

static void fake_destroy(void *ctx) {
	struct fake_session_ctx *f = ctx;
	f->destroy_calls++;
}

struct listener_state {
	struct wl_listener active;
	struct wl_listener destroy;
	struct tp_session *sess;
	int active_events;
	bool last_active;
	int destroy_events;
};

static void on_active(struct wl_listener *l, void *data) {
	(void)data;
	struct listener_state *st = wl_container_of(l, st, active);
	st->active_events++;
	st->last_active = st->sess->active;
}

static void on_destroy(struct wl_listener *l, void *data) {
	(void)data;
	struct listener_state *st = wl_container_of(l, st, destroy);
	st->destroy_events++;
	wl_list_remove(&st->active.link);
	wl_list_remove(&st->destroy.link);
	st->active.notify = NULL;
	st->destroy.notify = NULL;
}

static void test_env_validation(void) {
	bool use_tam = true;
	unsetenv("TAM_PANE_SESSION");
	assert(tp_session_env_valid(&use_tam) && !use_tam);

	setenv("TAM_PANE_SESSION", "wlr", 1);
	use_tam = true;
	assert(tp_session_env_valid(&use_tam) && !use_tam);

	setenv("TAM_PANE_SESSION", "tam", 1);
	use_tam = false;
	assert(tp_session_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_SESSION", "bogus", 1);
	assert(!tp_session_env_valid(&use_tam));

	unsetenv("TAM_PANE_SESSION");
}

static void test_ops_adapter(void) {
	struct fake_session_ctx f = {
		.next_fd = 40,
		.gpu_fd = 33,
		.gpu_result = 1,
	};
	struct tp_session_ops ops = {
		.open_file = fake_open,
		.close_file = fake_close,
		.find_gpu = fake_find_gpu,
		.change_vt = fake_change_vt,
		.destroy = fake_destroy,
	};

	struct tp_session *s = tp_session_create_with_ops(NULL, true, &ops, &f);
	assert(s != NULL);
	assert(tp_session_is_active(s));
	assert(!tp_session_is_tam(s));

	struct listener_state st = { .sess = s };
	st.active.notify = on_active;
	st.destroy.notify = on_destroy;
	wl_signal_add(&s->events.active, &st.active);
	wl_signal_add(&s->events.destroy, &st.destroy);

	/* Active/inactive transitions (duplicate transitions are ignored). */
	tp_session_test_set_active(s, true);
	assert(st.active_events == 0);
	tp_session_test_set_active(s, false);
	assert(st.active_events == 1 && !st.last_active && !tp_session_is_active(s));
	tp_session_test_set_active(s, false);
	assert(st.active_events == 1);
	tp_session_test_set_active(s, true);
	assert(st.active_events == 2 && st.last_active && tp_session_is_active(s));

	/* Open/close file and GPU discovery. */
	int fd = tp_session_open_file(s, "/dev/input/event3");
	assert(fd == 40 && f.open_count == 1);
	assert(strcmp(f.last_path, "/dev/input/event3") == 0);
	tp_session_close_file(s, fd);
	assert(f.close_count == 1 && f.last_closed_fd == 40);

	int gpu_fd = -1;
	assert(tp_session_find_gpu(s, &gpu_fd) == 1 && gpu_fd == 33);

	/* VT switch. */
	assert(tp_session_change_vt(s, 3));
	assert(f.vt_calls == 1 && f.last_vt == 3);
	assert(!tp_session_change_vt(s, 0));

	/* Destroy emits destroy once and invokes ops.destroy. */
	tp_session_destroy(s);
	assert(st.destroy_events == 1);
	assert(f.destroy_calls == 1);
}

int main(void) {
	test_env_validation();
	test_ops_adapter();
	printf("test_session_adapter: ok\n");
	return 0;
}
