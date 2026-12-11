/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main test_wire_ime_main
#include "test_wire_ime.c"
#undef main

#include <time.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>

enum { ROUNDS = 10, WARMUP = 32, SAMPLES = 200 };
struct reference {
	struct wl_display *display;
	struct wlr_surface *surface;
	struct wlr_text_input_v3 *text;
	struct wlr_input_method_v2 *ime;
	struct wlr_keyboard keyboard;
	struct wl_listener surface_new, text_new, ime_new, text_enable, text_commit, text_destroy, ime_commit, ime_destroy, grab;
};

static void ref_surface(struct wl_listener *l, void *data) {
	struct reference *r = wl_container_of(l, r, surface_new);
	r->surface = data;
}

static void ref_state(struct reference *r) {
	const struct wlr_text_input_v3_state *s = &r->text->current;
	wlr_input_method_v2_send_surrounding_text(r->ime, s->surrounding.text,
		s->surrounding.cursor, s->surrounding.anchor);
	wlr_input_method_v2_send_text_change_cause(r->ime, s->text_change_cause);
	wlr_input_method_v2_send_content_type(r->ime, s->content_type.hint, s->content_type.purpose);
	wlr_input_method_v2_send_done(r->ime);
}

static void ref_enable(struct wl_listener *l, void *unused) {
	struct reference *r = wl_container_of(l, r, text_enable);
	wlr_input_method_v2_send_activate(r->ime);
	ref_state(r);
	wlr_text_input_v3_send_done(r->text);
}

static void ref_commit(struct wl_listener *l, void *unused) {
	struct reference *r = wl_container_of(l, r, text_commit);
	ref_state(r);
}

static void ref_text_destroy(struct wl_listener *l, void *unused) {
	struct reference *r = wl_container_of(l, r, text_destroy);
	wl_list_remove(&r->text_enable.link);
	wl_list_remove(&r->text_commit.link);
	wl_list_remove(&r->text_destroy.link);
}

static void ref_text(struct wl_listener *l, void *data) {
	struct reference *r = wl_container_of(l, r, text_new);
	r->text = data;
	r->text_enable.notify = ref_enable;
	r->text_commit.notify = ref_commit;
	wl_signal_add(&r->text->events.enable, &r->text_enable);
	wl_signal_add(&r->text->events.commit, &r->text_commit);
	r->text_destroy.notify = ref_text_destroy;
	wl_signal_add(&r->text->events.destroy, &r->text_destroy);
}

static void ref_edit(struct wl_listener *l, void *unused) {
	struct reference *r = wl_container_of(l, r, ime_commit);
	const struct wlr_input_method_v2_state *s = &r->ime->current;
	wlr_text_input_v3_send_delete_surrounding_text(r->text,
		s->delete.before_length, s->delete.after_length);
	wlr_text_input_v3_send_commit_string(r->text, s->commit_text);
	wlr_text_input_v3_send_preedit_string(r->text, s->preedit.text,
		s->preedit.cursor_begin, s->preedit.cursor_end);
	wlr_text_input_v3_send_done(r->text);
}

static void ref_grab(struct wl_listener *l, void *data) {
	struct reference *r = wl_container_of(l, r, grab);
	wlr_input_method_keyboard_grab_v2_set_keyboard(data, &r->keyboard);
}

static void ref_ime_destroy(struct wl_listener *l, void *unused) {
	struct reference *r = wl_container_of(l, r, ime_destroy);
	wl_list_remove(&r->ime_commit.link);
	wl_list_remove(&r->grab.link);
	wl_list_remove(&r->ime_destroy.link);
}

static void ref_ime(struct wl_listener *l, void *data) {
	struct reference *r = wl_container_of(l, r, ime_new);
	r->ime = data;
	r->ime_commit.notify = ref_edit;
	r->grab.notify = ref_grab;
	wl_signal_add(&r->ime->events.commit, &r->ime_commit);
	wl_signal_add(&r->ime->events.grab_keyboard, &r->grab);
	r->ime_destroy.notify = ref_ime_destroy;
	wl_signal_add(&r->ime->events.destroy, &r->ime_destroy);
}

static void reference_setup(struct reference *r) {
	r->display = wl_display_create();
	struct wlr_compositor *c = wlr_compositor_create(r->display, 6, NULL);
	struct wlr_seat *s = wlr_seat_create(r->display, "seat0");
	struct wlr_text_input_manager_v3 *tm = wlr_text_input_manager_v3_create(r->display);
	struct wlr_input_method_manager_v2 *im = wlr_input_method_manager_v2_create(r->display);
	assert(c && s && tm && im);
	wlr_seat_set_capabilities(s, WL_SEAT_CAPABILITY_KEYBOARD);
	r->surface_new.notify = ref_surface;
	r->text_new.notify = ref_text;
	r->ime_new.notify = ref_ime;
	wl_signal_add(&c->events.new_surface, &r->surface_new);
	wl_signal_add(&tm->events.new_text_input, &r->text_new);
	wl_signal_add(&im->events.new_input_method, &r->ime_new);
	static const struct wlr_keyboard_impl keyboard_impl = {.name = "benchmark"};
	wlr_keyboard_init(&r->keyboard, &keyboard_impl, "benchmark");
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *map = xkb_keymap_new_from_names(ctx,
		&(struct xkb_rule_names){.layout = "us"}, XKB_KEYMAP_COMPILE_NO_FLAGS);
	assert(map && wlr_keyboard_set_keymap(&r->keyboard, map));
	xkb_keymap_unref(map);
	xkb_context_unref(ctx);
	wlr_keyboard_set_repeat_info(&r->keyboard, 25, 600);
}

static void dispatch(struct fixture *f, struct reference *r, bool cross_client) {
	if (r->display) {
		assert(wl_event_loop_dispatch(wl_display_get_event_loop(r->display), 0) == 0);
		wl_display_flush_clients(r->display);
	} else {
		assert(tam_loop_iterate(f->loop, 0) == 0);
		if (cross_client)
			assert(tam_loop_iterate(f->loop, 0) == 0);
	}
}

static void exchange(struct fixture *f, struct reference *r, struct peer *p) {
	assert(wl_display_flush(p->wire.display) >= 0);
	dispatch(f, r, true);
	assert(read_peer(p->wire.display) >= 0);
}

static void bench_connect(struct fixture *f, struct reference *r, struct peer *p) {
	if (!r->display) {
		connect_peer(f, p, 0);
		return;
	}
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(wl_client_create(r->display, fd[0]));
	p->wire.version = 7;
	p->wire.display = wl_display_connect_to_fd(fd[1]);
	p->wire.registry = wl_display_get_registry(p->wire.display);
	wl_registry_add_listener(p->wire.registry, &globals, p);
	exchange(f, r, p);
	exchange(f, r, p);
	assert(p->text_manager && p->method_manager && p->wire.seat && p->wire.compositor);
}

static uint64_t now(clockid_t clock) {
	struct timespec ts;
	assert(clock_gettime(clock, &ts) == 0);
	return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + ts.tv_nsec;
}

struct timing { uint64_t cpu, latency; };

static void run(bool native, struct timing compose[SAMPLES], struct timing grabs[SAMPLES]) {
	struct fixture f = {0};
	struct reference r = {0};
	struct peer app = {0}, ime = {0};
	if (native)
		setup(&f);
	else
		reference_setup(&r);
	bench_connect(&f, &r, &app);
	bench_connect(&f, &r, &ime);
	app.surface = wl_compositor_create_surface(app.wire.compositor);
	struct zwp_text_input_v3 *t = zwp_text_input_manager_v3_get_text_input(app.text_manager, app.wire.seat);
	zwp_text_input_v3_add_listener(t, &text_events, &app);
	struct zwp_input_method_v2 *im = method(&ime);
	struct zwp_input_method_keyboard_grab_v2 *g = zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(g, &grab_events, &ime);
	exchange(&f, &r, &app);
	exchange(&f, &r, &ime);
	if (native)
		tp_wire_seat_keyboard_focus(f.seat, f.last);
	else
		wlr_text_input_v3_send_enter(r.text, r.surface);
	exchange(&f, &r, &app);
	enable_text(t);
	exchange(&f, &r, &app);
	exchange(&f, &r, &ime);
	assert(ime.methods_done == 1 && ime.keymaps && ime.repeats);

	for (unsigned i = 0; i < WARMUP + SAMPLES; ++i) {
		zwp_text_input_v3_set_surrounding_text(t, "é漢", 2, 5);
		zwp_text_input_v3_commit(t);
		uint64_t start = now(CLOCK_MONOTONIC);
		assert(wl_display_flush(app.wire.display) >= 0);
		uint64_t cpu = now(CLOCK_THREAD_CPUTIME_ID);
		dispatch(&f, &r, true);
		cpu = now(CLOCK_THREAD_CPUTIME_ID) - cpu;
		assert(read_peer(ime.wire.display) >= 0 && ime.methods_done == i + 2);
		edit_text(im, ime.methods_done);
		assert(wl_display_flush(ime.wire.display) >= 0);
		uint64_t stage = now(CLOCK_THREAD_CPUTIME_ID);
		dispatch(&f, &r, true);
		cpu += now(CLOCK_THREAD_CPUTIME_ID) - stage;
		assert(read_peer(app.wire.display) >= 0 && app.edits == i + 1);
		assert(app.serial == i + 2 && !strcmp(app.text, "漢字"));
		if (i >= WARMUP)
			compose[i - WARMUP] = (struct timing){cpu, now(CLOCK_MONOTONIC) - start};

		start = now(CLOCK_MONOTONIC);
		cpu = now(CLOCK_THREAD_CPUTIME_ID);
		for (unsigned state = 1; state <= 2; ++state) {
			if (native)
				tp_wire_seat_key(f.seat, i, KEY_A, state == 1);
			else
				wlr_input_method_keyboard_grab_v2_send_key(r.ime->keyboard_grab,
					i, KEY_A, state == 1);
		}
		dispatch(&f, &r, false);
		cpu = now(CLOCK_THREAD_CPUTIME_ID) - cpu;
		assert(read_peer(ime.wire.display) >= 0 && ime.keys == 2 * (i + 1));
		if (i >= WARMUP)
			grabs[i - WARMUP] = (struct timing){cpu, now(CLOCK_MONOTONIC) - start};
	}
	zwp_input_method_keyboard_grab_v2_release(g);
	zwp_input_method_v2_destroy(im);
	zwp_text_input_v3_destroy(t);
	exchange(&f, &r, &ime);
	exchange(&f, &r, &app);
	disconnect_peer(&ime);
	disconnect_peer(&app);
	if (native) {
		tp_wire_display_destroy(f.display);
		tam_loop_free(f.loop);
	} else {
		wl_list_remove(&r.surface_new.link);
		wl_list_remove(&r.text_new.link);
		wl_list_remove(&r.ime_new.link);
		wl_display_destroy_clients(r.display);
		wl_display_destroy(r.display);
		wlr_keyboard_finish(&r.keyboard);
	}
}

static int compare(const void *a, const void *b) {
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
	return (x > y) - (x < y);
}

int main(void) {
	struct timing results[2][2][ROUNDS * SAMPLES];
	for (unsigned round = 0; round < ROUNDS; ++round) {
		for (unsigned i = 0; i < 2; ++i) {
			bool native = (round + i) % 2 == 0;
			run(native, results[native][0] + round * SAMPLES,
				results[native][1] + round * SAMPLES);
		}
	}
	for (unsigned native = 0; native < 2; ++native) {
		for (unsigned work = 0; work < 2; ++work) {
			uint64_t cpu[ROUNDS * SAMPLES], latency[ROUNDS * SAMPLES];
			size_t n = ROUNDS * SAMPLES;
			for (size_t i = 0; i < n; ++i) {
				cpu[i] = results[native][work][i].cpu;
				latency[i] = results[native][work][i].latency;
			}
			qsort(cpu, n, sizeof(*cpu), compare);
			qsort(latency, n, sizeof(*latency), compare);
			printf("%s %-11s n=%zu CPU median %.2f us, latency p95 %.2f us\n",
				native ? "native " : "wlroots", work ? "key pair" : "composition",
				n, cpu[n / 2] / 1000.0, latency[n * 95 / 100 - 1] / 1000.0);
		}
	}
}
