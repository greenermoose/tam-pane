/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "ime_internal.h"
#include "data_internal.h"
#include "lock_idle_internal.h"
#include "tam-pane/wire/virtual-keyboard-unstable-v1.h"
#include "tam-pane/wire/input-method-unstable-v2.h"
#include "tam-pane/wire/text-input-unstable-v3.h"
#include <stdlib.h>
#include <string.h>
#include <tam_uni.h>

struct text_state {
	char *text;
	int32_t cursor, anchor;
	uint32_t hint, purpose, cause;
	struct tp_wire_shell_box rect;
	bool content, rectangle;
};

struct tp_wire_text_input {
	struct tp_wire_text_input *next, **prev;
	struct tp_wire_client *client;
	uint32_t id, commits;
	bool change_enable, enable;
	struct text_state pending, current;
};

struct tp_wire_ime_grab {
	struct tp_wire_ime *ime;
	struct tp_wire_display *display;
};

static void clear_state(struct text_state *s) {
	free(s->text);
	*s = (struct text_state){0};
}

static void clear_edits(struct tp_wire_ime *ime) {
	free(ime->preedit);
	free(ime->insert);
	ime->preedit = ime->insert = NULL;
	ime->begin = ime->end = 0;
	ime->before = ime->after = 0;
}

static bool method_event(struct tp_wire_ime *ime, unsigned op,
	const union tam_wire_arg *args, size_t n) {
	return tp_wire_event(ime->method, ime->method_id, op, args, n);
}

static void method_done(struct tp_wire_ime *ime) {
	if (method_event(ime, 5, NULL, 0))
		++ime->done;
}

static void text_done(struct tp_wire_text_input *t) {
	tp_wire_event(t->client, t->id, 5, &(union tam_wire_arg){.u = t->commits}, 1);
}

static void stop_context(struct tp_wire_ime *ime) {
	clear_edits(ime);
	ime->preedit_active = false;
	if (ime->activation && ime->method) {
		method_event(ime, 1, NULL, 0);
		method_done(ime);
	}
	ime->activation = 0;
	tp_wire_ime_popup_update(ime);
}

static void send_state(struct tp_wire_ime *ime, uint32_t cause, bool activate) {
	const struct text_state *s = &ime->enabled->current;
	if (activate) {
		clear_edits(ime);
		method_event(ime, 0, NULL, 0);
	}
	if (s->text) {
		union tam_wire_arg args[] = {{.s = s->text}, {.u = s->cursor}, {.u = s->anchor}};
		method_event(ime, 2, args, 3);
	}
	method_event(ime, 3, &(union tam_wire_arg){.u = cause}, 1);
	if (s->content) {
		union tam_wire_arg args[] = {{.u = s->hint}, {.u = s->purpose}};
		method_event(ime, 4, args, 2);
	}
	method_done(ime);
	if (activate)
		ime->activation = ime->done;
	tp_wire_ime_popup_update(ime);
}

static void reset_text(struct tp_wire_text_input *t) {
	clear_state(&t->current);
	clear_state(&t->pending);
	t->change_enable = t->enable = false;
}

void tp_wire_ime_focus(struct tp_wire_display *d, struct tp_wire_surface *focus, bool leave) {
	struct tp_wire_ime *ime = d->ime;
	if (!ime || ime->stopping)
		return;
	if (tp_wire_session_locked(d))
		focus = NULL;
	if (focus == ime->focus)
		return;
	struct tp_wire_surface *old = ime->focus;
	stop_context(ime);
	ime->enabled = NULL;
	ime->cursor_set = ime->have_bounds = false;
	ime->focus = focus;
	if (old) {
		for (struct tp_wire_text_input *t = old->client->text_inputs; t; t = t->next) {
			if (leave)
				tp_wire_event(t->client, t->id, 1, &(union tam_wire_arg){.o = old->id}, 1);
			reset_text(t);
		}
	}
	if (focus) {
		for (struct tp_wire_text_input *t = focus->client->text_inputs; t; t = t->next) {
			reset_text(t);
			tp_wire_event(t->client, t->id, 0, &(union tam_wire_arg){.o = focus->id}, 1);
		}
	}
}

void tp_wire_ime_lock(struct tp_wire_display *d) {
	if (!d->ime)
		return;
	tp_wire_ime_focus(d, NULL, true);
	/* Keep the protocol object, while removing its input routing. */
	tp_wire_seat_ime_changed(d, false);
}

static bool offset_valid(const char *s, size_t len, int32_t offset) {
	return offset >= 0 && (size_t)offset <= len &&
		((size_t)offset == len || ((unsigned char)s[offset] & 0xc0) != 0x80);
}

static bool text_valid(const char *s, size_t len) {
	return len <= 4000 && tam_utf8_valid(s, len);
}

static bool save_string(struct tp_wire_client *c, char **slot, const char *s) {
	char *copy = strdup(s);
	if (!copy) {
		tp_wire_nomem(c);
		return false;
	}
	free(*slot);
	*slot = copy;
	return true;
}

static void text_commit(struct tp_wire_ime *ime, struct tp_wire_text_input *t) {
	struct text_state *p = &t->pending, *s = &t->current;
	bool reset = t->change_enable;
	if (reset && (!t->enable || (ime->enabled && ime->enabled != t))) {
		if (ime->enabled == t) {
			stop_context(ime);
			ime->enabled = NULL;
			ime->cursor_set = false;
			text_done(t);
		}
		reset_text(t);
		return;
	}
	if (reset) {
		stop_context(ime);
		clear_state(s);
		ime->enabled = t;
	}
	if (ime->enabled != t) {
		clear_state(p);
		return;
	}
	if (p->text) {
		free(s->text);
		s->text = p->text;
		p->text = NULL;
		s->cursor = p->cursor;
		s->anchor = p->anchor;
	}
	if (p->content) {
		s->content = true;
		s->hint = p->hint;
		s->purpose = p->purpose;
	}
	if (p->rectangle) {
		s->rectangle = true;
		s->rect = p->rect;
	}
	ime->cursor_set = s->rectangle;
	ime->cursor = s->rect;
	if (ime->method)
		send_state(ime, p->cause, reset || !ime->activation);
	if (reset)
		text_done(t);
	clear_state(p);
	t->change_enable = false;
}

static void text_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_text_input *t = data;
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_ime *ime = c->display->ime;
	if (r->opcode == 7)
		++t->commits;
	if (!ime->focus || ime->focus->client != c)
		return;
	const union tam_wire_arg *a = r->args;
	struct text_state *p = &t->pending;
	switch (r->opcode) {
	case 1:
	case 2:
		clear_state(p);
		t->change_enable = true;
		t->enable = r->opcode == 1;
		break;
	case 3: {
		size_t len = strlen(a[0].s);
		if (text_valid(a[0].s, len) && offset_valid(a[0].s, len, a[1].i) &&
			offset_valid(a[0].s, len, a[2].i) && save_string(c, &p->text, a[0].s)) {
			p->cursor = a[1].i;
			p->anchor = a[2].i;
		}
		break;
	}
	case 4:
		if (a[0].u <= 1)
			p->cause = a[0].u;
		break;
	case 5:
		p->hint = a[0].u;
		p->purpose = a[1].u;
		p->content = true;
		break;
	case 6:
		if (a[2].i >= 0 && a[3].i >= 0) {
			p->rect = (struct tp_wire_shell_box){a[0].i, a[1].i, a[2].i, a[3].i};
			p->rectangle = true;
		}
		break;
	case 7:
		text_commit(ime, t);
		break;
	}
}

static void text_destroy(void *data) {
	struct tp_wire_text_input *t = data;
	struct tp_wire_ime *ime = t->client->display->ime;
	if (ime->enabled == t) {
		stop_context(ime);
		ime->enabled = NULL;
		ime->cursor_set = false;
	}
	*t->prev = t->next;
	if (t->next)
		t->next->prev = t->prev;
	reset_text(t);
	free(t);
}

static const struct tp_wire_handlers text_handlers = {
	.request = text_request, .destroy = text_destroy,
};

static void text_manager(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 0) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!tp_wire_seat_has_resource(c, r->args[1].o)) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid text-input seat");
		return;
	}
	struct tp_wire_text_input *t = calloc(1, sizeof(*t));
	if (!t) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, r->args[0].n, &text_handlers, t)) {
		free(t);
		return;
	}
	t->client = c;
	t->id = r->args[0].n;
	t->prev = &c->text_inputs;
	t->next = c->text_inputs;
	if (t->next)
		t->next->prev = &t->next;
	c->text_inputs = t;
	struct tp_wire_surface *focus = c->display->ime->focus;
	if (focus && focus->client == c)
		tp_wire_event(c, t->id, 0, &(union tam_wire_arg){.o = focus->id}, 1);
}

static void grab_detach(struct tp_wire_ime_grab *grab) {
	if (!grab->ime)
		return;
	grab->ime->grab = NULL;
	grab->ime->grab_client = NULL;
	grab->ime->grab_id = 0;
	grab->ime = NULL;
	tp_wire_seat_ime_changed(grab->display, true);
}

static void grab_destroy(void *data) {
	struct tp_wire_ime_grab *grab = data;
	if (grab) {
		grab_detach(grab);
		free(grab);
	}
}

static const struct tp_wire_handlers grab_handlers = {
	.request = tp_wire_destroy_request, .destroy = grab_destroy,
};

static void create_grab(struct tp_wire_ime *ime, struct tp_wire_client *c, uint32_t id) {
	if (!ime || ime->grab) {
		tp_wire_bind_child(c, id, &grab_handlers, NULL);
		return;
	}
	struct tp_wire_ime_grab *grab = calloc(1, sizeof(*grab));
	if (!grab) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &grab_handlers, grab)) {
		free(grab);
		return;
	}
	*grab = (struct tp_wire_ime_grab){.ime = ime, .display = c->display};
	ime->grab = grab;
	ime->grab_client = c;
	ime->grab_id = id;
	tp_wire_ime_sync_grab(c->display);
}

static void apply_edits(struct tp_wire_ime *ime, uint32_t serial) {
	uint32_t age = (uint32_t)ime->done - serial;
	if (!ime->activation || age >= UINT32_C(0x80000000) ||
		age > ime->done - ime->activation)
		return;
	struct tp_wire_text_input *t = ime->enabled;
	if (ime->before || ime->after) {
		union tam_wire_arg args[] = {{.u = ime->before}, {.u = ime->after}};
		tp_wire_event(t->client, t->id, 4, args, 2);
	}
	if (ime->insert)
		tp_wire_event(t->client, t->id, 3, &(union tam_wire_arg){.s = ime->insert}, 1);
	union tam_wire_arg args[] = {{.s = ime->preedit}, {.i = ime->begin}, {.i = ime->end}};
	tp_wire_event(t->client, t->id, 2, args, 3);
	ime->preedit_active = ime->preedit && ime->preedit[0] != '\0';
	text_done(t);
}

static void method_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_ime *ime = data;
	const union tam_wire_arg *a = r->args;
	switch (r->opcode) {
	case 4:
		tp_wire_ime_popup_create(ime, c, r->object_id, a[0].n, a[1].o);
		return;
	case 5:
		create_grab(ime, c, a[0].n);
		return;
	case 6:
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!ime || !ime->activation)
		return;
	switch (r->opcode) {
	case 0:
		if (text_valid(a[0].s, strlen(a[0].s)))
			save_string(c, &ime->insert, a[0].s);
		break;
	case 1: {
		size_t len = strlen(a[0].s);
		if (text_valid(a[0].s, len) && ((a[1].i == -1 && a[2].i == -1) ||
			(offset_valid(a[0].s, len, a[1].i) && offset_valid(a[0].s, len, a[2].i))) &&
			save_string(c, &ime->preedit, a[0].s)) {
			ime->begin = a[1].i;
			ime->end = a[2].i;
		}
		break;
	}
	case 2:
		ime->before = a[0].u;
		ime->after = a[1].u;
		break;
	case 3:
		apply_edits(ime, a[0].u);
		clear_edits(ime);
		break;
	}
}

static void method_destroy(void *data) {
	struct tp_wire_ime *ime = data;
	if (!ime)
		return;
	if (ime->activation && !ime->stopping) {
		struct tp_wire_text_input *t = ime->enabled;
		const union tam_wire_arg empty[3] = {0};
		tp_wire_event(t->client, t->id, 2, empty, 3);
		text_done(t);
	}
	ime->method = NULL;
	ime->activation = ime->done = 0;
	ime->preedit_active = false;
	clear_edits(ime);
	if (ime->grab)
		grab_detach(ime->grab);
	tp_wire_ime_popup_detach_all(ime);
}

static const struct tp_wire_handlers method_handlers = {
	.request = method_request, .destroy = method_destroy,
};

static void method_manager(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!tp_wire_seat_has_resource(c, r->args[0].o)) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid input-method seat");
		return;
	}
	struct tp_wire_ime *ime = c->display->ime;
	uint32_t id = r->args[1].n;
	if (!tp_wire_bind_child(c, id, &method_handlers, ime->method ? NULL : ime))
		return;
	if (ime->method) {
		tp_wire_event(c, id, 6, NULL, 0);
		return;
	}
	ime->method = c;
	ime->method_id = id;
	if (ime->enabled)
		send_state(ime, 0, true);
}

static const struct tp_wire_handlers text_manager_handlers = {.request = text_manager};
static void virtual_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	bool *mapped = data;
	if (r->opcode == 3) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (!mapped)
		return;
	if (r->opcode == 0) {
		/* Return evdev codes on the existing seat keymap. Never install a
		 * client-supplied keymap on the physical seat. */
		*mapped = r->args[0].u == 1 && r->args[2].u > 0;
		return;
	}
	if (!*mapped) {
		tp_wire_error(c, r->object_id, 0, "virtual keyboard needs a keymap");
		return;
	}
	tp_wire_return_key(c, r);
}

static const struct tp_wire_handlers virtual_handlers = {
	.request = virtual_request, .destroy = free,
};

static void virtual_manager(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	if (!tp_wire_seat_has_resource(c, r->args[0].o)) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid virtual keyboard seat");
		return;
	}
	bool *mapped = calloc(1, sizeof(*mapped));
	if (!tp_wire_bind_child(c, r->args[1].n, &virtual_handlers, mapped))
		free(mapped);
}

static const struct tp_wire_handlers virtual_manager_handlers = {.request = virtual_manager};

static const struct tp_wire_handlers method_manager_handlers = {.request = method_manager};

static void bind_manager(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	tp_wire_bind_child(c, id, data, NULL);
}

bool tp_wire_ime_enable(struct tp_wire_display *d, const struct tp_wire_ime_options *opts) {
	if (!d || !d->seat || !d->surface_server || d->ime || d->clients || d->socket.fd >= 0)
		return false;
	struct tp_wire_ime *ime = calloc(1, sizeof(*ime));
	if (!ime)
		return false;
	if (opts)
		ime->options = *opts;
	uint32_t text = tp_wire_global_add(d, &tam_wire_zwp_text_input_manager_v3_interface,
		1, bind_manager, (void *)&text_manager_handlers, NULL);
	uint32_t vk = tp_wire_global_add(d, &tam_wire_zwp_virtual_keyboard_manager_v1_interface,
		1, bind_manager, (void *)&virtual_manager_handlers, NULL);
	if (!text || !vk || !tp_wire_global_add(d, &tam_wire_zwp_input_method_manager_v2_interface,
		1, bind_manager, (void *)&method_manager_handlers, NULL)) {
		if (vk)
			tp_wire_global_remove(d, vk);
		if (text)
			tp_wire_global_remove(d, text);
		free(ime);
		return false;
	}
	d->ime = ime;
	return true;
}

const char *tp_wire_ime_insert_result_name(enum tp_wire_ime_insert_result r) {
	switch (r) {
	case TP_WIRE_IME_INSERTED:
		return "inserted";
	case TP_WIRE_IME_NO_EDITOR:
		return "no-editor";
	case TP_WIRE_IME_NO_FOCUS:
		return "no-focus";
	case TP_WIRE_IME_INVALID:
		return "invalid";
	case TP_WIRE_IME_SENSITIVE:
		return "sensitive";
	case TP_WIRE_IME_TERMINAL_MULTILINE:
		return "terminal-multiline";
	case TP_WIRE_IME_FOCUS_CHANGED:
		return "focus-changed";
	case TP_WIRE_IME_COMPOSING:
		return "composing";
	case TP_WIRE_IME_LOCKED:
		return "locked";
	}
	return "no-editor";
}

enum tp_wire_ime_insert_result tp_wire_ime_insert_ex(struct tp_wire_display *d,
	const struct tp_wire_surface *expected_focus, const char *text, size_t len,
	bool allow_terminal_multiline) {
	if (!d)
		return TP_WIRE_IME_NO_FOCUS;
	if (tp_wire_session_locked(d))
		return TP_WIRE_IME_LOCKED;
	if (len > 0 && (!text || len > TP_WIRE_IME_INSERT_MAX || !tam_utf8_valid(text, len)))
		return TP_WIRE_IME_INVALID;
	struct tp_wire_ime *ime = d->ime;
	if (expected_focus && (!ime || ime->focus != expected_focus))
		return TP_WIRE_IME_FOCUS_CHANGED;
	if (!ime || !ime->focus)
		return TP_WIRE_IME_NO_FOCUS;
	if (!ime->enabled || ime->enabled->client != ime->focus->client)
		return TP_WIRE_IME_NO_EDITOR;
	struct tp_wire_text_input *t = ime->enabled;
	const struct text_state *s = &t->current;
	/* zwp_text_input_v3: hidden_text=0x40, sensitive_data=0x80,
	 * password=8, pin=9. */
	if ((s->hint & (0x40u | 0x80u)) != 0 || s->purpose == 8u || s->purpose == 9u)
		return TP_WIRE_IME_SENSITIVE;
	if (ime->preedit_active || (ime->preedit && ime->preedit[0] != '\0'))
		return TP_WIRE_IME_COMPOSING;
	/* zwp_text_input_v3: content_purpose terminal=13. */
	if (!allow_terminal_multiline && s->purpose == 13u && len > 0 &&
		(memchr(text, '\n', len) != NULL || memchr(text, '\r', len) != NULL))
		return TP_WIRE_IME_TERMINAL_MULTILINE;
	if (len == 0)
		return TP_WIRE_IME_INSERTED;

	char piece[TP_WIRE_IME_PIECE_MAX + 1];
	size_t off = 0;
	while (off < len) {
		size_t chunk = len - off;
		if (chunk > TP_WIRE_IME_PIECE_MAX) {
			chunk = TP_WIRE_IME_PIECE_MAX;
			while (chunk > 0 && ((unsigned char)text[off + chunk] & 0xc0u) == 0x80u)
				chunk--;
		}
		memcpy(piece, text + off, chunk);
		piece[chunk] = '\0';
		tp_wire_event(t->client, t->id, 3, &(union tam_wire_arg){.s = piece}, 1);
		text_done(t);
		off += chunk;
	}
	return TP_WIRE_IME_INSERTED;
}

enum tp_wire_ime_insert_result tp_wire_ime_insert(struct tp_wire_display *d,
	const struct tp_wire_surface *expected_focus, const char *text, size_t len) {
	return tp_wire_ime_insert_ex(d, expected_focus, text, len, false);
}
