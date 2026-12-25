/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <sys/wait.h>
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/ime.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "security-context-v1-client-protocol.h"
#include "wire_seat_client.h"
#include <linux/input-event-codes.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <tam_uni.h>
#include <unistd.h>

struct peer {
	struct wire_peer wire;
	struct zwp_text_input_manager_v3 *text_manager;
	struct zwp_input_method_manager_v2 *method_manager;
	struct zwp_virtual_keyboard_manager_v1 *vk;
	struct ext_session_lock_manager_v1 *lock_manager;
	struct wl_shm *shm;
	struct wl_data_device_manager *data_manager;
	uint32_t ime_global;
	struct wp_security_context_manager_v1 *security;
	struct wl_surface *surface;
	unsigned enters, leaves, text_done, methods_done, activates, deactivates;
	unsigned edits, unavailable, keys, keymaps, repeats, modifiers, rectangles;
	uint32_t serial, removed;
	char text[64], surround[64];
	char *accum;
	size_t accum_len, accum_cap, max_piece;
	bool bad_piece;
	struct tp_wire_shell_box rect;
};

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_seat *seat;
	struct tp_wire_surface *last;
	struct tp_wire_shell_box popup;
	unsigned shown, hidden;
};

static void text_enter(void *data, struct zwp_text_input_v3 *t, struct wl_surface *s) {
	++((struct peer *)data)->enters;
}
static void text_leave(void *data, struct zwp_text_input_v3 *t, struct wl_surface *s) {
	++((struct peer *)data)->leaves;
}
static void preedit(void *data, struct zwp_text_input_v3 *t, const char *s, int32_t a, int32_t b) {
	/* tam-input shows its pending keys, starting with a middle dot. */
	if (s && strncmp(s, "·", strlen("·")))
		assert(!strcmp(s, "かな") && a == 0 && b == 6);
}
static void insert(void *data, struct zwp_text_input_v3 *t, const char *s) {
	struct peer *p = data;
	++p->edits;
	snprintf(p->text, sizeof(p->text), "%s", s ? s : "");
	if (s && p->accum_cap > 0) {
		size_t n = strlen(s);
		if (n > p->max_piece)
			p->max_piece = n;
		if (n > TP_WIRE_IME_PIECE_MAX || !tam_utf8_valid(s, n))
			p->bad_piece = true;
		if (p->accum_len + n < p->accum_cap) {
			memcpy(p->accum + p->accum_len, s, n);
			p->accum_len += n;
			p->accum[p->accum_len] = '\0';
		} else {
			p->bad_piece = true;
		}
	}
}
static void deletion(void *data, struct zwp_text_input_v3 *t, uint32_t a, uint32_t b) {
	assert(b == 0);
	((struct peer *)data)->removed = a;
}
static void text_done(void *data, struct zwp_text_input_v3 *t, uint32_t serial) {
	struct peer *p = data;
	++p->text_done;
	p->serial = serial;
}
static const struct zwp_text_input_v3_listener text_events = {
	.enter = text_enter, .leave = text_leave, .preedit_string = preedit,
	.commit_string = insert, .delete_surrounding_text = deletion, .done = text_done,
};
static void activate(void *data, struct zwp_input_method_v2 *im) {
	++((struct peer *)data)->activates;
}
static void deactivate(void *data, struct zwp_input_method_v2 *im) {
	++((struct peer *)data)->deactivates;
}
static void surrounding(void *data, struct zwp_input_method_v2 *im, const char *text,
	uint32_t cursor, uint32_t anchor) {
	struct peer *p = data;
	assert(cursor <= strlen(text) && anchor <= strlen(text));
	snprintf(p->surround, sizeof(p->surround), "%s", text);
}
static void cause(void *data, struct zwp_input_method_v2 *im, uint32_t cause) {}
static void content(void *data, struct zwp_input_method_v2 *im, uint32_t hint, uint32_t purpose) {}
static void done(void *data, struct zwp_input_method_v2 *im) {
	++((struct peer *)data)->methods_done;
}
static void unavailable(void *data, struct zwp_input_method_v2 *im) {
	++((struct peer *)data)->unavailable;
}
static const struct zwp_input_method_v2_listener method_events = {
	activate, deactivate, surrounding, cause, content, done, unavailable,
};

static void grab_map(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
	uint32_t fmt, int32_t fd, uint32_t size) {
	assert(fmt == 1 && size > 100);
	const char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	assert(map != MAP_FAILED && map[size - 1] == 0 && strstr(map, "xkb_keymap"));
	munmap((void *)map, size);
	close(fd);
	++((struct peer *)data)->keymaps;
}
static void grab_key(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
	uint32_t serial, uint32_t time, uint32_t code, uint32_t state) {
	struct peer *p = data;
	assert(p->keymaps && p->repeats && serial && code == KEY_A);
	++p->keys;
}
static void grab_mods(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
	uint32_t serial, uint32_t d, uint32_t l, uint32_t k, uint32_t group) {
	++((struct peer *)data)->modifiers;
}
static void grab_repeat(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
	int32_t rate, int32_t delay) {
	assert(rate == 25 && delay == 600);
	++((struct peer *)data)->repeats;
}
static const struct zwp_input_method_keyboard_grab_v2_listener grab_events = {
	grab_map, grab_key, grab_mods, grab_repeat,
};
static void popup_rect(void *data, struct zwp_input_popup_surface_v2 *p,
	int32_t x, int32_t y, int32_t w, int32_t h) {
	struct peer *peer = data;
	peer->rect = (struct tp_wire_shell_box){x, y, w, h};
	++peer->rectangles;
}
static const struct zwp_input_popup_surface_v2_listener popup_events = {popup_rect};

static void global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct peer *p = data;
	seat_global(&p->wire, r, name, interface, version);
	if (!strcmp(interface, zwp_text_input_manager_v3_interface.name)) {
		assert(version == 1);
		p->text_manager = wl_registry_bind(r, name, &zwp_text_input_manager_v3_interface, 1);
	} else if (!strcmp(interface, zwp_input_method_manager_v2_interface.name)) {
		p->ime_global = name;
		p->method_manager = wl_registry_bind(r, name, &zwp_input_method_manager_v2_interface, 1);
	} else if (!strcmp(interface, zwp_virtual_keyboard_manager_v1_interface.name)) {
		p->vk = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	} else if (!strcmp(interface, wp_security_context_manager_v1_interface.name))
		p->security = wl_registry_bind(r, name, &wp_security_context_manager_v1_interface, 1);
	else if (!strcmp(interface, ext_session_lock_manager_v1_interface.name))
		p->lock_manager = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(interface, "wl_data_device_manager"))
		p->data_manager = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
	else if (!strcmp(interface, "wl_shm"))
		p->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
}
static void removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener globals = {global, removed};

static void sync_peer(struct fixture *f, struct peer *p) {
	bool seen = false;
	wl_callback_add_listener(wl_display_sync(p->wire.display), &sync_listener, &seen);
	for (unsigned n = 0; n < 100 && !seen; ++n) {
		assert(wl_display_flush(p->wire.display) >= 0);
		assert(tam_loop_iterate(f->loop, 0) == 0);
		assert(read_peer(p->wire.display) >= 0);
	}
	assert(seen);
}

static void connect_peer(struct fixture *f, struct peer *p, unsigned roles) {
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_wire_display_adopt(f->display, pair[0], roles));
	p->wire.version = 7;
	p->wire.display = wl_display_connect_to_fd(pair[1]);
	assert(p->wire.display);
	p->wire.registry = wl_display_get_registry(p->wire.display);
	wl_registry_add_listener(p->wire.registry, &globals, p);
	sync_peer(f, p);
	assert(p->vk && p->text_manager && p->method_manager && p->wire.seat && p->wire.compositor);
}

static void created(struct tp_wire_surface *s, void *data) {
	((struct fixture *)data)->last = s;
}
static void placed(struct tp_wire_surface *s, const struct tp_wire_shell_box *box, void *data) {
	struct fixture *f = data;
	if (box) {
		f->popup = *box;
		++f->shown;
	} else {
		++f->hidden;
	}
}

static void setup(struct fixture *f) {
	f->loop = tam_loop_new();
	f->display = tp_wire_display_create(f->loop);
	assert(f->display && tp_wire_surface_enable(f->display,
		&(struct tp_wire_surface_options){.created = created, .data = f}));
	f->seat = tp_wire_seat_enable(f->display, &(struct tp_wire_seat_options){.name = "seat0"});
	struct tam_keymap map;
	assert(f->seat && tam_keymap_compile(&map, &(struct tam_keymap_spec){.layouts = "us"}, NULL)
		== TAM_KEYMAP_OK);
	assert(tp_wire_seat_keymap(f->seat, &map, 25, 600));
	assert(tp_wire_seat_capabilities(f->seat, TP_WIRE_KEYBOARD));
	assert(tp_wire_data_enable(f->display, NULL));
	assert(tp_wire_lock_idle_enable(f->display, NULL));
	assert(tp_wire_ime_enable(f->display, &(struct tp_wire_ime_options){.data = f, .popup = placed}));
	assert(!tp_wire_ime_enable(f->display, NULL));
}

static struct zwp_input_method_v2 *method(struct peer *p) {
	struct zwp_input_method_v2 *im =
		zwp_input_method_manager_v2_get_input_method(p->method_manager, p->wire.seat);
	zwp_input_method_v2_add_listener(im, &method_events, p);
	return im;
}

static void enable_text(struct zwp_text_input_v3 *t) {
	zwp_text_input_v3_enable(t);
	zwp_text_input_v3_set_surrounding_text(t, "é漢", 2, 5);
	zwp_text_input_v3_set_content_type(t, 0, 0);
	zwp_text_input_v3_set_cursor_rectangle(t, 90, 90, 4, 8);
	zwp_text_input_v3_commit(t);
}

static void edit_text(struct zwp_input_method_v2 *im, uint32_t serial) {
	zwp_input_method_v2_set_preedit_string(im, "かな", 0, 6);
	zwp_input_method_v2_delete_surrounding_text(im, 2, 0);
	zwp_input_method_v2_commit_string(im, "漢字");
	zwp_input_method_v2_commit(im, serial);
}

static void disconnect_peer(struct peer *p) {
	if (p->surface)
		wl_surface_destroy(p->surface);
	if (p->lock_manager)
		ext_session_lock_manager_v1_destroy(p->lock_manager);
	if (p->data_manager)
		wl_data_device_manager_destroy(p->data_manager);
	if (p->shm)
		wl_shm_destroy(p->shm);
	wl_compositor_destroy(p->wire.compositor);
	wl_seat_destroy(p->wire.seat);
	zwp_text_input_manager_v3_destroy(p->text_manager);
	if (p->vk)
		zwp_virtual_keyboard_manager_v1_destroy(p->vk);
	if (p->method_manager)
		zwp_input_method_manager_v2_destroy(p->method_manager);
	if (p->security)
		wp_security_context_manager_v1_destroy(p->security);
	wl_registry_destroy(p->wire.registry);
	wl_display_disconnect(p->wire.display);
}

static void expect_protocol_error(struct fixture *f, struct peer *p,
	const struct wl_interface *expected, uint32_t expected_code) {
	assert(wl_display_flush(p->wire.display) >= 0);
	for (unsigned n = 0; n < 100; ++n) {
		assert(tam_loop_iterate(f->loop, 0) == 0);
		if (read_peer(p->wire.display) < 0) {
			const struct wl_interface *interface = NULL;
			assert(wl_display_get_protocol_error(p->wire.display, &interface, NULL) ==
				expected_code);
			assert(interface == expected);
			return;
		}
	}
	assert(!"expected a protocol error");
}

static void restricted_client(struct fixture *f, struct peer *broker) {
	char path[] = "/tmp/tam-pane-ime-XXXXXX";
	assert(mkdtemp(path));
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/wayland", path);
	int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	int lifetime[2];
	assert(listener >= 0 && pipe2(lifetime, O_CLOEXEC) == 0);
	assert(bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	assert(listen(listener, 1) == 0);
	struct wp_security_context_v1 *ctx = wp_security_context_manager_v1_create_listener(
		broker->security, listener, lifetime[0]);
	close(listener);
	close(lifetime[0]);
	wp_security_context_v1_set_sandbox_engine(ctx, "test");
	wp_security_context_v1_commit(ctx);
	wp_security_context_v1_destroy(ctx);
	sync_peer(f, broker);

	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	assert(fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
	struct peer child = {.wire.version = 7};
	child.wire.display = wl_display_connect_to_fd(fd);
	assert(child.wire.display);
	child.wire.registry = wl_display_get_registry(child.wire.display);
	wl_registry_add_listener(child.wire.registry, &globals, &child);
	sync_peer(f, &child);
	assert(child.text_manager && !child.ime_global);
	child.method_manager = wl_registry_bind(child.wire.registry, broker->ime_global,
		&zwp_input_method_manager_v2_interface, 1);
	expect_protocol_error(f, &child, &wl_display_interface, WL_DISPLAY_ERROR_INVALID_OBJECT);
	disconnect_peer(&child);
	close(lifetime[1]);
	assert(unlink(addr.sun_path) == 0 && rmdir(path) == 0);
}

static void role_conflict(struct fixture *f) {
	struct peer p = {0};
	connect_peer(f, &p, 0);
	p.surface = wl_compositor_create_surface(p.wire.compositor);
	struct zwp_input_method_v2 *im = method(&p);
	struct zwp_input_popup_surface_v2 *first =
		zwp_input_method_v2_get_input_popup_surface(im, p.surface);
	struct zwp_input_popup_surface_v2 *second =
		zwp_input_method_v2_get_input_popup_surface(im, p.surface);
	expect_protocol_error(f, &p, &zwp_input_method_v2_interface, ZWP_INPUT_METHOD_V2_ERROR_ROLE);
	wl_proxy_destroy((struct wl_proxy *)first);
	wl_proxy_destroy((struct wl_proxy *)second);
	wl_proxy_destroy((struct wl_proxy *)im);
	disconnect_peer(&p);
}

static void editor_keymap(void *data, struct wl_keyboard *k, uint32_t format,
	int32_t fd, uint32_t size) { close(fd); }
static void editor_enter(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface, struct wl_array *keys) {}
static void editor_leave(void *data, struct wl_keyboard *k, uint32_t serial,
	struct wl_surface *surface) {}
static void editor_key(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t time, uint32_t code, uint32_t state) {
	struct peer *p = data;
	assert((code == KEY_DOWN || code == KEY_X || code == KEY_S || code == KEY_I ||
		code == KEY_G || code == KEY_SPACE) && state == !(p->keys & 1));
	p->keys++;
}
static void editor_mods(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {}
static void editor_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener editor_events = {
	editor_keymap, editor_enter, editor_leave, editor_key, editor_mods, editor_repeat,
};

struct copier {
	uint32_t pressed, released;
	struct wl_data_offer *offer, *selection;
};
static void copier_key(void *data, struct wl_keyboard *k, uint32_t serial,
	uint32_t time, uint32_t code, uint32_t state) {
	struct copier *c = data;
	assert(serial && code == KEY_A);
	*(state ? &c->pressed : &c->released) = serial;
}
static const struct wl_keyboard_listener copier_keys = {
	editor_keymap, editor_enter, editor_leave, copier_key, editor_mods, editor_repeat,
};
static void copier_offer(void *data, struct wl_data_device *d, struct wl_data_offer *o) {
	((struct copier *)data)->offer = o;
}
static void copier_enter(void *data, struct wl_data_device *d, uint32_t serial,
	struct wl_surface *s, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o) {}
static void copier_leave(void *data, struct wl_data_device *d) {}
static void copier_motion(void *data, struct wl_data_device *d, uint32_t time,
	wl_fixed_t x, wl_fixed_t y) {}
static void copier_drop(void *data, struct wl_data_device *d) {}
static void copier_selection(void *data, struct wl_data_device *d, struct wl_data_offer *o) {
	((struct copier *)data)->selection = o;
}
static const struct wl_data_device_listener copier_events = {
	copier_offer, copier_enter, copier_leave, copier_motion, copier_drop, copier_selection,
};

/* A key the input method returns is user input: its serial may set the
 * clipboard, as a copy shortcut does (B54). */
static void copy_with_returned_key(struct fixture *f, struct peer *app, struct peer *ime,
	struct zwp_virtual_keyboard_v1 *vk) {
	struct copier c = {0};
	struct wl_keyboard *keyboard = wl_seat_get_keyboard(app->wire.seat);
	wl_keyboard_add_listener(keyboard, &copier_keys, &c);
	struct wl_data_device *device =
		wl_data_device_manager_get_data_device(app->data_manager, app->wire.seat);
	wl_data_device_add_listener(device, &copier_events, &c);
	sync_peer(f, app);
	zwp_virtual_keyboard_v1_key(vk, 10, KEY_A, 1);
	sync_peer(f, ime);
	sync_peer(f, app);
	assert(c.pressed && !c.released && !c.selection);
	struct wl_data_source *source =
		wl_data_device_manager_create_data_source(app->data_manager);
	wl_data_source_offer(source, "text/plain");
	wl_data_device_set_selection(device, source, c.pressed);
	sync_peer(f, app);
	assert(c.selection && c.selection == c.offer);
	zwp_virtual_keyboard_v1_key(vk, 11, KEY_A, 0);
	sync_peer(f, ime);
	sync_peer(f, app);
	assert(c.released);
	wl_data_offer_destroy(c.selection);
	wl_data_source_destroy(source);
	wl_data_device_release(device);
	wl_keyboard_destroy(keyboard);
	sync_peer(f, app);
}

/* An optional real Wayland input method on the fixture's private socket. */
static void native_compose(struct fixture *f, struct peer *app, const char *program) {
	struct wl_keyboard *editor = wl_seat_get_keyboard(app->wire.seat);
	wl_keyboard_add_listener(editor, &editor_events, app);
	sync_peer(f, app);
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){
		.layouts = "us", .options = "compose:caps"}, NULL) == TAM_KEYMAP_OK);
	assert(tp_wire_seat_keymap(f->seat, &map, 25, 600));
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_wire_display_adopt(f->display, pair[0], 0));
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		char fd[32];
		snprintf(fd, sizeof(fd), "%d", pair[1]);
		assert(fcntl(pair[1], F_SETFD, 0) == 0);
		setenv("WAYLAND_SOCKET", fd, 1);
		execl(program, program, (char *)NULL);
		_exit(127);
	}
	close(pair[1]);
	for (int i = 0; i < 30; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	const unsigned codes[] = {KEY_CAPSLOCK, KEY_APOSTROPHE, KEY_E, KEY_DOWN};
	for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		tp_wire_seat_key(f->seat, i*2, codes[i], true);
		tp_wire_seat_key(f->seat, i*2+1, codes[i], false);
	}
	for (int i = 0; i < 30; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	sync_peer(f, app);
	kill(child, SIGTERM);
	assert(waitpid(child, NULL, 0) == child);
	assert(app->edits == 1 && !strcmp(app->text, "é"));
	assert(app->keys == 2);
	wl_keyboard_destroy(editor);
	puts("Native input method committed é exactly once");
}

static void tap(struct fixture *f, struct peer *app, uint32_t code) {
	tp_wire_seat_key(f->seat, 100 + code, code, true);
	tp_wire_seat_key(f->seat, 101 + code, code, false);
	for (int i = 0; i < 10; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	sync_peer(f, app);
}

static void native_compose_and_insert(struct fixture *f, struct peer *app,
	struct zwp_text_input_v3 *t, struct tp_wire_surface *focus,
	const char *program) {
	char actions[] = "/tmp/tam-wire-actions-XXXXXX";
	static const char rules[] = "version 1\n\naction t-sig\n  title Sig\n"
		"  context editor\n  token xsig\n  text Kind regards, Sam\nend\n";
	int file = mkstemp(actions);
	assert(file >= 0 && write(file, rules, sizeof(rules) - 1) == sizeof(rules) - 1);
	close(file);
	struct wl_keyboard *editor = wl_seat_get_keyboard(app->wire.seat);
	wl_keyboard_add_listener(editor, &editor_events, app);
	sync_peer(f, app);
	struct tam_keymap map;
	assert(tam_keymap_compile(&map, &(struct tam_keymap_spec){
		.layouts = "us", .options = "compose:caps"}, NULL) == TAM_KEYMAP_OK);
	assert(tp_wire_seat_keymap(f->seat, &map, 25, 600));
	int pair[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
	assert(tp_wire_display_adopt(f->display, pair[0], 0));
	pid_t child = fork();
	assert(child >= 0);
	if (!child) {
		char fd[32];
		snprintf(fd, sizeof(fd), "%d", pair[1]);
		assert(fcntl(pair[1], F_SETFD, 0) == 0);
		setenv("WAYLAND_SOCKET", fd, 1);
		setenv("TAMLINUX_ACTIONS_FILE", actions, 1);
		setenv("XDG_DATA_HOME", "/nonexistent", 1);
		execl(program, program, (char *)NULL);
		_exit(127);
	}
	close(pair[1]);
	for (int i = 0; i < 30; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	const unsigned codes[] = {KEY_CAPSLOCK, KEY_APOSTROPHE, KEY_E, KEY_DOWN};
	for (unsigned i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		tp_wire_seat_key(f->seat, i*2, codes[i], true);
		tp_wire_seat_key(f->seat, i*2+1, codes[i], false);
	}
	for (int i = 0; i < 30; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	sync_peer(f, app);
	assert(app->edits == 1 && !strcmp(app->text, "é"));
	assert(app->keys == 2);

	/* Direct insert while tam-input is attached and idle. */
	const char *direct = "Best wishes, Sam — résumé";
	assert(tp_wire_ime_insert(f->display, focus, direct, strlen(direct)) ==
		TP_WIRE_IME_INSERTED);
	sync_peer(f, app);
	assert(app->edits == 2 && !strcmp(app->text, direct));

	/* A typed token and Space become the expansion, once. */
	const unsigned token[] = {KEY_X, KEY_S, KEY_I, KEY_G};
	for (unsigned i = 0; i < sizeof(token) / sizeof(token[0]); i++)
		tap(f, app, token[i]);
	assert(app->keys == 10);
	zwp_text_input_v3_set_surrounding_text(t, "Bye. xsig", 9, 9);
	zwp_text_input_v3_commit(t);
	sync_peer(f, app);
	for (int i = 0; i < 10; i++)
		assert(tam_loop_iterate(f->loop, 5) == 0);
	tap(f, app, KEY_SPACE);
	assert(app->edits == 3 && app->removed == 4);
	assert(!strcmp(app->text, "Kind regards, Sam "));
	assert(app->keys == 10);

	/* The same Space again is just a space. */
	tap(f, app, KEY_SPACE);
	assert(app->edits == 3 && app->keys == 12);

	unlink(actions);
	kill(child, SIGTERM);
	assert(waitpid(child, NULL, 0) == child);
	wl_keyboard_destroy(editor);
	puts("Native input method committed é, direct insert and a token succeeded");
}

static void test_direct_insert(struct fixture *f, struct peer *app,
	struct peer *ime_peer, struct peer *locker,
	struct zwp_text_input_v3 *t, struct tp_wire_surface *focus,
	struct tp_wire_surface *wrong_focus) {
	/* 1. Without any input method: 10,000-character multi-byte UTF-8 macro
	 * ("é漢" = 2 chars / 5 bytes, repeated 5000 times = 10000 chars / 25000 bytes). */
	size_t macro_len = 5000 * 5;
	char *macro = malloc(macro_len + 1);
	assert(macro);
	for (size_t i = 0; i < 5000; i++)
		memcpy(macro + i * 5, "\xc3\xa9\xe6\xbc\xa2", 5);
	macro[macro_len] = '\0';

	app->accum = calloc(1, macro_len + 64);
	assert(app->accum);
	app->accum_cap = macro_len + 64;
	app->accum_len = 0;
	app->max_piece = 0;
	app->bad_piece = false;

	unsigned before_edits = app->edits, before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, focus, macro, macro_len) ==
		TP_WIRE_IME_INSERTED);
	sync_peer(f, app);
	assert(!app->bad_piece);
	assert(app->max_piece <= TP_WIRE_IME_PIECE_MAX && app->max_piece >= 3996);
	assert(app->edits == before_edits + 7 && app->text_done == before_dones + 7);
	assert(app->accum_len == macro_len && memcmp(app->accum, macro, macro_len) == 0);
	free(app->accum);
	app->accum = NULL;
	app->accum_cap = 0;
	free(macro);

	/* 2. focus-changed sends nothing. */
	before_edits = app->edits;
	before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, wrong_focus, "hi", 2) ==
		TP_WIRE_IME_FOCUS_CHANGED);
	sync_peer(f, app);
	assert(app->edits == before_edits && app->text_done == before_dones);

	/* 3. sensitive: password (8), pin (9), hidden_text (0x40), sensitive_data (0x80). */
	const struct { uint32_t hint, purpose; } sens[] = {
		{0, 8}, {0, 9}, {0x40, 0}, {0x80, 0},
	};
	for (size_t i = 0; i < sizeof(sens) / sizeof(sens[0]); i++) {
		zwp_text_input_v3_set_content_type(t, sens[i].hint, sens[i].purpose);
		zwp_text_input_v3_commit(t);
		sync_peer(f, app);
		assert(tp_wire_ime_insert(f->display, focus, "secret", 6) ==
			TP_WIRE_IME_SENSITIVE);
		sync_peer(f, app);
		assert(app->edits == before_edits && app->text_done == before_dones);
	}

	/* 4. terminal-multiline: terminal (13) refuses \n and \r, accepts single-line. */
	zwp_text_input_v3_set_content_type(t, 0, 13);
	zwp_text_input_v3_commit(t);
	sync_peer(f, app);
	assert(tp_wire_ime_insert(f->display, focus, "ls\nrm", 5) ==
		TP_WIRE_IME_TERMINAL_MULTILINE);
	assert(tp_wire_ime_insert(f->display, focus, "ls\r", 3) ==
		TP_WIRE_IME_TERMINAL_MULTILINE);
	sync_peer(f, app);
	assert(app->edits == before_edits && app->text_done == before_dones);
	assert(tp_wire_ime_insert(f->display, focus, "echo ok", 7) ==
		TP_WIRE_IME_INSERTED);
	sync_peer(f, app);
	assert(app->edits == before_edits + 1 && !strcmp(app->text, "echo ok"));

	/* Reset to normal content type. */
	zwp_text_input_v3_set_content_type(t, 0, 0);
	zwp_text_input_v3_commit(t);
	sync_peer(f, app);

	/* 5. composing: with an active input-method-v2 preedit, returns composing and sends nothing. */
	struct zwp_input_method_v2 *im = method(ime_peer);
	sync_peer(f, ime_peer);
	zwp_input_method_v2_set_preedit_string(im, "かな", 0, 6);
	zwp_input_method_v2_commit(im, ime_peer->methods_done);
	sync_peer(f, ime_peer);
	sync_peer(f, app);
	before_edits = app->edits;
	before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, focus, "hello", 5) ==
		TP_WIRE_IME_COMPOSING);
	sync_peer(f, app);
	assert(app->edits == before_edits && app->text_done == before_dones);

	/* Clearing preedit allows direct insertion while the input method stays active. */
	zwp_input_method_v2_commit(im, ime_peer->methods_done);
	sync_peer(f, ime_peer);
	sync_peer(f, app);
	before_edits = app->edits;
	before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, focus, "with-ime", 8) ==
		TP_WIRE_IME_INSERTED);
	sync_peer(f, app);
	assert(app->edits == before_edits + 1 && !strcmp(app->text, "with-ime"));
	zwp_input_method_v2_destroy(im);
	sync_peer(f, ime_peer);
	sync_peer(f, app);

	/* 6. no-editor: disabled text input sends nothing. */
	zwp_text_input_v3_disable(t);
	zwp_text_input_v3_commit(t);
	sync_peer(f, app);
	before_edits = app->edits;
	before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, focus, "nope", 4) ==
		TP_WIRE_IME_NO_EDITOR);
	sync_peer(f, app);
	assert(app->edits == before_edits && app->text_done == before_dones);

	/* Re-enable, then lock: returns locked and sends nothing. */
	enable_text(t);
	sync_peer(f, app);
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(locker->lock_manager);
	sync_peer(f, locker);
	before_edits = app->edits;
	before_dones = app->text_done;
	assert(tp_wire_ime_insert(f->display, focus, "locked", 6) ==
		TP_WIRE_IME_LOCKED);
	sync_peer(f, app);
	assert(app->edits == before_edits && app->text_done == before_dones);
	ext_session_lock_v1_unlock_and_destroy(lock);
	sync_peer(f, locker);

	/* Restore focus and enabled editor for remaining tests. */
	tp_wire_seat_keyboard_focus(f->seat, focus);
	sync_peer(f, app);
	enable_text(t);
	sync_peer(f, app);
}

int main(void) {
	struct fixture f = {0};
	struct peer app = {0}, ime = {0}, locker = {0};
	setup(&f);
	connect_peer(&f, &app, 0);
	restricted_client(&f, &app);
	role_conflict(&f);
	connect_peer(&f, &ime, 0);
	connect_peer(&f, &locker, TP_WIRE_ROLE_LOCKER);
	app.surface = wl_compositor_create_surface(app.wire.compositor);
	struct zwp_text_input_v3 *t = zwp_text_input_manager_v3_get_text_input(
		app.text_manager, app.wire.seat);
	zwp_text_input_v3_add_listener(t, &text_events, &app);
	sync_peer(&f, &app);
	struct tp_wire_surface *focus = f.last;
	tp_wire_seat_keyboard_focus(f.seat, focus);
	sync_peer(&f, &app);
	assert(app.enters == 1);
	enable_text(t);
	sync_peer(&f, &app);
	assert(app.serial == 1);
	if (getenv("TAM_TEST_INPUT")) {
		(void)native_compose;
		native_compose_and_insert(&f, &app, t, focus, getenv("TAM_TEST_INPUT"));
		zwp_text_input_v3_destroy(t);
		disconnect_peer(&ime);
		disconnect_peer(&locker);
		disconnect_peer(&app);
		tp_wire_display_destroy(f.display);
		tam_loop_free(f.loop);
		return 0;
	}

	struct zwp_input_method_v2 *im = method(&ime), *duplicate = method(&ime);
	sync_peer(&f, &ime);
	assert(ime.unavailable == 1 && ime.methods_done == 1 && ime.activates == 1);
	assert(!strcmp(ime.surround, "é漢"));
	zwp_input_method_v2_destroy(duplicate);
	zwp_text_input_v3_set_surrounding_text(t, "wrong", -1, 3);
	zwp_text_input_v3_set_surrounding_text(t, "\xff", 0, 0);
	zwp_text_input_v3_set_surrounding_text(t, "é", 1, 2);
	zwp_text_input_v3_commit(t);
	sync_peer(&f, &app);
	sync_peer(&f, &ime);
	assert(ime.methods_done == 2 && !strcmp(ime.surround, "é漢"));
	edit_text(im, 1);
	sync_peer(&f, &ime);
	sync_peer(&f, &app);
	assert(app.edits == 1 && app.serial == 2 && !strcmp(app.text, "漢字"));
	assert(app.removed == 2);

	struct zwp_input_method_keyboard_grab_v2 *g = zwp_input_method_v2_grab_keyboard(im);
	struct zwp_input_method_keyboard_grab_v2 *extra = zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(g, &grab_events, &ime);
	zwp_input_method_keyboard_grab_v2_release(extra);
	sync_peer(&f, &ime);
	assert(ime.keymaps == 1 && ime.repeats == 1 && ime.modifiers == 1);
	assert(!tp_wire_seat_key(f.seat, 10, KEY_A, true));
	sync_peer(&f, &ime);
	assert(ime.keys == 1);
	struct zwp_virtual_keyboard_v1 *vk = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(ime.vk, ime.wire.seat);
	int mapfd = memfd_create("keymap", MFD_CLOEXEC);
	assert(mapfd >= 0 && ftruncate(mapfd, 128) == 0);
	zwp_virtual_keyboard_v1_keymap(vk, 1, mapfd, 128);
	close(mapfd);
	copy_with_returned_key(&f, &app, &ime, vk);
	zwp_virtual_keyboard_v1_destroy(vk);
	sync_peer(&f, &ime);
	assert(ime.keys == 1);
	zwp_input_method_keyboard_grab_v2_release(g);
	sync_peer(&f, &ime);
	assert(!tp_wire_seat_key(f.seat, 11, KEY_A, false));

	ime.surface = wl_compositor_create_surface(ime.wire.compositor);
	struct zwp_input_popup_surface_v2 *popup =
		zwp_input_method_v2_get_input_popup_surface(im, ime.surface);
	zwp_input_popup_surface_v2_add_listener(popup, &popup_events, &ime);
	tp_wire_ime_geometry(focus, 0, 0, &(struct tp_wire_shell_box){0, 0, 100, 100});
	int fd = memfd_create("ime-popup", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 1600) == 0);
	struct wl_shm_pool *pool = wl_shm_create_pool(ime.shm, fd, 1600);
	close(fd);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, 20, 20, 80, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	wl_surface_attach(ime.surface, buffer, 0, 0);
	wl_surface_commit(ime.surface);
	sync_peer(&f, &ime);
	assert(f.shown == 1 && f.popup.x == 80 && f.popup.y == 70);
	assert(ime.rectangles == 1 && ime.rect.x == 10 && ime.rect.y == 20);
	wl_surface_commit(ime.surface);
	sync_peer(&f, &ime);
	assert(f.shown == 1 && ime.rectangles == 1);

	enable_text(t);
	sync_peer(&f, &app);
	sync_peer(&f, &ime);
	assert(ime.activates == 2 && ime.deactivates == 1 && ime.methods_done == 4);
	edit_text(im, 2);
	sync_peer(&f, &ime);
	sync_peer(&f, &app);
	assert(app.edits == 1);
	struct wl_surface *other = wl_compositor_create_surface(app.wire.compositor);
	sync_peer(&f, &app);
	tp_wire_seat_keyboard_focus(f.seat, f.last);
	sync_peer(&f, &app);
	assert(app.enters == 2 && app.leaves == 1);
	enable_text(t);
	sync_peer(&f, &app);
	sync_peer(&f, &ime);
	g = zwp_input_method_v2_grab_keyboard(im);
	zwp_input_method_keyboard_grab_v2_add_listener(g, &grab_events, &ime);
	sync_peer(&f, &ime);
	assert(!tp_wire_seat_key(f.seat, 12, KEY_A, true));
	assert(tp_wire_seat_capabilities(f.seat, 0));
	sync_peer(&f, &ime);
	assert(ime.keys == 3); /* Press and synthetic release. */
	assert(tp_wire_seat_capabilities(f.seat, TP_WIRE_KEYBOARD));
	assert(!tp_wire_seat_key(f.seat, 13, KEY_A, true));
	assert(!tp_wire_seat_key(f.seat, 14, KEY_A, false));
	sync_peer(&f, &ime);
	assert(ime.keys == 5); /* A replacement keyboard needs no old release. */
	tp_wire_seat_keyboard_focus(f.seat, f.last);
	sync_peer(&f, &app);
	enable_text(t);
	sync_peer(&f, &app);
	sync_peer(&f, &ime);

	unsigned deactivates = ime.deactivates;
	struct ext_session_lock_v1 *lock = ext_session_lock_manager_v1_lock(locker.lock_manager);
	sync_peer(&f, &locker);
	sync_peer(&f, &ime);
	assert(ime.deactivates == deactivates + 1);
	tp_wire_seat_key(f.seat, 12, KEY_A, true);
	tp_wire_seat_key(f.seat, 13, KEY_A, false);
	edit_text(im, ime.methods_done);
	sync_peer(&f, &ime);
	sync_peer(&f, &app);
	assert(ime.keys == 5 && app.edits == 1 && app.leaves == 3);
	assert(tp_wire_seat_capabilities(f.seat, 0));

	zwp_input_method_v2_destroy(im);
	sync_peer(&f, &ime);
	zwp_input_method_keyboard_grab_v2_release(g);
	zwp_input_popup_surface_v2_destroy(popup);
	wl_buffer_destroy(buffer);
	ext_session_lock_v1_unlock_and_destroy(lock);
	sync_peer(&f, &locker);
	assert(tp_wire_seat_capabilities(f.seat, TP_WIRE_KEYBOARD));
	tp_wire_seat_keyboard_focus(f.seat, focus);
	sync_peer(&f, &app);
	enable_text(t);
	sync_peer(&f, &app);
	ime.methods_done = 0;
	test_direct_insert(&f, &app, &ime, &locker, t, focus, f.last);
	disconnect_peer(&ime);
	disconnect_peer(&locker);
	zwp_text_input_v3_destroy(t);
	wl_surface_destroy(other);
	disconnect_peer(&app);
	tp_wire_display_destroy(f.display);
	tam_loop_free(f.loop);
	puts("wire IME passed");
	return 0;
}
