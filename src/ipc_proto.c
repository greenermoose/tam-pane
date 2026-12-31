/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ipc_proto_private.h"

uint32_t tp_proto_all_subscribable_mask(void) {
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
		return tam_str_cat_printf(s, "swap %s", tp_proto_cardinal_dir_name(act->dir));
	case TP_ACT_MOVE:
		return tam_str_cat_printf(s, "move %s", tp_proto_cardinal_dir_name(act->dir));
	case TP_ACT_RESIZE:
		if (act->step > 0)
			return tam_str_cat_printf(s, "resize %s %d",
									  tp_proto_cardinal_dir_name(act->dir), act->step);
		return tam_str_cat_printf(s, "resize %s", tp_proto_cardinal_dir_name(act->dir));
	case TP_ACT_TOGGLE_FLOAT:
		return tam_str_cat(s, "toggle_float");
	case TP_ACT_TOGGLE_FULLSCREEN:
		return tam_str_cat(s, "toggle_fullscreen");
	case TP_ACT_TAG_VIEW:
		return tam_str_cat_printf(s, "tag view %u", act->tag);
	case TP_ACT_TAG_TOGGLE_VIEW:
		return tam_str_cat_printf(s, "tag toggle_view %u", act->tag);
	case TP_ACT_TAG_MOVE:
		return act->target_id
				   ? tam_str_cat_printf(s, "tag move %u 0x%llx", act->tag,
										(unsigned long long)act->target_id)
				   : tam_str_cat_printf(s, "tag move %u", act->tag);
	case TP_ACT_TAG_ADD:
		return act->target_id
				   ? tam_str_cat_printf(s, "tag add %u 0x%llx", act->tag,
										(unsigned long long)act->target_id)
				   : tam_str_cat_printf(s, "tag add %u", act->tag);
	case TP_ACT_TAG_TOGGLE_CLIENT:
		return act->target_id
				   ? tam_str_cat_printf(s, "tag toggle_client %u 0x%llx",
										act->tag,
										(unsigned long long)act->target_id)
				   : tam_str_cat_printf(s, "tag toggle_client %u", act->tag);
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
		return tam_str_cat_printf(s, "focus %s", tp_proto_cardinal_dir_name(act->dir));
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
		"  screen [give|take]         query or hand off displays with tam-balm\n"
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
		if (!tp_proto_parse_window_id(argv[idx + 1], &wid)) {
			fprintf(stderr, "tam-pane msg: insert-text expects a 0xID window ID\n");
			tam_str_free(req);
			return 2;
		}
		bool fixed_len = (narg == 3);
		long want_len = 0;
		if (fixed_len &&
			!tp_proto_parse_positive_int(argv[idx + 2], 0, TP_IPC_INSERT_MAX, &want_len)) {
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
