/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ipc_proto_private.h"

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
		*out_mask = tp_proto_all_subscribable_mask();
		return true;
	}

	uint32_t mask = 0;
	char tok[64];
	while (next_token(&p, tok, sizeof(tok))) {
		if (strcmp(tok, "all") == 0) {
			mask |= tp_proto_all_subscribable_mask();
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
		mask = tp_proto_all_subscribable_mask();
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

const char *tp_proto_cardinal_dir_name(int dir) {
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

bool tp_proto_parse_positive_int(const char *s, long min_v, long max_v,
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

bool tp_proto_parse_window_id(const char *token, uint64_t *out) {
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
	if (!tp_proto_parse_window_id(id_tok, &wid)) {
		if (err && err_size > 0)
			snprintf(err, err_size, "insert-text expects a 0xID window ID");
		return false;
	}
	long n = 0;
	if (!tp_proto_parse_positive_int(len_tok, 0, TP_IPC_INSERT_MAX, &n)) {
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
		if (!tp_proto_parse_window_id(wid_tok, &wid)) {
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
			if (!tp_proto_parse_window_id(tok, &out->target_id) || has_extra_tokens(p)) {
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
			} else if (tp_proto_parse_window_id(tok, &out->target_id)) {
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
				if (!tp_proto_parse_window_id(id_tok, &out->target_id) ||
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
			!tp_proto_parse_positive_int(w_tok, 1, 16384, &w) ||
			!tp_proto_parse_positive_int(h_tok, 1, 16384, &h)) {
			if (err && err_size > 0)
				snprintf(err, err_size,
						 "resize_exact expects <w> <h> [0xID]");
			return false;
		}
		int got_id_tok = opt_token(&p, id_tok, sizeof(id_tok));
		if (got_id_tok < 0)
			return arg_too_long(err, err_size);
		if (got_id_tok) {
			if (!tp_proto_parse_window_id(id_tok, &out->target_id) ||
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
			if (!tp_proto_parse_window_id(id_tok, &out->target_id) ||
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
			if (!tp_proto_parse_positive_int(step_tok, 1, 4096, &step) ||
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
						 "tag expects view, toggle_view, move, add, "
						 "toggle_client, or back");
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
		else if (strcmp(sub, "add") == 0)
			out->kind = TP_ACT_TAG_ADD;
		else if (strcmp(sub, "toggle_client") == 0)
			out->kind = TP_ACT_TAG_TOGGLE_CLIENT;
		else {
			if (err && err_size > 0)
				snprintf(err, err_size, "unknown tag action '%s'", sub);
			return false;
		}
		long tag_n = 0;
		if (!next_token(&p, num_tok, sizeof(num_tok)) ||
			!tp_proto_parse_positive_int(num_tok, 1, TP_TAG_COUNT, &tag_n)) {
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
		} else {
			char id_tok[32];
			int got_id = opt_token(&p, id_tok, sizeof(id_tok));
			if (got_id < 0)
				return arg_too_long(err, err_size);
			if (got_id) {
				if (!tp_proto_parse_window_id(id_tok, &out->target_id) ||
					has_extra_tokens(p)) {
					if (err && err_size > 0)
						snprintf(err, err_size,
								 "tag %s expects <1..%d> [0xID]",
								 sub, TP_TAG_COUNT);
					return false;
				}
			}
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
