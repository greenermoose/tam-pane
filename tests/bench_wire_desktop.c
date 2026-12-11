/* SPDX-License-Identifier: GPL-3.0-or-later */
#define BENCH_DESKTOP
#include "test_wire_desktop.c"
#include <stdlib.h>
#include <time.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_ext_foreign_toplevel_list_v1.h>
#include <wlr/types/wlr_ext_workspace_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_xdg_shell.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200, BARS = 32 };

struct reference {
	struct wl_display *display;
	struct wlr_foreign_toplevel_handle_v1 *window;
	struct wlr_ext_foreign_toplevel_handle_v1 *ext;
	struct wlr_ext_workspace_handle_v1 *tags[9];
	struct shell_client app;
	struct shell_window top;
	struct wlr_xdg_toplevel *xdg;
	struct wl_listener new_top, title;
};

static void ref_title(struct wl_listener *listener, void *data) {
	struct reference *r = wl_container_of(listener, r, title);
	struct wlr_xdg_toplevel *top = r->xdg;
	wlr_foreign_toplevel_handle_v1_set_title(r->window, top->title);
	wlr_ext_foreign_toplevel_handle_v1_update_state(r->ext,
		&(struct wlr_ext_foreign_toplevel_handle_v1_state){.title = top->title, .app_id = "example"});
}

static void ref_top(struct wl_listener *listener, void *data) {
	struct reference *r = wl_container_of(listener, r, new_top);
	struct wlr_xdg_toplevel *top = data;
	r->xdg = top;
	r->title.notify = ref_title;
	wl_signal_add(&top->events.set_title, &r->title);
}

static int reference_peer(struct reference *r) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(wl_client_create(r->display, fd[0]));
	return fd[1];
}

static void ref_dispatch(struct reference *r) {
	assert(wl_event_loop_dispatch(wl_display_get_event_loop(r->display), 0) == 0);
	wl_display_flush_clients(r->display);
}

static void ref_pump(struct reference *r, struct wl_display *display) {
	assert(wl_display_flush(display) >= 0);
	ref_dispatch(r);
	assert(read_peer(display) >= 0);
}

static void ref_setup(struct reference *r) {
	r->display = wl_display_create();
	assert(r->display);
	assert(wlr_compositor_create(r->display, 6, NULL));
	struct wlr_xdg_shell *shell = wlr_xdg_shell_create(r->display, 7);
	assert(shell);
	r->new_top.notify = ref_top;
	wl_signal_add(&shell->events.new_toplevel, &r->new_top);
	struct wlr_foreign_toplevel_manager_v1 *foreign = wlr_foreign_toplevel_manager_v1_create(r->display);
	struct wlr_ext_foreign_toplevel_list_v1 *ext = wlr_ext_foreign_toplevel_list_v1_create(r->display, 1);
	assert(foreign && ext);
	r->window = wlr_foreign_toplevel_handle_v1_create(foreign);
	r->ext = wlr_ext_foreign_toplevel_handle_v1_create(ext,
		&(struct wlr_ext_foreign_toplevel_handle_v1_state){.title = "one", .app_id = "example"});
	assert(r->window && r->ext);
	wlr_foreign_toplevel_handle_v1_set_app_id(r->window, "example");
	wlr_foreign_toplevel_handle_v1_set_fullscreen(r->window, true);
	wlr_foreign_toplevel_handle_v1_set_activated(r->window, true);
	struct wlr_ext_workspace_manager_v1 *m = wlr_ext_workspace_manager_v1_create(r->display, 1);
	assert(m);
	struct wlr_ext_workspace_group_handle_v1 *g = wlr_ext_workspace_group_handle_v1_create(m, 0);
	assert(g);
	for (unsigned i = 0; i < 9; ++i) {
		char name[16], id[32];
		snprintf(name, sizeof(name), "%u", i + 1);
		snprintf(id, sizeof(id), "left:%s", name);
		r->tags[i] = wlr_ext_workspace_handle_v1_create(m, id, 3);
		assert(r->tags[i]);
		wlr_ext_workspace_handle_v1_set_name(r->tags[i], name);
		wlr_ext_workspace_handle_v1_set_coordinates(r->tags[i], &i, 1);
		wlr_ext_workspace_handle_v1_set_active(r->tags[i], i == 0);
		wlr_ext_workspace_handle_v1_set_group(r->tags[i], g);
	}
	r->app.version = 7;
	r->app.peer.display = wl_display_connect_to_fd(reference_peer(r));
	assert(r->app.peer.display);
	r->app.peer.registry = wl_display_get_registry(r->app.peer.display);
	wl_registry_add_listener(r->app.peer.registry, &app_globals, &r->app);
	ref_pump(r, r->app.peer.display);
	ref_pump(r, r->app.peer.display);
	shell_toplevel_make(&r->app, &r->top);
	xdg_toplevel_set_title(r->top.toplevel, "one");
	ref_pump(r, r->app.peer.display);
}

static uint64_t nanos(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

struct sample { uint64_t cpu, elapsed; };

static void bench(bool native, unsigned count, struct sample *samples) {
	struct fixture f = {0};
	struct reference r = {0};
	struct bar bars[BARS] = {0};
	if (native)
		setup(&f, NULL);
	else
		ref_setup(&r);
	for (unsigned i = 0; i < count; ++i) {
		struct bar *b = &bars[i];
		connect_bar(b, native ? adopt(&f) : reference_peer(&r));
		if (native)
			pump_native(&f, b->display);
		else
			ref_pump(&r, b->display);
		bind_bar(b, 3);
		if (native)
			pump_native(&f, b->display);
		else
			ref_pump(&r, b->display);
		assert(b->windows_count == 1 && b->tag_count == 9 && b->list_count == 1);
	}
	for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
		bool first = i % 2;
		const char *title = first ? "one" : "two";
		uint64_t wall = nanos(CLOCK_MONOTONIC);
		struct wl_display *app = native ? f.app.peer.display : r.app.peer.display;
		xdg_toplevel_set_title(native ? f.top.toplevel : r.top.toplevel, title);
		assert(wl_display_flush(app) >= 0);
		uint64_t cpu = nanos(CLOCK_THREAD_CPUTIME_ID);
		if (native) {
			assert(tp_wire_desktop_window_state(f.window, f.output, first, true));
			assert(tp_wire_desktop_tags(f.output, first ? 1 : 2));
			assert(tam_loop_iterate(f.loop, 0) == 0);
			assert(tam_loop_iterate(f.loop, 0) == 0);
		} else {
			wlr_foreign_toplevel_handle_v1_set_activated(r.window, first);
			wlr_ext_workspace_handle_v1_set_active(r.tags[0], first);
			wlr_ext_workspace_handle_v1_set_active(r.tags[1], !first);
			ref_dispatch(&r);
			ref_dispatch(&r);
		}
		cpu = nanos(CLOCK_THREAD_CPUTIME_ID) - cpu;
		for (unsigned j = 0; j < count; ++j)
			assert(read_peer(bars[j].display) >= 0);
		wall = nanos(CLOCK_MONOTONIC) - wall;
		for (unsigned j = 0; j < count; ++j) {
			const struct bar *b = &bars[j];
			assert(!strcmp(b->windows[0].title, title) && !strcmp(b->list[0].title, title));
			assert(b->windows[0].state == (first ? 12u : 8u));
			for (unsigned k = 0; k < b->tag_count; ++k)
				assert(b->tags[k].state == (b->tags[k].tag == (first ? 1u : 2u)));
		}
		if (i >= WARMUP)
			samples[i - WARMUP] = (struct sample){cpu, wall};
	}
	for (unsigned i = 0; i < count; ++i)
		disconnect_bar(&bars[i]);
	if (native) {
		finish(&f);
	} else {
		wl_list_remove(&r.title.link);
		shell_toplevel_destroy(&r.top);
		xdg_wm_base_destroy(r.app.wm);
		wl_compositor_destroy(r.app.peer.compositor);
		wl_registry_destroy(r.app.peer.registry);
		wl_display_disconnect(r.app.peer.display);
		wl_display_destroy_clients(r.display);
		wl_list_remove(&r.new_top.link);
		wl_display_destroy(r.display);
	}
}

static int compare(const void *lhs, const void *rhs) {
	uint64_t a = *(const uint64_t *)lhs, b = *(const uint64_t *)rhs;
	return (a > b) - (a < b);
}

int main(void) {
	const unsigned counts[] = {1, BARS};
	for (unsigned k = 0; k < sizeof(counts) / sizeof(*counts); ++k) {
		struct sample results[2][ROUNDS * SAMPLES];
		for (unsigned round = 0; round < ROUNDS; ++round)
			for (unsigned i = 0; i < 2; ++i) {
				bool native = (round + i) % 2;
				bench(native, counts[k], &results[native][round * SAMPLES]);
			}
		for (unsigned native = 0; native < 2; ++native) {
			uint64_t cpu[ROUNDS * SAMPLES], elapsed[ROUNDS * SAMPLES];
			for (unsigned i = 0; i < ROUNDS * SAMPLES; ++i) {
				cpu[i] = results[native][i].cpu;
				elapsed[i] = results[native][i].elapsed;
			}
			qsort(cpu, ROUNDS * SAMPLES, sizeof(*cpu), compare);
			qsort(elapsed, ROUNDS * SAMPLES, sizeof(*elapsed), compare);
			printf("%u bar(s), %s: median server CPU %.2f us, p95 client latency %.2f us\n",
				counts[k], native ? "tam-pane" : "wlroots",
				cpu[ROUNDS * SAMPLES / 2] / 1000.,
				elapsed[ROUNDS * SAMPLES * 95 / 100 - 1] / 1000.);
		}
	}
}
