/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h"
#include "wire_seat_client.h"
#include <errno.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

struct client {
	struct wire_peer peer;
	struct ext_session_lock_manager_v1 *manager;
	struct ext_idle_notifier_v1 *idle;
	struct zwp_idle_inhibit_manager_v1 *inhibit;
	struct zwp_keyboard_shortcuts_inhibit_manager_v1 *shortcuts;
	struct wl_output *outputs[4];
	struct wl_shm *shm;
	unsigned noutputs, locked, refused, active, inactive;
	uint32_t locker_name, idle_name;
};

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *latest, *shown;
	unsigned locks, unlocks;
	bool inhibited;
};

static void announce(void *data, struct wl_registry *r, uint32_t name,
	const char *iface, uint32_t version) {
	struct client *c = data;
	if (!strcmp(iface, "wl_compositor") && version < 6)
		c->peer.compositor = wl_registry_bind(r, name, &wl_compositor_interface, version);
	else
		seat_global(&c->peer, r, name, iface, version);
	if (!strcmp(iface, ext_session_lock_manager_v1_interface.name)) {
		c->locker_name = name;
		c->manager = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	} else if (!strcmp(iface, ext_idle_notifier_v1_interface.name)) {
		c->idle_name = name;
		c->idle = wl_registry_bind(r, name, &ext_idle_notifier_v1_interface, version);
	} else if (!strcmp(iface, zwp_idle_inhibit_manager_v1_interface.name))
		c->inhibit = wl_registry_bind(r, name, &zwp_idle_inhibit_manager_v1_interface, 1);
	else if (!strcmp(iface, zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name))
		c->shortcuts = wl_registry_bind(r, name, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 1);
	else if (!strcmp(iface, "wl_output")) {
		assert(c->noutputs < 4);
		c->outputs[c->noutputs++] = wl_registry_bind(r, name, &wl_output_interface, 1);
	} else if (!strcmp(iface, "wl_shm"))
		c->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_events = {announce, removed};

static void pump(struct fixture *f, struct client *c) {
	assert(wl_display_flush(c->peer.display) >= 0);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	assert(read_peer(c->peer.display) >= 0);
}

static void sync_client(struct fixture *f, struct client *c) {
	bool done = false;
	struct wl_callback *cb = wl_display_sync(c->peer.display);
	wl_callback_add_listener(cb, &sync_listener, &done);
	for (unsigned i = 0; i < 64 && !done; i++)
		pump(f, c);
	assert(done);
}

static void connect_client(struct fixture *f, struct client *c, unsigned roles) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], roles));
	c->peer.display = wl_display_connect_to_fd(fd[1]);
	c->peer.version = 1;
	c->peer.registry = wl_display_get_registry(c->peer.display);
	wl_registry_add_listener(c->peer.registry, &registry_events, c);
	sync_client(f, c);
	sync_client(f, c);
	assert(c->idle && c->inhibit && c->shortcuts && c->peer.seat);
}

static void close_peer(struct client *c) {
	void *proxies[] = {c->manager, c->idle, c->inhibit, c->shortcuts, c->shm,
		c->peer.compositor, c->peer.seat, c->peer.registry};
	for (unsigned i = 0; i < sizeof(proxies) / sizeof(proxies[0]); ++i)
		if (proxies[i])
			wl_proxy_destroy(proxies[i]);
	for (unsigned i = 0; i < c->noutputs; ++i)
		wl_output_destroy(c->outputs[i]);
	wl_display_disconnect(c->peer.display);
}

static void disconnect(struct fixture *f, struct client *c) {
	close_peer(c);
	assert(tam_loop_iterate(f->loop, 0) == 0);
}

static void created(struct tp_wire_surface *s, void *data) { ((struct fixture *)data)->latest = s; }
static void lock_changed(bool locked, void *data) {
	struct fixture *f = data;
	if (locked)
		f->locks++;
	else
		f->unlocks++;
}
static void shown(struct tp_wire_output *o, struct tp_wire_surface *s, void *data) {
	((struct fixture *)data)->shown = s;
}
static void inhibited(bool active, void *data) { ((struct fixture *)data)->inhibited = active; }

static void fixture_init(struct fixture *f) {
	f->loop = tam_loop_new();
	assert(f->loop);
	f->display = tp_wire_display_create(f->loop);
	assert(f->display);
	assert(tp_wire_surface_enable(f->display, &(struct tp_wire_surface_options){
		.created = created, .data = f}));
	f->seat = tp_wire_seat_enable(f->display, &(struct tp_wire_seat_options){.name = "seat0"});
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us"}, NULL)
		== TAM_KEYMAP_OK);
	assert(f->seat && tp_wire_seat_keymap(f->seat, &map, 25, 600));
	assert(tp_wire_seat_capabilities(f->seat, TP_WIRE_KEYBOARD | TP_WIRE_POINTER));
	assert(tp_wire_lock_idle_enable(f->display, &(struct tp_wire_lock_idle_options){
		.lock_changed = lock_changed, .lock_surface_changed = shown,
		.idle_inhibited_changed = inhibited, .data = f}));
}

static void fixture_finish(struct fixture *f) {
	tp_wire_display_destroy(f->display);
	tam_loop_free(f->loop);
}

static struct tp_wire_output_state output_state(const char *name) {
	return (struct tp_wire_output_state){.name = name, .description = name,
		.make = "test", .model = name, .scale = 1, .width = 32, .height = 24,
		.logical_width = 32, .logical_height = 24};
}

static void locked(void *data, struct ext_session_lock_v1 *lock) { ((struct client *)data)->locked++; }
static void refused(void *data, struct ext_session_lock_v1 *lock) { ((struct client *)data)->refused++; }
static const struct ext_session_lock_v1_listener lock_events = {locked, refused};

static struct ext_session_lock_v1 *request_lock(struct fixture *f, struct client *c) {
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(c->manager);
	ext_session_lock_v1_add_listener(lock, &lock_events, c);
	sync_client(f, c);
	return lock;
}

struct config { uint32_t serial, width, height; unsigned count; };
static void configured(void *data, struct ext_session_lock_surface_v1 *s,
	uint32_t serial, uint32_t width, uint32_t height) {
	struct config *cfg = data;
	*cfg = (struct config){serial, width, height, cfg->count + 1};
}
static const struct ext_session_lock_surface_v1_listener config_events = {configured};

static struct wl_buffer *attach(struct client *c, struct wl_surface *s, int w, int h) {
	int fd = memfd_create("wire-lock-test", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, w * h * 4) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(c->shm, fd, w * h * 4);
	close(fd);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	wl_surface_attach(s, buffer, 0, 0);
	return buffer;
}

static void active(void *data, struct zwp_keyboard_shortcuts_inhibitor_v1 *i) { ((struct client *)data)->active++; }
static void inactive(void *data, struct zwp_keyboard_shortcuts_inhibitor_v1 *i) { ((struct client *)data)->inactive++; }
static const struct zwp_keyboard_shortcuts_inhibitor_v1_listener shortcut_events = {active, inactive};

static void expect_protocol_error(struct fixture *f, struct client *c,
	const struct wl_interface *iface, uint32_t code) {
	assert(wl_display_flush(c->peer.display) >= 0);
	for (unsigned i = 0; i < 32 && !wl_display_get_error(c->peer.display); ++i) {
		assert(tam_loop_iterate(f->loop, 0) == 0);
		read_peer(c->peer.display);
	}
	const struct wl_interface *actual;
	assert(wl_display_get_error(c->peer.display) == EPROTO);
	assert(wl_display_get_protocol_error(c->peer.display, &actual, NULL) == code && actual == iface);
}

static void test_lock(void) {
	struct fixture f = {0};
	fixture_init(&f);
	struct tp_wire_output_state first = output_state("first"), second = output_state("second");
	struct tp_wire_output *a = tp_wire_output_create(f.display, &first);
	struct tp_wire_output *b = tp_wire_output_create(f.display, &second);
	assert(a && b);
	struct client app = {0}, locker = {0}, rival = {0};
	connect_client(&f, &app, 0);
	connect_client(&f, &locker, TP_WIRE_ROLE_LOCKER);
	connect_client(&f, &rival, TP_WIRE_ROLE_LOCKER);
	assert(!app.manager && locker.manager);
	struct wl_surface *normal = wl_compositor_create_surface(app.peer.compositor);
	sync_client(&f, &app);
	struct tp_wire_surface *normal_host = f.latest;
	struct zwp_keyboard_shortcuts_inhibitor_v1 *shortcut =
		zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(app.shortcuts, normal, app.peer.seat);
	zwp_keyboard_shortcuts_inhibitor_v1_add_listener(shortcut, &shortcut_events, &app);
	struct pointer_trace pointer_trace = {0};
	struct wl_pointer *pointer = wl_seat_get_pointer(app.peer.seat);
	wl_pointer_add_listener(pointer, &pointer_listener, &pointer_trace);
	sync_client(&f, &app);
	tp_wire_seat_keyboard_focus(f.seat, normal_host);
	tp_wire_seat_pointer_focus(f.seat, normal_host, 0, 0);
	sync_client(&f, &app);
	assert(pointer_trace.enters == 1);
	assert(app.active == 1 && tp_wire_shortcuts_inhibited(f.display));

	struct ext_session_lock_v1 *lock = request_lock(&f, &locker);
	assert(f.locks == 1 && !locker.locked && tp_wire_session_locked(f.display));
	sync_client(&f, &app);
	assert(app.inactive == 1 && !tp_wire_shortcuts_inhibited(f.display));
	tp_wire_seat_keyboard_focus(f.seat, normal_host);
	tp_wire_seat_pointer_focus(f.seat, normal_host, 0, 0);
	tp_wire_seat_motion(f.seat, 9, 256, 256);
	sync_client(&f, &app);
	assert(pointer_trace.enters == 1 && pointer_trace.leaves == 1 && !pointer_trace.motions);
	assert(!tp_wire_shortcuts_inhibited(f.display));
	assert(tp_wire_seat_key(f.seat, 9, 30, true) == 0);
	struct ext_session_lock_v1 *denied = request_lock(&f, &rival);
	assert(rival.refused == 1 && !rival.locked);
	ext_session_lock_v1_destroy(denied);

	struct wl_surface *s = wl_compositor_create_surface(locker.peer.compositor);
	struct config cfg = {0};
	/* The native registry enumerates most recently registered globals first. */
	struct ext_session_lock_surface_v1 *ls =
		ext_session_lock_v1_get_lock_surface(lock, s, locker.outputs[1]);
	ext_session_lock_surface_v1_add_listener(ls, &config_events, &cfg);
	sync_client(&f, &locker);
	assert(cfg.count == 1 && cfg.width == 32 && cfg.height == 24);
	ext_session_lock_surface_v1_ack_configure(ls, cfg.serial);
	struct wl_buffer *buffer = attach(&locker, s, 32, 24);
	wl_surface_commit(s);
	sync_client(&f, &locker);
	assert(!f.shown);
	uint64_t stale = tp_wire_lock_frame_token(a);
	first.width = first.logical_width = 40;
	assert(tp_wire_output_update(a, &first));
	struct tp_wire_output_state hot = output_state("hotplug");
	struct tp_wire_output *c = tp_wire_output_create(f.display, &hot);
	assert(c);
	tp_wire_lock_frame_presented(a, stale);
	tp_wire_lock_frame_presented(b, tp_wire_lock_frame_token(b));
	tp_wire_lock_frame_presented(c, tp_wire_lock_frame_token(c));
	sync_client(&f, &locker);
	assert(!locker.locked);
	struct tp_wire_output_state last = output_state("last");
	struct tp_wire_output *remaining = tp_wire_output_create(f.display, &last);
	assert(remaining);
	tp_wire_lock_frame_presented(a, tp_wire_lock_frame_token(a));
	sync_client(&f, &locker);
	assert(!locker.locked);
	tp_wire_output_remove(remaining);
	tp_wire_output_remove(c);
	sync_client(&f, &locker);
	assert(locker.locked == 1);
	{
		assert(cfg.count == 2 && cfg.width == 40 && !f.shown);
		ext_session_lock_surface_v1_ack_configure(ls, cfg.serial);
		wl_buffer_destroy(buffer);
		buffer = attach(&locker, s, 40, 24);
		wl_surface_commit(s);
		sync_client(&f, &locker);
	}
	assert(f.shown);
	/* Explicit client teardown withdraws a mapped lock surface. */
	ext_session_lock_surface_v1_destroy(ls);
	wl_surface_destroy(s);
	wl_buffer_destroy(buffer);
	sync_client(&f, &locker);
	assert(!f.shown);
	wl_proxy_destroy((struct wl_proxy *)lock);
	disconnect(&f, &locker);
	assert(tp_wire_session_locked(f.display) && !f.unlocks);

	uint64_t previous = tp_wire_lock_frame_token(b);
	lock = request_lock(&f, &rival);
	tp_wire_lock_frame_presented(b, previous);
	tp_wire_lock_frame_presented(a, tp_wire_lock_frame_token(a));
	sync_client(&f, &rival);
	assert(!rival.locked);
	tp_wire_lock_frame_presented(b, tp_wire_lock_frame_token(b));
	sync_client(&f, &rival);
	assert(rival.locked == 1);
	struct wl_surface *retired = wl_compositor_create_surface(rival.peer.compositor);
	struct ext_session_lock_surface_v1 *retired_role =
		ext_session_lock_v1_get_lock_surface(lock, retired, rival.outputs[0]);
	ext_session_lock_surface_v1_add_listener(retired_role, &config_events, &cfg);
	sync_client(&f, &rival);
	tp_wire_output_remove(b);
	wl_surface_destroy(retired);
	ext_session_lock_surface_v1_destroy(retired_role);
	ext_session_lock_v1_unlock_and_destroy(lock);
	sync_client(&f, &rival);
	assert(!tp_wire_session_locked(f.display) && f.unlocks == 1);
	tp_wire_seat_keyboard_focus(f.seat, normal_host);
	sync_client(&f, &app);
	assert(app.active == 2 && tp_wire_shortcuts_inhibited(f.display));
	struct zwp_keyboard_shortcuts_inhibitor_v1 *duplicate =
		zwp_keyboard_shortcuts_inhibit_manager_v1_inhibit_shortcuts(app.shortcuts, normal, app.peer.seat);
	expect_protocol_error(&f, &app, &zwp_keyboard_shortcuts_inhibit_manager_v1_interface, 0);

	wl_proxy_destroy((struct wl_proxy *)duplicate);
	wl_proxy_destroy((struct wl_proxy *)shortcut);
	wl_proxy_destroy((struct wl_proxy *)normal);
	wl_pointer_destroy(pointer);
	disconnect(&f, &rival);
	disconnect(&f, &app);
	fixture_finish(&f);
}

struct idle_trace { unsigned idled, resumed; };
static void idled(void *data, struct ext_idle_notification_v1 *n) { ((struct idle_trace *)data)->idled++; }
static void resumed(void *data, struct ext_idle_notification_v1 *n) { ((struct idle_trace *)data)->resumed++; }
static const struct ext_idle_notification_v1_listener idle_events = {idled, resumed};

static void test_idle(void) {
	struct fixture f = {0};
	struct client c = {0};
	fixture_init(&f);
	connect_client(&f, &c, 0);
	struct idle_trace ordinary = {0}, input = {0}, far = {0}, v1 = {0}, timed = {0};
	struct ext_idle_notifier_v1 *old = wl_registry_bind(c.peer.registry, c.idle_name,
		&ext_idle_notifier_v1_interface, 1);
	struct ext_idle_notification_v1 *legacy = ext_idle_notifier_v1_get_idle_notification(old, 0, c.peer.seat);
	ext_idle_notification_v1_add_listener(legacy, &idle_events, &v1);
	struct ext_idle_notification_v1 *n = ext_idle_notifier_v1_get_idle_notification(c.idle, 0, c.peer.seat);
	struct ext_idle_notification_v1 *raw = ext_idle_notifier_v1_get_input_idle_notification(c.idle, 0, c.peer.seat);
	struct ext_idle_notification_v1 *long_wait =
		ext_idle_notifier_v1_get_idle_notification(c.idle, UINT32_MAX, c.peer.seat);
	ext_idle_notification_v1_add_listener(n, &idle_events, &ordinary);
	ext_idle_notification_v1_add_listener(raw, &idle_events, &input);
	ext_idle_notification_v1_add_listener(long_wait, &idle_events, &far);
	sync_client(&f, &c);
	assert(ordinary.idled == 1 && input.idled == 1 && v1.idled == 1 && !far.idled);
	struct wl_surface *surface = wl_compositor_create_surface(c.peer.compositor);
	struct wl_buffer *buffer = attach(&c, surface, 32, 24);
	wl_surface_commit(surface);
	struct zwp_idle_inhibitor_v1 *i = zwp_idle_inhibit_manager_v1_create_inhibitor(c.inhibit, surface);
	sync_client(&f, &c);
	assert(!f.inhibited);
	tp_wire_idle_surface_visible(f.latest, true);
	sync_client(&f, &c);
	assert(f.inhibited && !ordinary.resumed);
	tp_wire_idle_activity(f.display);
	sync_client(&f, &c);
	assert(ordinary.resumed == 1 && ordinary.idled == 1);
	assert(input.resumed == 1 && input.idled == 2);
	tp_wire_idle_surface_visible(f.latest, false);
	sync_client(&f, &c);
	assert(!f.inhibited && ordinary.idled == 2 && !far.idled);
	wl_surface_destroy(surface);
	sync_client(&f, &c);
	zwp_idle_inhibitor_v1_destroy(i);
	wl_buffer_destroy(buffer);
	ext_idle_notification_v1_destroy(n);
	ext_idle_notification_v1_destroy(raw);
	ext_idle_notification_v1_destroy(long_wait);
	struct ext_idle_notification_v1 *timer =
		ext_idle_notifier_v1_get_idle_notification(c.idle, 20, c.peer.seat);
	ext_idle_notification_v1_add_listener(timer, &idle_events, &timed);
	sync_client(&f, &c);
	for (unsigned step = 0; !timed.idled && step < 50; ++step) {
		assert(tam_loop_iterate(f.loop, 5) == 0);
		assert(read_peer(c.peer.display) >= 0);
	}
	assert(timed.idled == 1 && !timed.resumed);
	tp_wire_idle_activity(f.display);
	sync_client(&f, &c);
	assert(timed.resumed == 1);
	ext_idle_notification_v1_destroy(timer);
	ext_idle_notification_v1_destroy(legacy);
	ext_idle_notifier_v1_destroy(old);
	disconnect(&f, &c);
	fixture_finish(&f);
}

static void test_bad_commit(uint32_t error) {
	struct fixture f = {0};
	struct client c = {0};
	fixture_init(&f);
	struct tp_wire_output_state state = output_state("only");
	assert(tp_wire_output_create(f.display, &state));
	connect_client(&f, &c, TP_WIRE_ROLE_LOCKER);
	struct ext_session_lock_v1 *lock = request_lock(&f, &c);
	struct wl_surface *s = wl_compositor_create_surface(c.peer.compositor);
	struct ext_session_lock_surface_v1 *ls = ext_session_lock_v1_get_lock_surface(lock, s, c.outputs[0]);
	struct config cfg = {0};
	ext_session_lock_surface_v1_add_listener(ls, &config_events, &cfg);
	sync_client(&f, &c);
	assert(cfg.count == 1);
	struct wl_buffer *wrong = NULL;
	if (error == 3) {
		ext_session_lock_surface_v1_ack_configure(ls, cfg.serial + 1);
	} else {
		if (error)
			ext_session_lock_surface_v1_ack_configure(ls, cfg.serial);
		if (error == 2)
			wrong = attach(&c, s, 16, 24);
		wl_surface_commit(s);
	}
	expect_protocol_error(&f, &c, &ext_session_lock_surface_v1_interface, error);
	if (wrong)
		wl_proxy_destroy((struct wl_proxy *)wrong);
	wl_proxy_destroy((struct wl_proxy *)ls);
	wl_proxy_destroy((struct wl_proxy *)s);
	wl_proxy_destroy((struct wl_proxy *)lock);
	disconnect(&f, &c);
	assert(tp_wire_session_locked(f.display));
	fixture_finish(&f);
}

int main(void) {
	test_lock();
	test_idle();
	for (uint32_t error = 0; error < 4; ++error)
		test_bad_commit(error);
	puts("native lock and idle interop passed");
	return 0;
}
