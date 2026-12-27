/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Pure IPC wire helpers and the `tam-pane msg` CLI client (no wlroots).
 */
#include "tam-pane/ipc.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/tags.h"
#include <ctype.h>
#include <errno.h>
#include <tam_sock.h>
#include <sys/time.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include <tam_parse.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static uint32_t all_subscribable_mask(void) {
	return (1u << TP_EVENT_WINDOW_OPEN) | (1u << TP_EVENT_WINDOW_CLOSE) |
		   (1u << TP_EVENT_WINDOW_FOCUS) | (1u << TP_EVENT_WINDOW_CHANGE) |
		   (1u << TP_EVENT_TAG_CHANGE) |
		   (1u << TP_EVENT_MONITOR_ADD) | (1u << TP_EVENT_MONITOR_REMOVE) |
		   (1u << TP_EVENT_MONITOR_FOCUS) | (1u << TP_EVENT_OUTPUT_POWER) |
		   (1u << TP_EVENT_KEYBOARD_LAYOUT) | (1u << TP_EVENT_CONFIG_RELOAD) |
		   (1u << TP_EVENT_CHORD_START) | (1u << TP_EVENT_CHORD_UPDATE) |
		   (1u << TP_EVENT_CHORD_END) | (1u << TP_EVENT_CHORD_CANCEL) |
		   (1u << TP_EVENT_SESSION_LOCK) | (1u << TP_EVENT_SESSION_UNLOCK) |
		   (1u << TP_EVENT_GAMMA_CHANGE) | (1u << TP_EVENT_DESKTOP_CLICK) |
		   (1u << TP_EVENT_LAYER_MOVE);
}

bool tp_ipc_socket_path(char *out, size_t out_size, const char *runtime_dir,
						const char *wayland_socket) {
	if (!out || out_size == 0 || !runtime_dir || !*runtime_dir ||
		!wayland_socket || !*wayland_socket)
		return false;
	if (strchr(wayland_socket, '/') != NULL ||
		strcmp(wayland_socket, ".") == 0 || strcmp(wayland_socket, "..") == 0)
		return false;

	size_t rlen = strlen(runtime_dir);
	while (rlen > 1 && runtime_dir[rlen - 1] == '/')
		rlen--;

	struct sockaddr_un probe;
	size_t max_len = sizeof(probe.sun_path);
	if (out_size < max_len)
		max_len = out_size;

	int n = snprintf(out, max_len, "%.*s/tam-pane/%s.sock", (int)rlen,
					 runtime_dir, wayland_socket);
	if (n < 0 || (size_t)n >= max_len) {
		out[0] = '\0';
		return false;
	}
	return true;
}

tam_str_t tp_ipc_escape_append(tam_str_t s, const char *val) {
	return tp_ipc_escape_append_capped(s, val, SIZE_MAX);
}

tam_str_t tp_ipc_escape_append_capped(tam_str_t s, const char *val,
	size_t max) {
	if (!s || !val)
		return s;
	size_t n = strnlen(val, max);
	if (val[n] != '\0') /* cut: back up to a UTF-8 lead byte */
		while (n > 0 && ((unsigned char)val[n] & 0xC0) == 0x80)
			n--;
	const unsigned char *end = (const unsigned char *)val + n;
	for (const unsigned char *p = (const unsigned char *)val; p < end; p++) {
		switch (*p) {
		case '\\':
			s = tam_str_cat_len(s, "\\\\", 2);
			break;
		case '\t':
			s = tam_str_cat_len(s, "\\t", 2);
			break;
		case '\n':
			s = tam_str_cat_len(s, "\\n", 2);
			break;
		case '\r':
			s = tam_str_cat_len(s, "\\r", 2);
			break;
		default:
			if (*p < 0x20 || *p == 0x7f) {
				char sp = ' ';
				s = tam_str_cat_len(s, &sp, 1);
			} else {
				s = tam_str_cat_len(s, (const char *)p, 1);
			}
			break;
		}
		if (!s)
			return NULL;
	}
	return s;
}

tam_str_t tp_ipc_format_event(tam_str_t s, const struct tp_event *ev) {
	if (!s || !ev)
		return s;
	const char *name = tp_event_kind_name(ev->kind);
	if (!name)
		return s;

	switch (ev->kind) {
	case TP_EVENT_WINDOW_OPEN:
	case TP_EVENT_WINDOW_CLOSE:
	case TP_EVENT_WINDOW_CHANGE:
	case TP_EVENT_WINDOW_FOCUS:
		s = tam_str_cat_printf(s, "event\t%s\tmonitor=", name);
		s = tp_ipc_escape_append(s, ev->window.monitor);
		s = tam_str_cat_printf(
			s,
			"\ttags=%u\tfocused=%d\tfloating=%d\tfullscreen=%d"
			"\tx=%d\ty=%d\tw=%d\th=%d\tapp_id=",
			ev->window.tags, ev->window.focused ? 1 : 0,
			ev->window.floating ? 1 : 0, ev->window.fullscreen ? 1 : 0,
			ev->window.geom.x, ev->window.geom.y, ev->window.geom.w,
			ev->window.geom.h);
		s = tp_ipc_escape_append(s, ev->window.app_id);
		s = tam_str_cat(s, "\ttitle=");
		s = tp_ipc_escape_append(s, ev->window.title);
		s = tam_str_cat_len(s, "\n", 1);
		return s;
	case TP_EVENT_TAG_CHANGE:
		s = tam_str_cat(s, "event\ttag.change\tmonitor=");
		s = tp_ipc_escape_append(s, ev->tag.monitor);
		s = tam_str_cat_printf(s, "\ttags=%u\tprev_tags=%u\n", ev->tag.tags,
							   ev->tag.prev_tags);
		return s;
	case TP_EVENT_MONITOR_ADD:
	case TP_EVENT_MONITOR_REMOVE:
		s = tam_str_cat_printf(s, "event\t%s\tname=", name);
		s = tp_ipc_escape_append(s, ev->monitor.name);
		s = tam_str_cat_printf(s, "\tx=%d\ty=%d\tw=%d\th=%d\tscale=%.2f\n",
							   ev->monitor.area.x, ev->monitor.area.y,
							   ev->monitor.area.w, ev->monitor.area.h,
							   ev->monitor.scale);
		return s;
	case TP_EVENT_MONITOR_FOCUS:
		s = tam_str_cat(s, "event\tmonitor.focus\tmonitor=");
		s = tp_ipc_escape_append(s, ev->monitor.name);
		return tam_str_cat_len(s, "\n", 1);
	case TP_EVENT_OUTPUT_POWER:
		s = tam_str_cat(s, "event\toutput.power\tmonitor=");
		s = tp_ipc_escape_append(s, ev->output_power.monitor);
		return tam_str_cat_printf(s, "\tdpms=%d\n",
								  ev->output_power.dpms ? 1 : 0);
	case TP_EVENT_KEYBOARD_LAYOUT:
		s = tam_str_cat(s, "event\tkeyboard.layout\tname=");
		s = tp_ipc_escape_append(s, ev->keyboard.name);
		s = tam_str_cat(s, "\tactive_keymap=");
		s = tp_ipc_escape_append(s, ev->keyboard.active_keymap);
		return tam_str_cat_printf(s, "\tactive_layout_index=%u\n",
								  ev->keyboard.active_layout_index);
	case TP_EVENT_CONFIG_RELOAD:
		return tam_str_cat(s, "event\tconfig.reload\n");
	case TP_EVENT_CHORD_START:
	case TP_EVENT_CHORD_UPDATE:
	case TP_EVENT_CHORD_END:
	case TP_EVENT_CHORD_CANCEL:
		s = tam_str_cat_printf(s, "event\t%s\tmode=", name);
		s = tp_ipc_escape_append(s, ev->chord.mode);
		s = tam_str_cat(s, "\tchord=");
		s = tp_ipc_escape_append(s, ev->chord.chord);
		s = tam_str_cat(s, "\tfilter=");
		s = tp_ipc_escape_append(s, ev->chord.filter);
		s = tam_str_cat_printf(s, "\tmatches=%zu\tselected=%zu\tresult=",
							   ev->chord.matches, ev->chord.selected);
		s = tp_ipc_escape_append(s, ev->chord.result);
		s = tam_str_cat(s, "\taction=");
		s = tp_ipc_escape_append(s, ev->chord.action);
		s = tam_str_cat(s, "\tsequence=");
		s = tp_ipc_escape_append(s, ev->chord.sequence);
		s = tam_str_cat(s, "\tnext=");
		s = tp_ipc_escape_append(s, ev->chord.next);
		return tam_str_cat_len(s, "\n", 1);
	case TP_EVENT_SESSION_LOCK:
	case TP_EVENT_SESSION_UNLOCK:
		return tam_str_cat_printf(s, "event\t%s\tlocked=%d\n", name,
								  ev->session_lock.locked ? 1 : 0);
	case TP_EVENT_GAMMA_CHANGE:
		return tam_str_cat_printf(s, "event\tgamma.change\ttemperature=%u\tenabled=%d\n",
								  ev->gamma.temperature,
								  ev->gamma.enabled ? 1 : 0);
	case TP_EVENT_DESKTOP_CLICK:
		s = tam_str_cat(s, "event\tdesktop.click\tmonitor=");
		s = tp_ipc_escape_append(s, ev->desktop_click.monitor);
		return tam_str_cat_printf(s, "\tx=%d\ty=%d\n",
								  ev->desktop_click.x, ev->desktop_click.y);
	case TP_EVENT_LAYER_MOVE:
		s = tam_str_cat(s, "event\tlayer.move\tname=");
		s = tp_ipc_escape_append(s, ev->layer_move.name);
		s = tam_str_cat(s, "\tmonitor=");
		s = tp_ipc_escape_append(s, ev->layer_move.monitor);
		return tam_str_cat_printf(s, "\tedge=%s\n",
								  ev->layer_move.bottom ? "bottom" : "top");
	case TP_EVENT_STARTUP:
		return tam_str_cat(s, "event\tstartup\n");
	case TP_EVENT_COUNT:
		break;
	}
	return s;
}

static const char *skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t'))
		p++;
	return p;
}

static bool next_token(const char **cursor, char *buf, size_t buf_size) {
	const char *p = skip_ws(*cursor);
	if (!p || !*p) {
		*cursor = p;
		return false;
	}
	const char *start = p;
	while (*p && *p != ' ' && *p != '\t')
		p++;
	size_t len = (size_t)(p - start);
	if (len >= buf_size)
		return false;
	memcpy(buf, start, len);
	buf[len] = '\0';
	*cursor = p;
	return true;
}

static bool has_extra_tokens(const char *cursor) {
	const char *p = skip_ws(cursor);
	return p && *p != '\0';
}

/* An optional argument: 1 when read, 0 when none is left, -1 when one is
 * there but too long for buf. Too long is an error, never "absent" (B34):
 * "dispatch close <long id>" must not close the focused window. */
static int opt_token(const char **cursor, char *buf, size_t buf_size) {
	if (next_token(cursor, buf, buf_size))
		return 1;
	return has_extra_tokens(*cursor) ? -1 : 0;
}

static bool arg_too_long(char *err, size_t err_size) {
	if (err && err_size > 0)
		snprintf(err, err_size, "argument too long");
	return false;
}

bool tp_ipc_parse_subscribe(const char *args, uint32_t *out_mask, char *err,
							size_t err_size) {
	if (!out_mask)
		return false;
	const char *p = skip_ws(args ? args : "");
	if (!*p) {
		*out_mask = all_subscribable_mask();
		return true;
	}

	uint32_t mask = 0;
	char tok[64];
	while (next_token(&p, tok, sizeof(tok))) {
		if (strcmp(tok, "all") == 0) {
			mask |= all_subscribable_mask();
			continue;
		}
		if (strcmp(tok, "chord") == 0) {
			mask |= (1u << TP_EVENT_CHORD_START) |
					(1u << TP_EVENT_CHORD_UPDATE) |
					(1u << TP_EVENT_CHORD_END) | (1u << TP_EVENT_CHORD_CANCEL);
			continue;
		}
		enum tp_event_kind kind;
		if (!tp_event_kind_from_name(tok, &kind) ||
			kind == TP_EVENT_STARTUP || kind >= TP_EVENT_COUNT) {
			if (err && err_size > 0)
				snprintf(err, err_size, "unknown event '%s'", tok);
			return false;
		}
		mask |= (1u << kind);
	}
	if (has_extra_tokens(p))
		return arg_too_long(err, err_size);
	if (mask == 0)
		mask = all_subscribable_mask();
	*out_mask = mask;
	return true;
}

static bool parse_cardinal_dir(const char *s, enum tp_dir *out) {
	if (strcmp(s, "left") == 0) {
		*out = TP_DIR_LEFT;
		return true;
	}
	if (strcmp(s, "right") == 0) {
		*out = TP_DIR_RIGHT;
		return true;
	}
	if (strcmp(s, "up") == 0) {
		*out = TP_DIR_UP;
		return true;
	}
	if (strcmp(s, "down") == 0) {
		*out = TP_DIR_DOWN;
		return true;
	}
	return false;
}

static const char *cardinal_dir_name(int dir) {
	switch ((enum tp_dir)dir) {
	case TP_DIR_LEFT:
		return "left";
	case TP_DIR_RIGHT:
		return "right";
	case TP_DIR_UP:
		return "up";
	case TP_DIR_DOWN:
		return "down";
	}
	return "?";
}

static bool parse_positive_int(const char *s, long min_v, long max_v,
							   long *out) {
	if (!s || !*s || isspace((unsigned char)s[0]) || s[0] == '+' || s[0] == '-')
		return false;
	int64_t v = 0;
	if (tam_parse_i64(s, strlen(s), 10, 0, &v) != 0)
		return false;
	if (v < min_v || v > max_v)
		return false;
	*out = (long)v;
	return true;
}

static bool parse_signed_int(const char *s, long min_v, long max_v, long *out) {
	if (!s || !*s || isspace((unsigned char)s[0]))
		return false;
	int64_t v = 0;
	if (tam_parse_i64(s, strlen(s), 10, 0, &v) != 0)
		return false;
	if (v < min_v || v > max_v)
		return false;
	*out = (long)v;
	return true;
}

static bool parse_window_id(const char *token, uint64_t *out) {
	if (!token || strncmp(token, "0x", 2) != 0 || token[2] == '\0')
		return false;
	size_t hex_len = strlen(token + 2);
	if (hex_len == 0 || hex_len > 16 ||
		strspn(token + 2, "0123456789abcdefABCDEF") != hex_len)
		return false;
	uint64_t v = 0;
	if (tam_parse_u64(token + 2, hex_len, 16, 0, &v) != 0 || v == 0)
		return false;
	*out = (uint64_t)v;
	return true;
}

bool tp_ipc_parse_insert_text(const char *args, uint64_t *window_id,
							  size_t *length, char *err, size_t err_size) {
	if (!window_id || !length)
		return false;
	const char *p = args ? args : "";
	char id_tok[32], len_tok[32];
	if (!next_token(&p, id_tok, sizeof(id_tok)) ||
		!next_token(&p, len_tok, sizeof(len_tok)) ||
		has_extra_tokens(p)) {
		if (err && err_size > 0)
			snprintf(err, err_size, "insert-text expects <0xID> <length>");
		return false;
	}
	uint64_t wid = 0;
	if (!parse_window_id(id_tok, &wid)) {
		if (err && err_size > 0)
			snprintf(err, err_size, "insert-text expects a 0xID window ID");
		return false;
	}
	long n = 0;
	if (!parse_positive_int(len_tok, 0, TP_IPC_INSERT_MAX, &n)) {
		if (err && err_size > 0)
			snprintf(err, err_size, "insert-text length must be 0..%d",
					 TP_IPC_INSERT_MAX);
		return false;
	}
	*window_id = wid;
	*length = (size_t)n;
	return true;
}

bool tp_ipc_parse_run_action(const char *args, char *id_out, size_t id_cap,
							 uint64_t *window_id_out, char *err,
							 size_t err_size) {
	if (!id_out || id_cap == 0 || !window_id_out)
		return false;
	id_out[0] = '\0';
	*window_id_out = 0;
	const char *p = args ? args : "";
	char id_tok[128];
	if (!next_token(&p, id_tok, sizeof(id_tok))) {
		if (err && err_size > 0)
			snprintf(err, err_size, "run-action expects <id> [0xID]");
		return false;
	}
	if (strlen(id_tok) >= id_cap) {
		if (err && err_size > 0)
			snprintf(err, err_size, "action id too long");
		return false;
	}
	char wid_tok[32];
	if (next_token(&p, wid_tok, sizeof(wid_tok))) {
		if (has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "run-action expects <id> [0xID]");
			return false;
		}
		uint64_t wid = 0;
		if (!parse_window_id(wid_tok, &wid)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "run-action expects a 0xID window ID");
			return false;
		}
		*window_id_out = wid;
	}
	snprintf(id_out, id_cap, "%s", id_tok);
	return true;
}

bool tp_ipc_parse_dispatch(const char *args, struct tp_action *out,
						   char *mon_name, size_t mon_name_size, char *err,
						   size_t err_size) {
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	if (mon_name && mon_name_size > 0)
		mon_name[0] = '\0';

	const char *p = args ? args : "";
	char verb[64];
	if (!next_token(&p, verb, sizeof(verb))) {
		if (err && err_size > 0)
			snprintf(err, err_size, "dispatch requires an action name");
		return false;
	}

	if (strcmp(verb, "terminal") == 0 || strcmp(verb, "quit") == 0 ||
		strcmp(verb, "reload") == 0 || strcmp(verb, "toggle_float") == 0 ||
		strcmp(verb, "toggle_fullscreen") == 0 ||
		strcmp(verb, "chord_toggle") == 0 ||
		strcmp(verb, "chord_cancel") == 0) {
		if (has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "%s takes no arguments", verb);
			return false;
		}
		if (strcmp(verb, "terminal") == 0)
			out->kind = TP_ACT_TERMINAL;
		else if (strcmp(verb, "quit") == 0)
			out->kind = TP_ACT_QUIT;
		else if (strcmp(verb, "reload") == 0)
			out->kind = TP_ACT_RELOAD;
		else if (strcmp(verb, "toggle_float") == 0)
			out->kind = TP_ACT_TOGGLE_FLOAT;
		else if (strcmp(verb, "toggle_fullscreen") == 0)
			out->kind = TP_ACT_TOGGLE_FULLSCREEN;
		else if (strcmp(verb, "chord_toggle") == 0)
			out->kind = TP_ACT_CHORD_TOGGLE;
		else
			out->kind = TP_ACT_CHORD_CANCEL;
		return true;
	}

	if (strcmp(verb, "close") == 0 || strcmp(verb, "center") == 0 ||
		strcmp(verb, "raise") == 0) {
		char tok[32];
		int got_tok = opt_token(&p, tok, sizeof(tok));
		if (got_tok < 0)
			return arg_too_long(err, err_size);
		if (got_tok) {
			if (!parse_window_id(tok, &out->target_id) || has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "%s expects an optional 0xID", verb);
				return false;
			}
		}
		if (strcmp(verb, "close") == 0)
			out->kind = TP_ACT_CLOSE;
		else if (strcmp(verb, "center") == 0)
			out->kind = TP_ACT_CENTER;
		else
			out->kind = TP_ACT_RAISE;
		return true;
	}

	if (strcmp(verb, "pin") == 0 || strcmp(verb, "float") == 0) {
		out->kind = strcmp(verb, "pin") == 0 ? TP_ACT_PIN : TP_ACT_FLOAT_SET;
		out->dir = -1; /* toggle by default */
		char tok[32];
		int got_tok = opt_token(&p, tok, sizeof(tok));
		if (got_tok < 0)
			return arg_too_long(err, err_size);
		if (got_tok) {
			if (strcmp(tok, "on") == 0) {
				out->dir = 1;
			} else if (strcmp(tok, "off") == 0) {
				out->dir = 0;
			} else if (strcmp(tok, "toggle") == 0) {
				out->dir = -1;
			} else if (parse_window_id(tok, &out->target_id)) {
				if (has_extra_tokens(p)) {
					if (err && err_size > 0)
						snprintf(err, err_size,
								 "%s expects [on|off|toggle] [0xID]", verb);
					return false;
				}
				return true;
			} else {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "%s expects [on|off|toggle] [0xID]", verb);
				return false;
			}
			char id_tok[32];
			int got_id_tok = opt_token(&p, id_tok, sizeof(id_tok));
			if (got_id_tok < 0)
				return arg_too_long(err, err_size);
			if (got_id_tok) {
				if (!parse_window_id(id_tok, &out->target_id) ||
					has_extra_tokens(p)) {
					if (err && err_size > 0)
						snprintf(err, err_size,
								 "%s expects [on|off|toggle] [0xID]", verb);
					return false;
				}
			}
		}
		return true;
	}

	if (strcmp(verb, "resize_exact") == 0) {
		char w_tok[32], h_tok[32], id_tok[32];
		long w = 0, h = 0;
		if (!next_token(&p, w_tok, sizeof(w_tok)) ||
			!next_token(&p, h_tok, sizeof(h_tok)) ||
			!parse_positive_int(w_tok, 1, 16384, &w) ||
			!parse_positive_int(h_tok, 1, 16384, &h)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "resize_exact expects <w> <h> [0xID]");
			return false;
		}
		int got_id_tok = opt_token(&p, id_tok, sizeof(id_tok));
		if (got_id_tok < 0)
			return arg_too_long(err, err_size);
		if (got_id_tok) {
			if (!parse_window_id(id_tok, &out->target_id) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "resize_exact expects <w> <h> [0xID]");
				return false;
			}
		}
		out->kind = TP_ACT_RESIZE_EXACT;
		out->mode_w = (int32_t)w;
		out->mode_h = (int32_t)h;
		return true;
	}

	if (strcmp(verb, "move_exact") == 0) {
		char x_tok[32], y_tok[32], id_tok[32];
		long x = 0, y = 0;
		if (!next_token(&p, x_tok, sizeof(x_tok)) ||
			!next_token(&p, y_tok, sizeof(y_tok)) ||
			!parse_signed_int(x_tok, -32768, 32768, &x) ||
			!parse_signed_int(y_tok, -32768, 32768, &y)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "move_exact expects <x> <y> [0xID]");
			return false;
		}
		int got_id_tok = opt_token(&p, id_tok, sizeof(id_tok));
		if (got_id_tok < 0)
			return arg_too_long(err, err_size);
		if (got_id_tok) {
			if (!parse_window_id(id_tok, &out->target_id) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "move_exact expects <x> <y> [0xID]");
				return false;
			}
		}
		out->kind = TP_ACT_MOVE_EXACT;
		out->pos_x = (int32_t)x;
		out->pos_y = (int32_t)y;
		return true;
	}

	if (strcmp(verb, "focus") == 0) {
		char arg[32];
		if (!next_token(&p, arg, sizeof(arg)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "focus expects 'next', 'prev', 'left', 'right', 'up', or 'down'");
			return false;
		}
		if (strcmp(arg, "next") == 0) {
			out->kind = TP_ACT_FOCUS;
			out->dir = 1;
			return true;
		}
		if (strcmp(arg, "prev") == 0) {
			out->kind = TP_ACT_FOCUS;
			out->dir = -1;
			return true;
		}
		enum tp_dir cdir;
		if (parse_cardinal_dir(arg, &cdir)) {
			out->kind = TP_ACT_FOCUS_DIR;
			out->dir = (int)cdir;
			return true;
		}
		if (err && err_size > 0)
			snprintf(err, err_size,
					 "focus expects 'next', 'prev', 'left', 'right', 'up', or 'down'");
		return false;
	}

	if (strcmp(verb, "swap") == 0 || strcmp(verb, "move") == 0) {
		char arg[32];
		enum tp_dir dir;
		if (!next_token(&p, arg, sizeof(arg)) ||
			!parse_cardinal_dir(arg, &dir) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "%s expects 'left', 'right', 'up', or 'down'", verb);
			return false;
		}
		out->kind = strcmp(verb, "swap") == 0 ? TP_ACT_SWAP : TP_ACT_MOVE;
		out->dir = (int)dir;
		return true;
	}

	if (strcmp(verb, "resize") == 0) {
		char arg[32], step_tok[32];
		enum tp_dir dir;
		if (!next_token(&p, arg, sizeof(arg)) ||
			!parse_cardinal_dir(arg, &dir)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "resize expects 'left', 'right', 'up', or 'down'");
			return false;
		}
		out->kind = TP_ACT_RESIZE;
		out->dir = (int)dir;
		int got_step_tok = opt_token(&p, step_tok, sizeof(step_tok));
		if (got_step_tok < 0)
			return arg_too_long(err, err_size);
		if (got_step_tok) {
			long step = 0;
			if (!parse_positive_int(step_tok, 1, 4096, &step) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "resize step must be an integer 1..4096");
				return false;
			}
			out->step = (int32_t)step;
		}
		return true;
	}

	if (strcmp(verb, "tag") == 0) {
		char sub[32], num_tok[32];
		if (!next_token(&p, sub, sizeof(sub))) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "tag expects view, toggle_view, move, toggle_client, "
						 "or back");
			return false;
		}
		if (strcmp(sub, "back") == 0) {
			if (has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "tag back takes no arguments");
				return false;
			}
			out->kind = TP_ACT_TAG_BACK;
			return true;
		}
		if (strcmp(sub, "view") == 0)
			out->kind = TP_ACT_TAG_VIEW;
		else if (strcmp(sub, "toggle_view") == 0)
			out->kind = TP_ACT_TAG_TOGGLE_VIEW;
		else if (strcmp(sub, "move") == 0)
			out->kind = TP_ACT_TAG_MOVE;
		else if (strcmp(sub, "toggle_client") == 0)
			out->kind = TP_ACT_TAG_TOGGLE_CLIENT;
		else {
			if (err && err_size > 0)
				snprintf(err, err_size, "unknown tag action '%s'", sub);
			return false;
		}
		long tag_n = 0;
		if (!next_token(&p, num_tok, sizeof(num_tok)) ||
			!parse_positive_int(num_tok, 1, TP_TAG_COUNT, &tag_n)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "tag %s expects a tag number 1..%d",
						 sub, TP_TAG_COUNT);
			return false;
		}
		if (out->kind == TP_ACT_TAG_VIEW ||
			out->kind == TP_ACT_TAG_TOGGLE_VIEW) {
			char target[128];
			int got_target = opt_token(&p, target, sizeof(target));
			if (got_target < 0)
				return arg_too_long(err, err_size);
			if (got_target) {
				if (has_extra_tokens(p)) {
					if (err && err_size > 0)
						snprintf(err, err_size,
								 "tag %s takes at most a tag and monitor name",
								 sub);
					return false;
				}
				if (mon_name && mon_name_size > 0)
					snprintf(mon_name, mon_name_size, "%s", target);
			}
		} else if (has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "tag %s expects a tag number 1..%d",
						 sub, TP_TAG_COUNT);
			return false;
		}
		out->tag = (unsigned int)tag_n;
		return true;
	}

	if (strcmp(verb, "monitor") == 0) {
		char sub[32], target[128];
		if (!next_token(&p, sub, sizeof(sub))) {
			if (err && err_size > 0)
				snprintf(
					err, err_size,
					"monitor expects 'focus', 'move', 'scale', 'mode', "
					"'enable', or 'disable'");
			return false;
		}
		if (strcmp(sub, "enable") == 0 || strcmp(sub, "disable") == 0) {
			if (!next_token(&p, target, sizeof(target)) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "monitor %s expects <output|focused>", sub);
				return false;
			}
			out->kind = TP_ACT_MONITOR_ENABLE;
			out->dir = strcmp(sub, "enable") == 0 ? 1 : 0;
			snprintf(out->cmd, sizeof(out->cmd), "%s", target);
			if (mon_name && mon_name_size > 0)
				snprintf(mon_name, mon_name_size, "%s", target);
			return true;
		}
		if (strcmp(sub, "mode") == 0) {
			char mode_tok[64];
			if (!next_token(&p, target, sizeof(target)) ||
				!next_token(&p, mode_tok, sizeof(mode_tok)) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "monitor mode expects <output|focused> <W>x<H>[@<Hz>]");
				return false;
			}
			/* <W>x<H>[@<Hz>], each part read with tam_parse. */
			int64_t w = 0, h = 0;
			double hz = 0.0;
			const char *xp = strchr(mode_tok, 'x');
			const char *at = xp ? strchr(xp + 1, '@') : NULL;
			const char *h_end = at ? at : xp ? xp + strlen(xp) : NULL;
			bool ok = xp &&
				tam_parse_i64(mode_tok, (size_t)(xp - mode_tok), 10, 0, &w) == 0 &&
				tam_parse_i64(xp + 1, (size_t)(h_end - xp - 1), 10, 0, &h) == 0;
			if (ok && at)
				ok = tam_parse_f64(at + 1, strlen(at + 1), 0, &hz) == 0 &&
					 hz >= 1.0 && hz <= 1000.0;
			if (!ok || w < 1 || w > 16384 || h < 1 || h > 16384) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "monitor mode expects <W>x<H>[@<Hz>], e.g. 1920x1080@59.94");
				return false;
			}
			out->kind = TP_ACT_MONITOR_MODE;
			out->mode_w = (int32_t)w;
			out->mode_h = (int32_t)h;
			out->mode_refresh = (int32_t)(hz * 1000.0 + 0.5);
			snprintf(out->cmd, sizeof(out->cmd), "%s", target);
			if (mon_name && mon_name_size > 0)
				snprintf(mon_name, mon_name_size, "%s", target);
			return true;
		}
		if (strcmp(sub, "scale") == 0) {
			char scale_tok[32];
			if (!next_token(&p, target, sizeof(target)) ||
				!next_token(&p, scale_tok, sizeof(scale_tok)) ||
				has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "monitor scale expects <output|focused> <scale>");
				return false;
			}
			double scd = 0;
			if (tam_parse_f64(scale_tok, strlen(scale_tok), 0, &scd) != 0)
				scd = 0;
			float sc = (float)scd;
			if (!(sc >= 0.5f && sc <= 8.0f)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "scale out of range [0.5, 8.0]");
				return false;
			}
			out->kind = TP_ACT_MONITOR_SCALE;
			out->scale = sc;
			snprintf(out->cmd, sizeof(out->cmd), "%s", target);
			if (mon_name && mon_name_size > 0)
				snprintf(mon_name, mon_name_size, "%s", target);
			return true;
		}
		if (strcmp(sub, "focus") == 0)
			out->kind = TP_ACT_MONITOR_FOCUS;
		else if (strcmp(sub, "move") == 0)
			out->kind = TP_ACT_MONITOR_MOVE;
		else {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "monitor expects 'focus', 'move', 'scale', or 'mode'");
			return false;
		}
		if (!next_token(&p, target, sizeof(target)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "monitor %s expects 'next', 'prev', or an output name",
						 sub);
			return false;
		}
		if (strcmp(target, "next") == 0) {
			out->dir = 1;
		} else if (strcmp(target, "prev") == 0) {
			out->dir = -1;
		} else {
			out->dir = 0;
			if (mon_name && mon_name_size > 0)
				snprintf(mon_name, mon_name_size, "%s", target);
		}
		return true;
	}

	if (strcmp(verb, "layout") == 0) {
		char sub[32], arg[32];
		if (!next_token(&p, sub, sizeof(sub))) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "layout expects 'set', 'next', 'prev', or 'nmaster'");
			return false;
		}
		if (strcmp(sub, "next") == 0 || strcmp(sub, "prev") == 0) {
			if (has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "layout %s takes no arguments", sub);
				return false;
			}
			out->kind = TP_ACT_LAYOUT_CYCLE;
			out->dir = strcmp(sub, "next") == 0 ? 1 : -1;
			return true;
		}
		if (strcmp(sub, "set") == 0) {
			enum tp_layout_kind kind;
			if (!next_token(&p, arg, sizeof(arg)) ||
				!tp_layout_kind_from_name(arg, &kind) || has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "layout set expects 'dwindle', 'master', "
							 "'scroller', or 'monocle'");
				return false;
			}
			out->kind = TP_ACT_LAYOUT_SET;
			out->dir = (int)kind;
			return true;
		}
		if (strcmp(sub, "nmaster") == 0) {
			if (!next_token(&p, arg, sizeof(arg)) || has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "layout nmaster expects 'inc' or 'dec'");
				return false;
			}
			if (strcmp(arg, "inc") == 0 || strcmp(arg, "+1") == 0)
				out->dir = 1;
			else if (strcmp(arg, "dec") == 0 || strcmp(arg, "-1") == 0)
				out->dir = -1;
			else {
				if (err && err_size > 0)
					snprintf(err, err_size,
							 "layout nmaster expects 'inc' or 'dec'");
				return false;
			}
			out->kind = TP_ACT_LAYOUT_NMASTER;
			return true;
		}
		if (err && err_size > 0)
			snprintf(err, err_size, "unknown layout action '%s'", sub);
		return false;
	}

	if (strcmp(verb, "scratchpad") == 0) {
		char sub[32];
		if (!next_token(&p, sub, sizeof(sub)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "scratchpad expects 'toggle' or 'move'");
			return false;
		}
		if (strcmp(sub, "toggle") == 0) {
			out->kind = TP_ACT_SCRATCHPAD_TOGGLE;
			return true;
		}
		if (strcmp(sub, "move") == 0) {
			out->kind = TP_ACT_SCRATCHPAD_MOVE;
			return true;
		}
		if (err && err_size > 0)
			snprintf(err, err_size, "scratchpad expects 'toggle' or 'move'");
		return false;
	}

	if (strcmp(verb, "dpms") == 0) {
		char mode[16], target[128];
		if (!next_token(&p, mode, sizeof(mode)) ||
			!next_token(&p, target, sizeof(target)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "dpms expects 'on'|'off' and an output name");
			return false;
		}
		if (strcmp(mode, "on") == 0)
			out->dir = 1;
		else if (strcmp(mode, "off") == 0)
			out->dir = 0;
		else {
			if (err && err_size > 0)
				snprintf(err, err_size, "dpms expects 'on' or 'off'");
			return false;
		}
		out->kind = TP_ACT_DPMS;
		if (mon_name && mon_name_size > 0)
			snprintf(mon_name, mon_name_size, "%s", target);
		snprintf(out->cmd, sizeof(out->cmd), "%s", target);
		return true;
	}

	if (strcmp(verb, "focus_app") == 0) {
		const char *app = skip_ws(p);
		if (!app || !*app) {
			if (err && err_size > 0)
				snprintf(err, err_size, "focus_app requires an app name");
			return false;
		}
		size_t len = strlen(app);
		while (len > 0 && (app[len - 1] == ' ' || app[len - 1] == '\t'))
			len--;
		if (len == 0 || len >= sizeof(out->cmd)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "focus_app name too long");
			return false;
		}
		out->kind = TP_ACT_FOCUS_APP;
		memcpy(out->cmd, app, len);
		out->cmd[len] = '\0';
		return true;
	}

	if (strcmp(verb, "keyboard") == 0) {
		char sub[32], kbd[128];
		if (!next_token(&p, sub, sizeof(sub)) || strcmp(sub, "next") != 0) {
			if (err && err_size > 0)
				snprintf(err, err_size, "keyboard expects 'next' [name]");
			return false;
		}
		int got_kbd = opt_token(&p, kbd, sizeof(kbd));
		if (got_kbd < 0)
			return arg_too_long(err, err_size);
		if (got_kbd) {
			if (has_extra_tokens(p)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "keyboard next takes at most one name");
				return false;
			}
			snprintf(out->cmd, sizeof(out->cmd), "%s", kbd);
		}
		out->kind = TP_ACT_KEYBOARD_NEXT;
		return true;
	}

	if (strcmp(verb, "send_key") == 0 ||
		strcmp(verb, "send_key_if_focused") == 0) {
		if (strcmp(verb, "send_key_if_focused") == 0) {
			char token[19];
			uint64_t id = 0;
			if (!next_token(&p, token, sizeof(token)) ||
				strncmp(token, "0x", 2) != 0 ||
				tam_parse_u64(token + 2, strlen(token + 2), 16, 0, &id) != 0 ||
				(out->target_id = id) == 0) {
				if (err && err_size > 0)
					snprintf(err, err_size, "send_key_if_focused requires a window ID");
				return false;
			}
		}
		const char *chord = skip_ws(p);
		if (!chord || !*chord) {
			if (err && err_size > 0)
				snprintf(err, err_size, "send_key requires a chord");
			return false;
		}
		struct tp_key_spec spec;
		char perr[128] = {0};
		if (!tp_binding_parse_chord(chord, &spec, perr, sizeof(perr)) ||
			spec.sym == TP_KEYSYM_NoSymbol) {
			if (err && err_size > 0)
				snprintf(err, err_size, "send_key: %s",
						 perr[0] ? perr : "invalid chord");
			return false;
		}
		out->kind = TP_ACT_SEND_KEY;
		out->mods = spec.mods;
		out->sym = spec.sym;
		return true;
	}

	if (strcmp(verb, "capture") == 0) {
		const char *cmd = skip_ws(p);
		if (!cmd || !*cmd) {
			if (err && err_size > 0)
				snprintf(err, err_size, "capture requires a command");
			return false;
		}
		size_t len = strlen(cmd);
		while (len > 0 && (cmd[len - 1] == ' ' || cmd[len - 1] == '\t'))
			len--;
		if (len == 0 || len >= sizeof(out->cmd)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "capture command too long");
			return false;
		}
		out->kind = TP_ACT_CAPTURE;
		memcpy(out->cmd, cmd, len);
		out->cmd[len] = '\0';
		return true;
	}

	if (strcmp(verb, "gamma") == 0) {
		char arg[32];
		if (!next_token(&p, arg, sizeof(arg)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "gamma expects a temperature (1000..25000) or 'reset'");
			return false;
		}
		if (strcmp(arg, "reset") == 0 || strcmp(arg, "off") == 0) {
			out->kind = TP_ACT_GAMMA;
			out->gamma_temp = TP_GAMMA_TEMP_IDENTITY;
			return true;
		}
		uint64_t val = 0;
		if (tam_parse_u64(arg, strlen(arg), 10, 0, &val) != 0 ||
			val < TP_GAMMA_TEMP_MIN || val > TP_GAMMA_TEMP_MAX) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "gamma temperature must be between %d and %d or 'reset'",
						 TP_GAMMA_TEMP_MIN, TP_GAMMA_TEMP_MAX);
			return false;
		}
		out->kind = TP_ACT_GAMMA;
		out->gamma_temp = (uint32_t)val;
		return true;
	}

	if (strcmp(verb, "freeze") == 0) {
		char mode[16];
		if (!next_token(&p, mode, sizeof(mode)) || has_extra_tokens(p)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "freeze expects 'on' or 'off'");
			return false;
		}
		if (strcmp(mode, "on") == 0)
			out->dir = 1;
		else if (strcmp(mode, "off") == 0)
			out->dir = 0;
		else {
			if (err && err_size > 0)
				snprintf(err, err_size, "freeze expects 'on' or 'off'");
			return false;
		}
		out->kind = TP_ACT_FREEZE;
		return true;
	}

	if (strcmp(verb, "spawn") == 0) {
		const char *cmd = skip_ws(p);
		if (!cmd || !*cmd) {
			if (err && err_size > 0)
				snprintf(err, err_size, "spawn requires a command");
			return false;
		}
		size_t len = strlen(cmd);
		while (len > 0 && (cmd[len - 1] == ' ' || cmd[len - 1] == '\t'))
			len--;
		if (len == 0 || len >= sizeof(out->cmd)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "spawn command too long");
			return false;
		}
		out->kind = TP_ACT_SPAWN;
		memcpy(out->cmd, cmd, len);
		out->cmd[len] = '\0';
		return true;
	}

	if (err && err_size > 0)
		snprintf(err, err_size, "unknown dispatch action '%s'", verb);
	return false;
}

tam_str_t tp_ipc_format_action(tam_str_t s, const struct tp_action *act) {
	if (!s || !act)
		return s;
	switch (act->kind) {
	case TP_ACT_SPAWN:
		s = tam_str_cat(s, "spawn ");
		return tp_ipc_escape_append(s, act->cmd);
	case TP_ACT_TERMINAL:
		return tam_str_cat(s, "terminal");
	case TP_ACT_CLOSE:
		return tam_str_cat(s, "close");
	case TP_ACT_QUIT:
		return tam_str_cat(s, "quit");
	case TP_ACT_RELOAD:
		return tam_str_cat(s, "reload");
	case TP_ACT_FOCUS:
		return tam_str_cat(s, act->dir < 0 ? "focus prev" : "focus next");
	case TP_ACT_SWAP:
		return tam_str_cat_printf(s, "swap %s", cardinal_dir_name(act->dir));
	case TP_ACT_MOVE:
		return tam_str_cat_printf(s, "move %s", cardinal_dir_name(act->dir));
	case TP_ACT_RESIZE:
		if (act->step > 0)
			return tam_str_cat_printf(s, "resize %s %d",
									  cardinal_dir_name(act->dir), act->step);
		return tam_str_cat_printf(s, "resize %s", cardinal_dir_name(act->dir));
	case TP_ACT_TOGGLE_FLOAT:
		return tam_str_cat(s, "toggle_float");
	case TP_ACT_TOGGLE_FULLSCREEN:
		return tam_str_cat(s, "toggle_fullscreen");
	case TP_ACT_TAG_VIEW:
		return tam_str_cat_printf(s, "tag view %u", act->tag);
	case TP_ACT_TAG_TOGGLE_VIEW:
		return tam_str_cat_printf(s, "tag toggle_view %u", act->tag);
	case TP_ACT_TAG_MOVE:
		return tam_str_cat_printf(s, "tag move %u", act->tag);
	case TP_ACT_TAG_TOGGLE_CLIENT:
		return tam_str_cat_printf(s, "tag toggle_client %u", act->tag);
	case TP_ACT_TAG_BACK:
		return tam_str_cat(s, "tag back");
	case TP_ACT_MONITOR_FOCUS:
		return tam_str_cat(s, act->dir < 0 ? "monitor focus prev"
										   : "monitor focus next");
	case TP_ACT_MONITOR_MOVE:
		return tam_str_cat(s, act->dir < 0 ? "monitor move prev"
										   : "monitor move next");
	case TP_ACT_LAYOUT_SET:
		return tam_str_cat_printf(
			s, "layout set %s",
			tp_layout_kind_name((enum tp_layout_kind)act->dir));
	case TP_ACT_LAYOUT_CYCLE:
		return tam_str_cat(s, act->dir < 0 ? "layout prev" : "layout next");
	case TP_ACT_LAYOUT_NMASTER:
		return tam_str_cat(s, act->dir < 0 ? "layout nmaster dec"
										   : "layout nmaster inc");
	case TP_ACT_SCRATCHPAD_TOGGLE:
		return tam_str_cat(s, "scratchpad toggle");
	case TP_ACT_SCRATCHPAD_MOVE:
		return tam_str_cat(s, "scratchpad move");
	case TP_ACT_CHORD_TOGGLE:
		return tam_str_cat(s, "chord_toggle");
	case TP_ACT_CHORD_CANCEL:
		return tam_str_cat(s, "chord_cancel");
	case TP_ACT_DPMS:
		s = tam_str_cat(s, act->dir ? "dpms on " : "dpms off ");
		return tp_ipc_escape_append(s, act->cmd);
	case TP_ACT_FOCUS_APP:
		s = tam_str_cat(s, "focus_app ");
		return tp_ipc_escape_append(s, act->cmd);
	case TP_ACT_KEYBOARD_NEXT:
		if (act->cmd[0]) {
			s = tam_str_cat(s, "keyboard next ");
			return tp_ipc_escape_append(s, act->cmd);
		}
		return tam_str_cat(s, "keyboard next");
	case TP_ACT_FOCUS_DIR:
		return tam_str_cat_printf(s, "focus %s", cardinal_dir_name(act->dir));
	case TP_ACT_SEND_KEY:
		return tam_str_cat(s, "send_key");
	case TP_ACT_CAPTURE:
		s = tam_str_cat(s, "capture ");
		return tp_ipc_escape_append(s, act->cmd);
	case TP_ACT_MONITOR_SCALE:
		return tam_str_cat_printf(s, "monitor scale %s %.2f",
								  act->cmd[0] ? act->cmd : "focused",
								  act->scale);
	case TP_ACT_MONITOR_MODE:
		if (act->mode_refresh > 0)
			return tam_str_cat_printf(s, "monitor mode %s %dx%d@%.3f",
									  act->cmd[0] ? act->cmd : "focused",
									  act->mode_w, act->mode_h,
									  act->mode_refresh / 1000.0);
		return tam_str_cat_printf(s, "monitor mode %s %dx%d",
								  act->cmd[0] ? act->cmd : "focused",
								  act->mode_w, act->mode_h);
	case TP_ACT_MOUSE_MOVE:
		return tam_str_cat(s, "mouse_move");
	case TP_ACT_MOUSE_RESIZE:
		return tam_str_cat(s, "mouse_resize");
	case TP_ACT_GAMMA:
		if (act->gamma_temp == TP_GAMMA_TEMP_IDENTITY || act->gamma_temp == 0)
			return tam_str_cat(s, "gamma reset");
		return tam_str_cat_printf(s, "gamma %u", act->gamma_temp);
	case TP_ACT_FREEZE:
		return tam_str_cat(s, act->dir ? "freeze on" : "freeze off");
	case TP_ACT_MONITOR_ENABLE:
		s = tam_str_cat(s, act->dir ? "monitor enable " : "monitor disable ");
		return tp_ipc_escape_append(s, act->cmd[0] ? act->cmd : "focused");
	case TP_ACT_PIN:
		return tam_str_cat(s, act->dir < 0 ? "pin toggle"
										   : (act->dir ? "pin on" : "pin off"));
	case TP_ACT_FLOAT_SET:
		return tam_str_cat(
			s, act->dir < 0 ? "float toggle"
							: (act->dir ? "float on" : "float off"));
	case TP_ACT_RESIZE_EXACT:
		return tam_str_cat_printf(s, "resize_exact %d %d", act->mode_w,
								  act->mode_h);
	case TP_ACT_MOVE_EXACT:
		return tam_str_cat_printf(s, "move_exact %d %d", act->pos_x,
								  act->pos_y);
	case TP_ACT_CENTER:
		return tam_str_cat(s, "center");
	case TP_ACT_RAISE:
		return tam_str_cat(s, "raise");
	}
	return tam_str_cat(s, "unknown");
}

/* ---- `tam-pane msg` CLI client ---- */

static void msg_usage(FILE *out) {
	fprintf(
		out,
		"usage: tam-pane msg [-S socket] <command> [args...]\n"
		"  -S socket   path to IPC socket (default: $TAM_PANE_SOCKET, else\n"
		"              $XDG_RUNTIME_DIR/tam-pane/$WAYLAND_DISPLAY.sock)\n"
		"  -h          show this help\n"
		"\n"
		"commands:\n"
		"  version                    compositor version and Wayland socket\n"
		"  monitors                   list connected outputs\n"
		"  windows                    list mapped toplevel windows\n"
		"  focused                    show the currently focused window\n"
		"  tags                       show tag views and occupancy per monitor\n"
		"  desktop                    show selector mode, outputs and windows\n"
		"  desktop select N OUTPUT    select a desktop number\n"
		"  desktop cycle              cycle desktop modes\n"
		"  cursor                     show pointer coordinates and monitor\n"
		"  binds                      list active key bindings\n"
		"  actions                    list loaded keyboard actions and content hash\n"
		"  run-action <id> [0xID]     run a loaded keyboard action by ID\n"
		"  keyboards                  list seat keyboards and active layouts\n"
		"  devices                    list connected input devices\n"
		"  lock_state                 show session-lock status and surface count\n"
		"  gamma                      show active color temperature\n"
		"  freeze                     show whether screen freeze is active\n"
		"  visuals                    show GLES2 visuals status and frame counts\n"
		"  pixel [x y]                sample RGB color at pointer or (x, y)\n"
		"  lock                       start the configured session locker\n"
		"  reload                     reload init.lua and report errors\n"
		"  dispatch <action> [args]   run a compositor dispatcher\n"
		"  insert-text <0xID> [len]   insert UTF-8 from stdin into focused editor\n"
		"  subscribe [events...]      stream events until EOF or signal\n");
}


int tp_ipc_client_main(int argc, char *argv[]) {
	const char *sock_override = NULL;
	int idx = 1;
	while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
		if (strcmp(argv[idx], "--") == 0) {
			idx++;
			break;
		}
		if (strcmp(argv[idx], "-h") == 0 || strcmp(argv[idx], "--help") == 0) {
			msg_usage(stdout);
			return 0;
		}
		if (strcmp(argv[idx], "-S") == 0) {
			if (idx + 1 >= argc) {
				fprintf(stderr, "tam-pane msg: -S requires a socket path\n");
				return 2;
			}
			sock_override = argv[idx + 1];
			idx += 2;
			continue;
		}
		fprintf(stderr, "tam-pane msg: unknown option '%s'\n", argv[idx]);
		msg_usage(stderr);
		return 2;
	}
	if (idx >= argc) {
		msg_usage(stderr);
		return 2;
	}

	char sock_path[PATH_MAX];
	if (sock_override) {
		struct sockaddr_un probe;
		if (strlen(sock_override) >= sizeof(probe.sun_path)) {
			fprintf(stderr, "tam-pane msg: socket path too long\n");
			return 1;
		}
		snprintf(sock_path, sizeof(sock_path), "%s", sock_override);
	} else {
		const char *env_sock = getenv("TAM_PANE_SOCKET");
		if (env_sock && *env_sock) {
			struct sockaddr_un probe;
			if (strlen(env_sock) >= sizeof(probe.sun_path)) {
				fprintf(stderr, "tam-pane msg: TAM_PANE_SOCKET too long\n");
				return 1;
			}
			snprintf(sock_path, sizeof(sock_path), "%s", env_sock);
		} else {
			const char *rdir = getenv("XDG_RUNTIME_DIR");
			const char *wdisp = getenv("WAYLAND_DISPLAY");
			if (!tp_ipc_socket_path(sock_path, sizeof(sock_path), rdir,
									wdisp)) {
				fprintf(stderr,
						"tam-pane msg: cannot determine IPC socket "
						"(set TAM_PANE_SOCKET or pass -S)\n");
				return 1;
			}
		}
	}

	bool is_subscribe = strcmp(argv[idx], "subscribe") == 0;
	bool is_insert = strcmp(argv[idx], "insert-text") == 0;
	tam_str_t req = tam_str_new("");
	char *payload = NULL;
	size_t payload_len = 0;
	if (!req) {
		fprintf(stderr, "tam-pane msg: out of memory\n");
		return 1;
	}
	if (is_insert) {
		int narg = argc - idx;
		if (narg < 2 || narg > 3) {
			fprintf(stderr, "tam-pane msg: insert-text expects <0xID> [length]\n");
			tam_str_free(req);
			return 2;
		}
		uint64_t wid = 0;
		if (!parse_window_id(argv[idx + 1], &wid)) {
			fprintf(stderr, "tam-pane msg: insert-text expects a 0xID window ID\n");
			tam_str_free(req);
			return 2;
		}
		bool fixed_len = (narg == 3);
		long want_len = 0;
		if (fixed_len &&
			!parse_positive_int(argv[idx + 2], 0, TP_IPC_INSERT_MAX, &want_len)) {
			fprintf(stderr, "tam-pane msg: insert-text length must be 0..%d\n",
					TP_IPC_INSERT_MAX);
			tam_str_free(req);
			return 2;
		}
		size_t cap = fixed_len ? (size_t)want_len : (size_t)TP_IPC_INSERT_MAX + 1;
		payload = malloc(cap > 0 ? cap : 1);
		if (!payload) {
			fprintf(stderr, "tam-pane msg: out of memory\n");
			tam_str_free(req);
			return 1;
		}
		while (payload_len < cap) {
			ssize_t r = read(STDIN_FILENO, payload + payload_len, cap - payload_len);
			if (r < 0) {
				if (errno == EINTR)
					continue;
				fprintf(stderr, "tam-pane msg: read stdin: %s\n", strerror(errno));
				free(payload);
				tam_str_free(req);
				return 1;
			}
			if (r == 0)
				break;
			payload_len += (size_t)r;
		}
		if (fixed_len && payload_len != (size_t)want_len) {
			fprintf(stderr, "tam-pane msg: stdin shorter than %ld bytes\n", want_len);
			free(payload);
			tam_str_free(req);
			return 1;
		}
		if (!fixed_len && payload_len > TP_IPC_INSERT_MAX) {
			fprintf(stderr, "tam-pane msg: text exceeds %d bytes\n", TP_IPC_INSERT_MAX);
			free(payload);
			tam_str_free(req);
			return 1;
		}
		req = tam_str_cat_printf(req, "insert-text 0x%llx %zu\n",
								 (unsigned long long)wid, payload_len);
		if (!req) {
			fprintf(stderr, "tam-pane msg: out of memory\n");
			free(payload);
			return 1;
		}
	} else {
		for (int i = idx; i < argc; i++) {
			if (strchr(argv[i], '\n') || strchr(argv[i], '\r')) {
				fprintf(stderr, "tam-pane msg: arguments cannot contain newlines\n");
				tam_str_free(req);
				return 2;
			}
			if (i > idx)
				req = tam_str_cat_len(req, " ", 1);
			req = tam_str_cat(req, argv[i]);
			if (!req) {
				fprintf(stderr, "tam-pane msg: out of memory\n");
				return 1;
			}
		}
		req = tam_str_cat_len(req, "\n", 1);
		if (!req || tam_str_len(req) > TP_IPC_MAX_LINE) {
			fprintf(stderr, "tam-pane msg: request line too long\n");
			tam_str_free(req);
			return 1;
		}
	}

	signal(SIGPIPE, SIG_IGN);

	int fd = tam_sock_connect(sock_path, 5000);
	if (fd < 0) {
		fprintf(stderr, "tam-pane msg: connect %s: %s\n", sock_path,
				strerror(errno));
		free(payload);
		tam_str_free(req);
		return 1;
	}
	/* A reply that never comes ends in an error, not a hang; a
	 * subscription waits for events as long as it takes. */
	if (!is_subscribe) {
		struct timeval tv = {.tv_sec = 5};
		(void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	}

	bool wrote = tam_write_all(fd, req, tam_str_len(req)) == 0 &&
				 (payload_len == 0 || tam_write_all(fd, payload, payload_len) == 0);
	free(payload);
	tam_str_free(req);
	if (!wrote) {
		fprintf(stderr, "tam-pane msg: write failed: %s\n", strerror(errno));
		close(fd);
		return 1;
	}

	FILE *fp = fdopen(fd, "r");
	if (!fp) {
		fprintf(stderr, "tam-pane msg: fdopen: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	/* Unbuffered for a subscription, so poll sees every pending event. */
	if (is_subscribe)
		setvbuf(fp, NULL, _IONBF, 0);

	char *line = NULL;
	size_t cap = 0;
	ssize_t nread = getline(&line, &cap, fp);
	if (nread < 0) {
		fprintf(stderr, "tam-pane msg: empty reply from compositor\n");
		free(line);
		fclose(fp);
		return 1;
	}
	while (nread > 0 && (line[nread - 1] == '\n' || line[nread - 1] == '\r'))
		line[--nread] = '\0';

	int rc = 1;
	if (strncmp(line, "ERR ", 4) == 0) {
		fprintf(stderr, "tam-pane msg: %s\n", line + 4);
		rc = 1;
	} else if (strcmp(line, "ERR") == 0) {
		fprintf(stderr, "tam-pane msg: error\n");
		rc = 1;
	} else if (strcmp(line, "OK") == 0) {
		if (is_subscribe) {
			/* Stop as soon as whoever reads our output goes away (for
			 * example `| head -1`), even between events. */
			rc = 0;
			for (;;) {
				struct pollfd pfd[2] = {
					{.fd = fd, .events = POLLIN},
					{.fd = STDOUT_FILENO, .events = 0},
				};
				if (poll(pfd, 2, -1) < 0) {
					if (errno == EINTR)
						continue;
					break;
				}
				if (pfd[1].revents & (POLLERR | POLLHUP | POLLNVAL))
					break;
				if (!(pfd[0].revents & (POLLIN | POLLHUP | POLLERR)))
					continue;
				if ((nread = getline(&line, &cap, fp)) <= 0)
					break;
				if (fwrite(line, 1, (size_t)nread, stdout) != (size_t)nread ||
					fflush(stdout) != 0)
					break;
			}
		} else {
			bool got_end = false;
			while ((nread = getline(&line, &cap, fp)) > 0) {
				while (nread > 0 &&
					   (line[nread - 1] == '\n' || line[nread - 1] == '\r'))
					line[--nread] = '\0';
				if (strcmp(line, "END") == 0) {
					got_end = true;
					break;
				}
				fwrite(line, 1, (size_t)nread, stdout);
				fputc('\n', stdout);
			}
			if (!got_end) {
				fprintf(stderr, "tam-pane msg: truncated reply\n");
				rc = 1;
			} else {
				rc = 0;
			}
		}
	} else {
		fprintf(stderr, "tam-pane msg: unexpected reply: %s\n", line);
		rc = 1;
	}

	free(line);
	fclose(fp);
	return rc;
}
