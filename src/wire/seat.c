/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "ime_internal.h"
#include "capture_internal.h"
#include "lock_idle_internal.h"
#include "shell_internal.h"
#include "data_internal.h"
#include <tam_wire_protocol.h>
#include <tam_wire_cursor_shape_protocol.h>
#include <tam_wire_panel_hover_protocol.h>
#include "tam-pane/wire/seat.h"
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct tp_wire_seat_resource {
	struct tp_wire_seat_resource *next, **prev;
	struct tp_wire_client *client;
	uint32_t id, version;
	bool has_frame, has_source;
};

struct axis_accumulator {
	int32_t value120;
	int64_t distance;
};

struct selection_stamp {
	uint64_t focus_generation, msec;
	uint32_t serial;
	bool pointer;
};

struct tp_wire_seat {
	struct tp_wire_display *display;
	struct tp_wire_seat_options options;
	struct tp_wire_surface *keyboard_focus, *pointer_focus;
	struct tp_wire_cursor_request cursor;
	unsigned capabilities, ever;
	uint32_t pointer_serial, grab_serial, grab_button;
	struct tp_wire_surface *drag_hit;
	int32_t drag_x, drag_y;
	uint64_t buttons[(KEY_CNT + 63) / 64], swallowed[(KEY_CNT + 63) / 64];
	unsigned button_count, stamp_next;
	struct selection_stamp stamps[32];
	uint64_t pointer_generation, keyboard_focus_generation, pointer_focus_generation;
	int32_t x, y;
	struct {
		int32_t width, height;
		struct tp_wire_shell_box before, after; /* surface-local 24.8 */
	} hover;
	int64_t hotspot_x, hotspot_y;
	struct axis_accumulator scroll[2];
	uint32_t frame_source;
	bool frame_has_source;
	int keymap_fd;
	uint32_t keymap_size, modifiers[4];
	int32_t repeat_rate, repeat_delay;
	uint64_t keys[(KEY_CNT + 63) / 64];
	bool ime_routing_disabled;
	uint64_t returned[(KEY_CNT + 63) / 64];
	uint64_t ime_keys[(KEY_CNT + 63) / 64], ime_swallowed[(KEY_CNT + 63) / 64];
};

struct shape_device {
	struct tp_wire_seat *seat;
	uint64_t generation;
};

static uint32_t next_serial(struct tp_wire_seat *s) {
	if (++s->display->serial == 0)
		++s->display->serial;
	return s->display->serial;
}

static uint64_t input_msec(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void stamp(struct tp_wire_seat *s, uint32_t serial, bool pointer) {
	if (s->display->data_device)
		s->stamps[s->stamp_next++ % 32] = (struct selection_stamp){
			.focus_generation = pointer ? s->pointer_focus_generation : s->keyboard_focus_generation,
			.msec = input_msec(), .serial = serial,
			.pointer = pointer,
		};
}

bool tp_wire_seat_selection_serial(struct tp_wire_client *c, uint32_t serial) {
	struct tp_wire_seat *s = c->display->seat;
	if (!serial)
		return false;
	uint64_t now = input_msec();
	for (unsigned i = 0; i < 32; ++i) {
		const struct selection_stamp *entry = &s->stamps[i];
		const struct tp_wire_surface *focus = entry->pointer ? s->pointer_focus : s->keyboard_focus;
		uint64_t generation = entry->pointer ? s->pointer_focus_generation : s->keyboard_focus_generation;
		if (entry->serial == serial && entry->msec && now - entry->msec <= 5000 &&
			focus && entry->focus_generation == generation && focus->client == c)
			return true;
	}
	return false;
}

static bool is_icon(struct tp_wire_surface *surface) {
	for (; surface; surface = tp_wire_surface_parent(surface))
		if (surface->role_kind == TP_SURFACE_DRAG_ICON ||
			surface->role_kind == TP_SURFACE_CURSOR)
			return true;
	return false;
}

static void resource_event(struct tp_wire_seat_resource *res, uint16_t op,
	const union tam_wire_arg *args, size_t count) {
	tp_wire_event(res->client, res->id, op, args, count);
}

static void unlink_resource(struct tp_wire_seat_resource *res) {
	if (!res->prev)
		return;
	*res->prev = res->next;
	if (res->next)
		res->next->prev = res->prev;
	res->next = NULL;
	res->prev = NULL;
}

static void destroy_resource(void *data) {
	struct tp_wire_seat_resource *res = data;
	if (res) {
		unlink_resource(res);
		free(res);
	}
}

static struct tp_wire_seat_resource *add_resource(struct tp_wire_client *c,
	uint32_t id, uint32_t version, struct tp_wire_seat_resource **list,
	const struct tp_wire_handlers *handlers) {
	if (!list) {
		tp_wire_bind_child(c, id, handlers, NULL);
		return NULL;
	}
	struct tp_wire_seat_resource *res = calloc(1, sizeof(*res));
	if (!res) {
		tp_wire_nomem(c);
		return NULL;
	}
	if (!tp_wire_bind_child(c, id, handlers, res)) {
		free(res);
		return NULL;
	}
	*res = (struct tp_wire_seat_resource){.client = c, .id = id, .version = version,
		.next = *list, .prev = list};
	if (*list)
		(*list)->prev = &res->next;
	*list = res;
	return res;
}

static struct tp_wire_seat_resource *keyboards(struct tp_wire_seat *s) {
	return s->keyboard_focus ? s->keyboard_focus->client->keyboards : NULL;
}

/* Send a key to the focused client and remember its serial. The client may
 * present that serial to set the clipboard or open a popup, so every key
 * must go through here, whether from a device or an input method. */
static uint32_t send_client_key(struct tp_wire_seat *s, uint32_t time,
	uint32_t evdev, uint32_t pressed) {
	struct tp_wire_seat_resource *res = keyboards(s);
	if (!res)
		return 0;
	uint32_t serial = next_serial(s);
	union tam_wire_arg args[] = {{.u = serial}, {.u = time}, {.u = evdev}, {.u = pressed}};
	for (; res; res = res->next)
		resource_event(res, 3, args, 4);
	stamp(s, serial, false);
	if (s->display->shell)
		tp_wire_shell_input(s->keyboard_focus, serial, evdev, false, pressed);
	return serial;
}

static struct tp_wire_seat_resource *pointers(struct tp_wire_seat *s) {
	return s->pointer_focus ? s->pointer_focus->client->pointers : NULL;
}

static void send_keymap(struct tp_wire_seat *s, struct tp_wire_seat_resource *res) {
	union tam_wire_arg map[] = {{.u = 1}, {.h = s->keymap_fd}, {.u = s->keymap_size}};
	resource_event(res, 0, map, 3);
	if (res->version >= 4) {
		union tam_wire_arg repeat[] = {{.i = s->repeat_rate}, {.i = s->repeat_delay}};
		resource_event(res, 5, repeat, 2);
	}
}

static void send_modifiers(struct tp_wire_seat *s,
	struct tp_wire_seat_resource *res, uint32_t serial) {
	union tam_wire_arg args[] = {{.u = serial}, {.u = s->modifiers[0]},
		{.u = s->modifiers[1]}, {.u = s->modifiers[2]}, {.u = s->modifiers[3]}};
	resource_event(res, 4, args, 5);
}

static bool ime_grab_active(const struct tp_wire_seat *s) {
	const struct tp_wire_ime *ime = s->display->ime;
	return !s->ime_routing_disabled && ime && ime->grab_client && !ime->grab_client->dead &&
		!ime->grab_client->fatal && (s->capabilities & TP_WIRE_KEYBOARD) &&
		!tp_wire_session_locked(s->display);
}

static void ime_event(struct tp_wire_seat *s, unsigned op,
	const union tam_wire_arg *args, size_t n) {
	struct tp_wire_ime *ime = s->display->ime;
	tp_wire_event(ime->grab_client, ime->grab_id, op, args, n);
}

static void ime_modifiers(struct tp_wire_seat *s) {
	union tam_wire_arg args[] = {{.u = next_serial(s)}, {.u = s->modifiers[0]},
		{.u = s->modifiers[1]}, {.u = s->modifiers[2]}, {.u = s->modifiers[3]}};
	ime_event(s, 2, args, 5);
}

void tp_wire_ime_sync_grab(struct tp_wire_display *d) {
	struct tp_wire_seat *s = d->seat;
	if (!s || !ime_grab_active(s))
		return;
	union tam_wire_arg map[] = {{.u = 1}, {.h = s->keymap_fd}, {.u = s->keymap_size}};
	union tam_wire_arg repeat[] = {{.i = s->repeat_rate}, {.i = s->repeat_delay}};
	ime_event(s, 0, map, 3);
	ime_event(s, 3, repeat, 2);
	ime_modifiers(s);
}

void tp_wire_seat_ime_changed(struct tp_wire_display *d, bool sync_modifiers) {
	struct tp_wire_seat *s = d->seat;
	if (!s || (d->ime && d->ime->stopping))
		return;
	struct tp_wire_ime *ime = d->ime;
	bool release = ime && ime->grab_client && !ime->grab_client->dead &&
		!ime->grab_client->fatal;
	for (size_t i = 0; i < sizeof(s->ime_keys) / sizeof(s->ime_keys[0]); ++i) {
		uint64_t keys = s->ime_keys[i];
		s->ime_swallowed[i] |= keys;
		s->ime_keys[i] = 0;
		/* A suspended grab can resume with the same resource. Stop any
		 * repeat it started using only keys already sent to that grab. */
		while (release && keys) {
			unsigned bit = __builtin_ctzll(keys);
			union tam_wire_arg args[] = {{.u = next_serial(s)}, {.u = input_msec()},
				{.u = i * 64 + bit}, {.u = 0}};
			ime_event(s, 1, args, 4);
			keys &= keys - 1;
		}
	}
	/* Retire keys forwarded before a grab ended even if the IME died. */
	for (size_t i = 0; i < sizeof(s->returned) / sizeof(*s->returned); ++i) {
		uint64_t keys = s->returned[i];
		s->returned[i] = 0;
		while (keys && !tp_wire_session_locked(d)) {
			unsigned bit = __builtin_ctzll(keys);
			send_client_key(s, input_msec(), i * 64 + bit, 0);
			keys &= keys - 1;
		}
	}
	struct tp_wire_seat_resource *res = sync_modifiers && !tp_wire_session_locked(d) ?
		keyboards(s) : NULL;
	if (res) {
		uint32_t serial = next_serial(s);
		for (; res; res = res->next)
			send_modifiers(s, res, serial);
	}
}

void tp_wire_seat_set_ime_routing(struct tp_wire_seat *s, bool enabled) {
	if (s->ime_routing_disabled != enabled)
		return;
	s->ime_routing_disabled = !enabled;
	if (enabled)
		tp_wire_ime_sync_grab(s->display);
	else
		tp_wire_seat_ime_changed(s->display, false);
}

bool tp_wire_seat_ime_owns_key(const struct tp_wire_seat *s, uint32_t evdev) {
	if (evdev >= KEY_CNT)
		return false;
	size_t index = evdev / 64;
	uint64_t bit = UINT64_C(1) << (evdev % 64);
	return ((s->ime_keys[index] | s->ime_swallowed[index]) & bit) != 0;
}

static size_t held_keys(const struct tp_wire_seat *s, uint32_t keys[KEY_CNT]) {
	size_t count = 0;
	for (size_t word = 0; word < sizeof(s->keys) / sizeof(s->keys[0]); word++) {
		uint64_t bits = s->keys[word];
		while (bits) {
			keys[count++] = word * 64 + __builtin_ctzll(bits);
			bits &= bits - 1;
		}
	}
	return count;
}

static void keyboard_enter(struct tp_wire_seat *s,
	struct tp_wire_seat_resource *res, uint32_t serial, const uint32_t *keys,
	size_t count) {
	union tam_wire_arg args[] = {{.u = serial}, {.o = s->keyboard_focus->id},
		{.a = {keys, count * sizeof(*keys)}}};
	resource_event(res, 1, args, 3);
	send_modifiers(s, res, serial);
}

static void leave(struct tp_wire_seat *s, struct tp_wire_seat_resource *res,
	struct tp_wire_surface *surface, uint16_t op, bool frame) {
	if (!res)
		return;
	union tam_wire_arg args[] = {{.u = next_serial(s)}, {.o = surface->id}};
	for (; res; res = res->next) {
		resource_event(res, op, args, 2);
		if (frame && res->version >= 5)
			resource_event(res, 5, NULL, 0);
	}
}

static void set_keyboard_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	bool notify_leave) {
	if (s->keyboard_focus == surface)
		return;
	if (notify_leave)
		leave(s, keyboards(s), s->keyboard_focus, 2, false);
	tp_wire_shell_forget_input(s->keyboard_focus, false);
	++s->keyboard_focus_generation;
	memset(s->returned, 0, sizeof(s->returned));
	s->keyboard_focus = surface;
	tp_wire_ime_focus(s->display, surface, notify_leave);
	tp_wire_shortcut_focus(s->display, surface);
	tp_wire_data_focus(s->display, surface ? surface->client : NULL);
	struct tp_wire_seat_resource *res = keyboards(s);
	if (!res)
		return;
	uint32_t keys[KEY_CNT];
	size_t count = held_keys(s, keys);
	uint32_t serial = next_serial(s);
	for (; res; res = res->next)
		keyboard_enter(s, res, serial, keys, count);
}

static bool focus_allowed(struct tp_wire_surface *surface) {
	if (tp_wire_session_locked(surface->client->display))
		return tp_wire_lock_focus_allowed(surface);
	for (; surface; surface = tp_wire_surface_parent(surface))
		if (surface->role_kind == TP_SURFACE_LOCK)
			return false;
	return true;
}

struct tp_wire_surface *tp_wire_seat_keyboard_focused(struct tp_wire_display *d) {
	return d->seat ? d->seat->keyboard_focus : NULL;
}

uint64_t tp_wire_seat_keyboard_generation(struct tp_wire_display *d) {
	return d->seat ? d->seat->keyboard_focus_generation : 0;
}

void tp_wire_seat_keyboard_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface) {
	if (surface && (!(s->capabilities & TP_WIRE_KEYBOARD) ||
		surface->client->display != s->display || is_icon(surface) ||
		surface->role_kind == TP_SURFACE_IME_POPUP || !focus_allowed(surface)))
		return;
	set_keyboard_focus(s, surface, true);
}

uint32_t tp_wire_seat_key(struct tp_wire_seat *s, uint32_t time, uint32_t evdev,
	bool pressed) {
	if (!(s->capabilities & TP_WIRE_KEYBOARD) || evdev >= KEY_CNT)
		return 0;
	uint64_t bit = UINT64_C(1) << (evdev % 64);
	size_t index = evdev / 64;
	uint64_t *word = &s->keys[index];
	if (s->ime_swallowed[index] & bit) {
		if (!pressed)
			s->ime_swallowed[index] &= ~bit;
		return 0;
	}
	bool grabbed = ime_grab_active(s);
	uint64_t *ime = &s->ime_keys[index];
	if ((*ime & bit) || (pressed && grabbed && !(*word & bit))) {
		if (!!(*ime & bit) != pressed) {
			*ime ^= bit;
			if (grabbed) {
				union tam_wire_arg args[] = {{.u = next_serial(s)}, {.u = time},
					{.u = evdev}, {.u = pressed}};
				ime_event(s, 1, args, 4);
			}
		}
		return 0;
	}
	if (!!(*word & bit) == pressed)
		return 0;
	*word ^= bit;
	return send_client_key(s, time, evdev, pressed);
}

void tp_wire_seat_modifiers(struct tp_wire_seat *s, uint32_t depressed,
	uint32_t latched, uint32_t locked, uint32_t group) {
	uint32_t modifiers[] = {depressed, latched, locked, group};
	if (!memcmp(s->modifiers, modifiers, sizeof(modifiers)))
		return;
	memcpy(s->modifiers, modifiers, sizeof(modifiers));
	if (ime_grab_active(s)) {
		ime_modifiers(s);
		return;
	}
	struct tp_wire_seat_resource *res = keyboards(s);
	if (res) {
		uint32_t serial = next_serial(s);
		for (; res; res = res->next)
			send_modifiers(s, res, serial);
	}
}

bool tp_wire_seat_keymap(struct tp_wire_seat *s, const struct tam_keymap *map,
	int32_t rate, int32_t delay) {
	size_t len;
	if (!map || rate < 0 || delay < 0 ||
		tam_keymap_to_xkb_v1(map, NULL, 0, &len, NULL) != TAM_KEYMAP_OK ||
		len >= UINT32_MAX)
		return false;
	size_t size = len + 1;
	int fd = memfd_create("tam-pane-keymap", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (fd < 0)
		return false;
	int ready = -1;
	if (ftruncate(fd, (off_t)size) == 0) {
		char *text = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (text != MAP_FAILED) {
			bool ok = tam_keymap_to_xkb_v1(map, text, size, &len, NULL) == TAM_KEYMAP_OK;
			munmap(text, size);
			if (ok && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK |
					F_SEAL_GROW | F_SEAL_SEAL) == 0) {
				char path[64];
				snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
				ready = open(path, O_RDONLY | O_CLOEXEC);
			}
		}
	}
	close(fd);
	if (ready < 0)
		return false;
	if (s->keymap_fd >= 0)
		close(s->keymap_fd);
	s->keymap_fd = ready;
	s->keymap_size = size;
	s->repeat_rate = rate;
	s->repeat_delay = delay;
	tp_wire_ime_sync_grab(s->display);
	for (struct tp_wire_client *c = s->display->clients; c; c = c->next)
		for (struct tp_wire_seat_resource *res = c->keyboards; res; res = res->next)
			send_keymap(s, res);
	struct tp_wire_seat_resource *res = keyboards(s);
	if (res) {
		uint32_t serial = next_serial(s);
		for (; res; res = res->next)
			send_modifiers(s, res, serial);
	}
	return true;
}

static int32_t clamp_fixed(int64_t value) {
	return value > INT32_MAX ? INT32_MAX : value < INT32_MIN ? INT32_MIN : (int32_t)value;
}

static void cursor_update(struct tp_wire_seat *s) {
	if (s->options.cursor)
		s->options.cursor(&s->cursor, s->options.data);
}

static void cursor_default(struct tp_wire_seat *s) {
	if (s->cursor.kind != TP_WIRE_CURSOR_DEFAULT) {
		s->cursor = (struct tp_wire_cursor_request){0};
		cursor_update(s);
	}
}

void tp_wire_seat_surface_committed(struct tp_wire_surface *surface) {
	struct tp_wire_seat *s = surface->client->display->seat;
	if (!s || s->cursor.surface != surface)
		return;
	int32_t dx = surface->current.state.dx, dy = surface->current.state.dy;
	if (__builtin_sub_overflow(s->hotspot_x, dx, &s->hotspot_x))
		s->hotspot_x = dx < 0 ? INT64_MAX : INT64_MIN;
	if (__builtin_sub_overflow(s->hotspot_y, dy, &s->hotspot_y))
		s->hotspot_y = dy < 0 ? INT64_MAX : INT64_MIN;
	s->cursor.hotspot_x = clamp_fixed(s->hotspot_x);
	s->cursor.hotspot_y = clamp_fixed(s->hotspot_y);
	cursor_update(s);
}

void tp_wire_seat_pointer_frame(struct tp_wire_seat *s) {
	for (struct tp_wire_seat_resource *res = pointers(s); res; res = res->next) {
		if (res->has_frame && res->version >= 5)
			resource_event(res, 5, NULL, 0);
		res->has_frame = res->has_source = false;
	}
	s->frame_has_source = false;
}

static void pointer_enter(struct tp_wire_seat *s, struct tp_wire_seat_resource *res) {
	union tam_wire_arg args[] = {{.u = s->pointer_serial}, {.o = s->pointer_focus->id},
		{.f = s->x}, {.f = s->y}};
	resource_event(res, 0, args, 4);
	if (res->version >= 5)
		resource_event(res, 5, NULL, 0);
}

static void set_pointer_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	int32_t x, int32_t y, bool notify_leave) {
	if (s->pointer_focus == surface)
		return;
	s->hover.width = 0;
	if (notify_leave) {
		tp_wire_seat_pointer_frame(s);
		leave(s, pointers(s), s->pointer_focus, 1, true);
	} else {
		for (struct tp_wire_seat_resource *res = pointers(s); res; res = res->next)
			res->has_frame = res->has_source = false;
	}
	s->frame_has_source = false;
	memset(s->scroll, 0, sizeof(s->scroll));
	tp_wire_shell_forget_input(s->pointer_focus, true);
	s->grab_serial = 0;
	++s->pointer_focus_generation;
	s->pointer_focus = surface;
	s->pointer_serial = surface ? next_serial(s) : 0;
	s->x = x;
	s->y = y;
	cursor_default(s);
	for (struct tp_wire_seat_resource *res = pointers(s); res; res = res->next)
		pointer_enter(s, res);
}

bool tp_wire_seat_drag_begin(struct tp_wire_surface *origin, uint32_t serial,
	uint32_t *button, int32_t *x, int32_t *y) {
	struct tp_wire_seat *s = origin->client->display->seat;
	if (!serial || serial != s->grab_serial || s->button_count != 1 ||
		s->pointer_focus != origin)
		return false;
	*button = s->grab_button;
	*x = s->x;
	*y = s->y;
	s->swallowed[*button / 64] |= UINT64_C(1) << (*button % 64);
	s->drag_hit = origin;
	s->drag_x = *x;
	s->drag_y = *y;
	set_pointer_focus(s, NULL, 0, 0, true);
	return true;
}

void tp_wire_seat_data_reset(struct tp_wire_display *d) {
	d->seat->grab_serial = 0;
	memset(d->seat->stamps, 0, sizeof(d->seat->stamps));
}

void tp_wire_seat_drag_end(struct tp_wire_display *d) {
	d->seat->drag_hit = NULL;
}

void tp_wire_seat_pointer_focus(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	int32_t x, int32_t y) {
	if (surface && (!(s->capabilities & TP_WIRE_POINTER) ||
		surface->client->display != s->display || is_icon(surface) || !focus_allowed(surface)))
		return;
	struct tp_wire_data *d = s->display->data_device;
	if (d && d->origin) {
		s->drag_hit = surface;
		s->drag_x = x;
		s->drag_y = y;
		tp_wire_drag_target(d, surface, x, y);
		return;
	}
	set_pointer_focus(s, surface, x, y, true);
}

void tp_wire_seat_motion(struct tp_wire_seat *s, uint32_t time, int32_t x, int32_t y) {
	struct tp_wire_data *d = s->display->data_device;
	if (d && d->origin) {
		s->drag_x = x;
		s->drag_y = y;
		tp_wire_drag_motion(d, time, x, y);
		return;
	}
	if (x == s->x && y == s->y)
		return;
	s->x = x;
	s->y = y;
	union tam_wire_arg args[] = {{.u = time}, {.f = x}, {.f = y}};
	for (struct tp_wire_seat_resource *res = pointers(s); res; res = res->next) {
		resource_event(res, 2, args, 3);
		res->has_frame = true;
	}
}

static bool drag_button(struct tp_wire_seat *s, uint32_t time,
	uint32_t button, bool pressed) {
	if (!(s->capabilities & TP_WIRE_POINTER) || button >= KEY_CNT)
		return true;
	uint64_t bit = UINT64_C(1) << (button % 64);
	uint64_t *held = &s->buttons[button / 64];
	uint64_t *swallowed = &s->swallowed[button / 64];
	if (!!(*held & bit) == pressed)
		return true;
	*held ^= bit;
	if (pressed)
		++s->button_count;
	else {
		--s->button_count;
		if (button == s->grab_button)
			s->grab_serial = 0;
	}
	struct tp_wire_data *d = s->display->data_device;
	if (d->origin) {
		if (pressed)
			*swallowed |= bit;
		else {
			*swallowed &= ~bit;
			struct tp_wire_surface *hit = s->drag_hit;
			tp_wire_drag_release(d, button);
			if (!d->origin)
				tp_wire_seat_pointer_focus(s, hit, s->drag_x, s->drag_y);
		}
		return true;
	}
	if (!pressed && (*swallowed & bit)) {
		*swallowed &= ~bit;
		return true;
	}
	return false;
}

bool tp_wire_seat_buttons_held(const struct tp_wire_seat *s) {
	return s && s->button_count;
}

uint32_t tp_wire_seat_button(struct tp_wire_seat *s, uint32_t time,
	uint32_t button, bool pressed) {
	s->hover.width = 0;
	if (s->display->data_device && drag_button(s, time, button, pressed))
		return 0;
	struct tp_wire_seat_resource *res = pointers(s);
	if (!res)
		return 0;
	uint32_t serial = next_serial(s);
	if (pressed && s->button_count == 1) {
		s->grab_serial = serial;
		s->grab_button = button;
	}
	stamp(s, serial, true);
	union tam_wire_arg args[] = {{.u = serial}, {.u = time}, {.u = button}, {.u = pressed}};
	for (; res; res = res->next) {
		resource_event(res, 3, args, 4);
		res->has_frame = true;
	}
	if (s->display->shell)
		tp_wire_shell_input(s->pointer_focus, serial, button, true, pressed);
	return serial;
}

void tp_wire_seat_scroll(struct tp_wire_seat *s, const struct tp_wire_scroll *a) {
	if (s->display->data_device && s->display->data_device->origin)
		return;
	struct tp_wire_seat_resource *res = pointers(s);
	if (!res || a->axis > 1 || a->source > 3 || a->relative_direction > 1 ||
		(!a->stop && !a->distance && !a->value120))
		return;
	if (s->frame_has_source && s->frame_source != a->source)
		tp_wire_seat_pointer_frame(s);
	s->frame_has_source = true;
	s->frame_source = a->source;
	int32_t detents = 0, low_distance = 0;
	struct axis_accumulator *acc = &s->scroll[a->axis];
	if (a->stop)
		*acc = (struct axis_accumulator){0};
	else if (a->value120) {
		if (!acc->value120 || (acc->value120 < 0) != (a->value120 < 0))
			*acc = (struct axis_accumulator){0};
		int64_t total = (int64_t)acc->value120 + a->value120;
		detents = total / 120;
		acc->value120 = total % 120;
		acc->distance += a->distance;
		if (detents) {
			low_distance = clamp_fixed(acc->distance);
			acc->distance = 0;
		}
	}
	for (; res; res = res->next) {
		if ((a->stop && res->version < 5) ||
			(!a->stop && a->value120 && res->version < 8 && !detents))
			continue;
		if (res->version >= 5 && !res->has_source) {
			uint32_t source = a->source == 3 && res->version < 6 ? 0 : a->source;
			resource_event(res, 6, &(union tam_wire_arg){.u = source}, 1);
			res->has_source = true;
		}
		union tam_wire_arg axis[] = {{.u = a->time}, {.u = a->axis}, {.f = a->distance}};
		if (a->stop)
			resource_event(res, 7, axis, 2);
		else {
			if (res->version >= 9) {
				union tam_wire_arg direction[] = {{.u = a->axis}, {.u = a->relative_direction}};
				resource_event(res, 10, direction, 2);
			}
			if (a->value120) {
				union tam_wire_arg ticks[] = {{.u = a->axis}, {.i = a->value120}};
				if (res->version >= 8)
					resource_event(res, 9, ticks, 2);
				else {
					axis[2].f = low_distance;
					ticks[1].i = detents;
					if (res->version >= 5)
						resource_event(res, 8, ticks, 2);
				}
			}
			resource_event(res, 4, axis, 3);
		}
		res->has_frame = true;
	}
}

static bool cursor_serial(struct tp_wire_seat *s, struct tp_wire_client *c, uint32_t serial) {
	return s->pointer_focus && s->pointer_focus->client == c && s->pointer_serial == serial;
}

static void pointer_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_seat_resource *res = data;
	struct tp_wire_seat *s = c->display->seat;
	if (!res || !res->prev || !cursor_serial(s, c, r->args[0].u))
		return;
	uint32_t id = r->args[1].o;
	struct tp_wire_surface *surface = id ? tp_wire_surface_get(c, id) : NULL;
	if (id && (!surface || surface->window ||
		(surface->role_kind != TP_SURFACE_NO_ROLE && surface->role_kind != TP_SURFACE_CURSOR))) {
		tp_wire_error(c, r->object_id, 0, "surface has another role");
		return;
	}
	if (surface) {
		surface->role_kind = TP_SURFACE_CURSOR;
		tp_region_clear(&surface->current.input);
		surface->current.input_set = true;
		surface->current.state.input = &surface->current.input;
		if (surface == s->keyboard_focus)
			set_keyboard_focus(s, NULL, true);
		/* A surface with the cursor role cannot itself receive input. */
		if (surface == s->pointer_focus)
			set_pointer_focus(s, NULL, 0, 0, true);
	}
	s->hotspot_x = r->args[2].i;
	s->hotspot_y = r->args[3].i;
	s->cursor = (struct tp_wire_cursor_request){
		.kind = surface ? TP_WIRE_CURSOR_SURFACE : TP_WIRE_CURSOR_HIDDEN,
		.surface = surface, .hotspot_x = r->args[2].i, .hotspot_y = r->args[3].i,
	};
	cursor_update(s);
}

static const struct tp_wire_handlers pointer_handlers = {
	.request = pointer_request, .destroy = destroy_resource,
};
static const struct tp_wire_handlers keyboard_handlers = {
	.request = tp_wire_destroy_request, .destroy = destroy_resource,
};

static void seat_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 3) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_seat *s = c->display->seat;
	unsigned cap = 1u << r->opcode;
	if (!(s->ever & cap)) {
		tp_wire_error(c, r->object_id, 0, "seat never had the requested capability");
		return;
	}
	bool pointer = cap == TP_WIRE_POINTER;
	struct tp_wire_seat_resource **list = pointer ? &c->pointers : &c->keyboards;
	struct tp_wire_seat_resource *res = add_resource(c, r->args[0].n, r->object->version,
		(s->capabilities & cap) ? list : NULL, pointer ? &pointer_handlers : &keyboard_handlers);
	if (!res)
		return;
	if (pointer) {
		if (s->pointer_focus && s->pointer_focus->client == c)
			pointer_enter(s, res);
	} else {
		send_keymap(s, res);
		if (s->keyboard_focus && s->keyboard_focus->client == c) {
			uint32_t keys[KEY_CNT];
			size_t count = held_keys(s, keys);
			keyboard_enter(s, res, next_serial(s), keys, count);
		}
	}
}

static const struct tp_wire_handlers seat_handlers = {
	.request = seat_request, .destroy = destroy_resource,
};

static void seat_bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	struct tp_wire_seat *s = data;
	struct tp_wire_seat_resource *res = add_resource(c, id, version, &c->seats, &seat_handlers);
	if (!res)
		return;
	if (version >= 2)
		resource_event(res, 1, &(union tam_wire_arg){.s = s->options.name}, 1);
	resource_event(res, 0, &(union tam_wire_arg){.u = s->capabilities}, 1);
}

static void shape_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct shape_device *device = data;
	if (!device || device->generation != device->seat->pointer_generation)
		return;
	uint32_t shape = r->args[1].u;
	if (!shape || shape > (r->object->version >= 2 ? 36u : 34u)) {
		tp_wire_error(c, r->object_id, 1, "invalid cursor shape");
		return;
	}
	if (!cursor_serial(device->seat, c, r->args[0].u))
		return;
	device->seat->cursor = (struct tp_wire_cursor_request){
		.kind = TP_WIRE_CURSOR_SHAPE, .shape = shape,
	};
	cursor_update(device->seat);
}

static const struct tp_wire_handlers shape_handlers = {
	.request = shape_request, .destroy = free,
};

static void shape_manager_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_seat_resource *res = r->opcode == 1 ?
		tp_wire_resource_data(c, r->args[1].o, &pointer_handlers) : NULL;
	struct shape_device *device = NULL;
	if (res && res->prev) {
		device = malloc(sizeof(*device));
		if (!device) {
			tp_wire_nomem(c);
			return;
		}
		struct tp_wire_seat *s = c->display->seat;
		*device = (struct shape_device){s, s->pointer_generation};
	}
	if (!tp_wire_bind_child(c, r->args[0].n, &shape_handlers, device))
		free(device);
}

static const struct tp_wire_handlers shape_manager_handlers = {
	.request = shape_manager_request,
};

static void shape_manager_bind(struct tp_wire_client *c, uint32_t id, uint32_t version,
	void *data) {
	tp_wire_bind_child(c, id, &shape_manager_handlers, NULL);
}

static bool inside_surface(struct tp_wire_shell_box b, int32_t w, int32_t h) {
	return b.x >= 0 && b.y >= 0 && b.width > 0 && b.height > 0 &&
		(int64_t)b.x + b.width <= (int64_t)w * 256 &&
		(int64_t)b.y + b.height <= (int64_t)h * 256;
}

static void hover_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!r->opcode) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_seat *s = c->display->seat;
	union tam_wire_arg *a = r->args;
	if (!cursor_serial(s, c, a[1].u) || s->pointer_focus->id != a[0].o || s->button_count)
		return;
	const struct tp_wire_surface_state *st = tp_wire_surface_current(s->pointer_focus);
	s->hover.before = (struct tp_wire_shell_box){a[2].f, a[3].f, a[4].f, a[5].f};
	s->hover.after = (struct tp_wire_shell_box){a[6].f, a[7].f, a[8].f, a[9].f};
	s->hover.width = inside_surface(s->hover.before, st->width, st->height) ? st->width : 0;
	s->hover.height = st->height;
}

static const struct tp_wire_handlers hover_handlers = {.request = hover_request};

static void hover_bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	tp_wire_bind_child(c, id, &hover_handlers, NULL);
}

bool tp_wire_seat_resize_hover(struct tp_wire_seat *s, struct tp_wire_surface *surface,
	double *x, double *y) {
	if (!s || s->pointer_focus != surface || !s->hover.width)
		return false;
	const struct tp_wire_surface_state *st = tp_wire_surface_current(surface);
	bool resized = st->width != s->hover.width || st->height != s->hover.height;
	s->hover.width = 0;
	struct tp_wire_shell_box a = s->hover.before, b = s->hover.after;
	int64_t dx = (int64_t)s->x - a.x, dy = (int64_t)s->y - a.y;
	if (!resized || !inside_surface(b, st->width, st->height) ||
	    dx < 0 || dx >= a.width || dy < 0 || dy >= a.height)
		return false;
	/* Use the latest motion, even if it arrived after the resize request. */
	*x = (b.x + dx * b.width / a.width) / 256.0;
	*y = (b.y + dy * b.height / a.height) / 256.0;
	return true;
}

struct tp_wire_seat *tp_wire_seat_enable(struct tp_wire_display *d,
	const struct tp_wire_seat_options *options) {
	if (!d || d->seat || d->clients || d->socket.fd >= 0 || !options ||
		!options->name || !*options->name || strlen(options->name) > 255)
		return NULL;
	struct tp_wire_seat *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->display = d;
	s->options = *options;
	s->options.name = strdup(options->name);
	s->keymap_fd = -1;
	uint32_t manager = s->options.name ? tp_wire_global_add(d,
		&tam_wire_wp_cursor_shape_manager_v1_interface, 2, shape_manager_bind, NULL, NULL) : 0;
	uint32_t hover = manager ? tp_wire_global_add(d,
		&tam_wire_tam_panel_hover_v1_interface, 1, hover_bind, NULL, NULL) : 0;
	if (!hover || !tp_wire_global_add(d, &tam_wire_seat_interface, 9, seat_bind, s, NULL)) {
		if (hover)
			tp_wire_global_remove(d, hover);
		if (manager)
			tp_wire_global_remove(d, manager);
		free((void *)s->options.name);
		free(s);
		return NULL;
	}
	return d->seat = s;
}

bool tp_wire_seat_capabilities(struct tp_wire_seat *s, unsigned caps) {
	if ((caps & ~(TP_WIRE_POINTER | TP_WIRE_KEYBOARD)) ||
		((caps & TP_WIRE_KEYBOARD) && s->keymap_fd < 0))
		return false;
	if (caps == s->capabilities)
		return true;
	unsigned lost = s->capabilities & ~caps;
	if (lost & TP_WIRE_POINTER) {
		tp_wire_drag_cancel(s->display->data_device);
		s->grab_serial = s->button_count = 0;
		memset(s->buttons, 0, sizeof(s->buttons));
		memset(s->swallowed, 0, sizeof(s->swallowed));
		set_pointer_focus(s, NULL, 0, 0, true);
		cursor_default(s);
		s->pointer_generation++;
	}
	if (lost & TP_WIRE_KEYBOARD) {
		set_keyboard_focus(s, NULL, true);
		memset(s->keys, 0, sizeof(s->keys));
		tp_wire_seat_ime_changed(s->display, false);
		/* The device may be gone for good. A replacement can press
		 * the same key without a release from the previous device. */
		memset(s->ime_swallowed, 0, sizeof(s->ime_swallowed));
		memset(s->modifiers, 0, sizeof(s->modifiers));
	}
	unsigned gained = caps & ~s->capabilities;
	s->capabilities = caps;
	if (gained & TP_WIRE_KEYBOARD)
		tp_wire_ime_sync_grab(s->display);
	s->ever |= caps;
	for (struct tp_wire_client *c = s->display->clients; c; c = c->next) {
		if (lost & TP_WIRE_POINTER)
			while (c->pointers)
				unlink_resource(c->pointers);
		if (lost & TP_WIRE_KEYBOARD)
			while (c->keyboards)
				unlink_resource(c->keyboards);
		for (struct tp_wire_seat_resource *res = c->seats; res; res = res->next)
			resource_event(res, 0, &(union tam_wire_arg){.u = caps}, 1);
	}
	return true;
}

void tp_wire_seat_surface_destroyed(struct tp_wire_surface *surface) {
	struct tp_wire_seat *s = surface->client->display->seat;
	if (!s)
		return;
	if (surface == s->drag_hit)
		s->drag_hit = NULL;
	if (surface == s->keyboard_focus)
		set_keyboard_focus(s, NULL, false);
	if (surface == s->pointer_focus)
		set_pointer_focus(s, NULL, 0, 0, false);
	if (surface == s->cursor.surface)
		cursor_default(s);
}

void tp_wire_seat_finish(struct tp_wire_display *d) {
	struct tp_wire_seat *s = d->seat;
	if (s) {
		if (s->keymap_fd >= 0)
			close(s->keymap_fd);
		free((void *)s->options.name);
		free(s);
	}
}

bool tp_wire_seat_has_resource(struct tp_wire_client *c, uint32_t id) {
	return tp_wire_resource_data(c, id, &seat_handlers) != NULL;
}

struct tp_wire_surface *tp_wire_seat_pointer_serial(struct tp_wire_client *c,
	uint32_t serial) {
	struct tp_wire_seat *s = c->display->seat;
	if (!s || !serial || serial != s->pointer_serial ||
		!s->pointer_focus || s->pointer_focus->client != c)
		return NULL;
	return s->pointer_focus;
}

void tp_wire_seat_shell_unmap(struct tp_wire_surface *surface) {
	struct tp_wire_seat *s = surface->client->display->seat;
	if (!s)
		return;
	tp_wire_data_surface_gone(surface, true);
	for (struct tp_wire_surface *at = s->drag_hit; at; at = tp_wire_surface_parent(at))
		if (at == surface) {
			s->drag_hit = NULL;
			break;
		}
	struct tp_wire_surface *focused[] = {s->keyboard_focus, s->pointer_focus};
	for (unsigned i = 0; i < 2; ++i) {
		for (struct tp_wire_surface *at = focused[i]; at; at = tp_wire_surface_parent(at)) {
			if (at != surface)
				continue;
			if (i == 0)
				set_keyboard_focus(s, NULL, !surface->client->dead);
			else
				set_pointer_focus(s, NULL, 0, 0, !surface->client->dead);
			break;
		}
	}
}

void tp_wire_seat_lock_reset(struct tp_wire_display *d) {
	struct tp_wire_seat *s = d->seat;
	if (!s)
		return;
	set_keyboard_focus(s, NULL, true);
	set_pointer_focus(s, NULL, 0, 0, true);
	memset(s->keys, 0, sizeof(s->keys));
	memset(s->buttons, 0, sizeof(s->buttons));
	memset(s->swallowed, 0, sizeof(s->swallowed));
	memset(s->modifiers, 0, sizeof(s->modifiers));
	memset(s->stamps, 0, sizeof(s->stamps));
	memset(s->scroll, 0, sizeof(s->scroll));
	s->button_count = s->grab_button = s->grab_serial = 0;
	s->frame_has_source = false;
}

bool tp_wire_pointer_has_resource(struct tp_wire_client *c, uint32_t id) {
	struct tp_wire_seat_resource *r = tp_wire_resource_data(c, id, &pointer_handlers);
	return r && r->prev;
}

/* Never feed a returned key back into the compositor shortcut or grab path.
 * Only the focused editor can receive keys from its current input method. */
void tp_wire_return_key(struct tp_wire_client *c, const struct tam_wire_closure *r) {
	struct tp_wire_seat *s = c->display->seat;
	struct tp_wire_ime *ime = c->display->ime;
	if (!s || !ime_grab_active(s) || ime->grab_client != c || ime->method != c ||
		!ime->enabled || !ime->focus || ime->focus != s->keyboard_focus)
		return;
	if (r->opcode == 2) {
		union tam_wire_arg mods[] = {{.u = next_serial(s)}, r->args[0],
			r->args[1], r->args[2], r->args[3]};
		for (struct tp_wire_seat_resource *res = keyboards(s); res; res = res->next)
			resource_event(res, 4, mods, 5);
		return;
	}
	uint32_t key = r->args[1].u, state = r->args[2].u;
	if (key >= KEY_CNT || state > 1)
		return;
	uint64_t mask = UINT64_C(1) << (key % 64);
	uint64_t *held = &s->returned[key / 64];
	if (!!(*held & mask) == !!state)
		return;
	*held ^= mask;
	send_client_key(s, r->args[0].u, key, state);
}
