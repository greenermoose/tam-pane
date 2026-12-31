/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ipc_private.h"
#include "tam-pane/screen.h"
#include "tam-pane/session.h"
#include "tam-pane/spawn.h"

static void ipc_client_destroy(struct tp_ipc_client *c) {
	if (!c)
		return;
	struct tp_ipc_server *ipc = c->ipc;
	for (int k = 0; k < TP_EVENT_COUNT; k++) {
		if ((c->sub_mask & (1u << k)) && ipc->sub_counts[k] > 0)
			ipc->sub_counts[k]--;
	}
	ipc->client_count--;
	tam_loop_unwatch(ipc->server->event_loop, c->fd);
	close(c->fd);
	free(c->body);
	tam_str_free(c->wbuf);
	tp_list_remove(&c->link);
	free(c);
}

static void on_client_event(int fd, unsigned events, void *data);

static void ipc_client_update_events(struct tp_ipc_client *c) {
	unsigned events = 0;
	if (!c->close_after_write)
		events |= TAM_FD_READ;
	if (c->wbuf && c->woff < tam_str_len(c->wbuf))
		events |= TAM_FD_WRITE;
	/* The client already has a watch, so changing readiness allocates nothing. */
	tam_loop_watch(c->ipc->server->event_loop, c->fd, events, on_client_event, c);
}

static bool ipc_client_flush(struct tp_ipc_client *c) {
	if (!c->wbuf)
		return true;
	size_t len = tam_str_len(c->wbuf);
	while (c->woff < len) {
		ssize_t n = send(c->fd, c->wbuf + c->woff, len - c->woff,
						 MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			return false;
		}
		if (n == 0)
			return false;
		c->woff += (size_t)n;
	}
	if (c->woff >= len) {
		tam_str_clear(c->wbuf);
		c->woff = 0;
	}
	return true;
}

static bool ipc_client_queue(struct tp_ipc_client *c, const char *data,
							 size_t len) {
	if (!c || !data || len == 0)
		return true;
	size_t pending = c->wbuf ? (tam_str_len(c->wbuf) - c->woff) : 0;
	if (pending + len > TP_IPC_MAX_OUTBUF)
		return false;
	if (!c->wbuf) {
		c->wbuf = tam_str_new_len(data, len);
		c->woff = 0;
	} else {
		if (c->woff > 0) {
			if (pending == 0) {
				tam_str_clear(c->wbuf);
			} else {
				tam_str_t compacted =
					tam_str_new_len(c->wbuf + c->woff, pending);
				if (!compacted)
					return false;
				tam_str_free(c->wbuf);
				c->wbuf = compacted;
			}
			c->woff = 0;
		}
		c->wbuf = tam_str_cat_len(c->wbuf, data, len);
	}
	if (!c->wbuf)
		return false;
	if (!ipc_client_flush(c))
		return false;
	ipc_client_update_events(c);
	return true;
}

static bool ipc_send_err(struct tp_ipc_client *c, const char *msg) {
	tam_str_t out = tam_str_new("ERR ");
	if (!out)
		return false;
	out = tp_ipc_escape_append(out, msg ? msg : "error");
	out = tam_str_cat_len(out, "\n", 1);
	if (!out)
		return false;
	bool ok = ipc_client_queue(c, out, tam_str_len(out));
	tam_str_free(out);
	return ok;
}

/* Queue a built reply and free it. A reply that could never fit the
 * output cap gets an ERR instead of dropping the client (B35); a client
 * that stops reading still hits the cap on pending data and is dropped. */
static bool queue_reply(struct tp_ipc_client *c, tam_str_t reply) {
	bool ok = tam_str_len(reply) > TP_IPC_MAX_OUTBUF
		? ipc_send_err(c, "reply too large")
		: ipc_client_queue(c, reply, tam_str_len(reply));
	tam_str_free(reply);
	return ok;
}

/* Titles and app IDs are client-controlled and unbounded (B35). */
static bool parse_int32_token(const char **cursor, int32_t *out) {
	const char *p = *cursor;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!*p)
		return false;
	size_t n = strcspn(p, " \t");
	int64_t val = 0;
	if (tam_parse_i64(p, n, 10, 0, &val) != 0 ||
		val < INT32_MIN || val > INT32_MAX)
		return false;
	*out = (int32_t)val;
	*cursor = p + n;
	return true;
}

/* ---- Request handling ---- */

static bool handle_insert_text(struct tp_ipc_client *c, uint64_t window_id,
							   const char *text, size_t len) {
	struct tp_server *s = c->ipc->server;
	if (len > TP_IPC_INSERT_MAX || (len > 0 && !tam_utf8_valid(text, len)))
		return ipc_send_err(c, "invalid UTF-8");
	enum tp_wire_ime_insert_result res;
	if (s->locked) {
		res = TP_WIRE_IME_LOCKED;
	} else {
		struct tp_client *focused = tp_focused(s);
		if (!focused || focused->id != window_id) {
			res = TP_WIRE_IME_FOCUS_CHANGED;
		} else {
			res = tp_native_ime_insert(s, focused, text, len);
		}
	}
	tam_str_t reply = tam_str_new("OK\n");
	if (!reply)
		return ipc_send_err(c, "out of memory");
	reply = tam_str_cat(reply, tp_wire_ime_insert_result_name(res));
	reply = tam_str_cat(reply, "\nEND\n");
	if (!reply)
		return ipc_send_err(c, "out of memory");
	return queue_reply(c, reply);
}

static bool finish_body(struct tp_ipc_client *c) {
	c->body[c->body_len] = '\0';
	uint64_t wid = c->body_window_id;
	char *text = c->body;
	size_t len = c->body_len;
	c->body = NULL;
	c->body_need = 0;
	c->body_len = 0;
	c->body_window_id = 0;
	bool ok = handle_insert_text(c, wid, text, len);
	free(text);
	return ok;
}

static bool handle_line(struct tp_ipc_client *c, char *line) {
	struct tp_ipc_server *ipc = c->ipc;
	struct tp_server *s = ipc->server;

	while (*line == ' ' || *line == '\t')
		line++;
	size_t len = strlen(line);
	while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t' ||
					   line[len - 1] == '\r'))
		line[--len] = '\0';
	if (len == 0)
		return ipc_send_err(c, "empty command");

	char *sp = line;
	while (*sp && *sp != ' ' && *sp != '\t')
		sp++;
	const char *args = "";
	if (*sp) {
		*sp = '\0';
		args = sp + 1;
		while (*args == ' ' || *args == '\t')
			args++;
	}

	if (strcmp(line, "desktop") == 0) {
		if (!*args) {
			tam_str_t reply = tp_ipc_build_desktop(s);
			if (!reply)
				return ipc_send_err(c, "out of memory");
			return queue_reply(c, reply);
		}
		if (s->locked)
			return ipc_send_err(c, "session is locked");
		if (strcmp(args, "cycle") == 0) {
			if (!tp_desktop_cycle(s))
				return ipc_send_err(c, "could not change desktop mode");
		} else {
			char output[128], extra;
			int32_t number;
			const char *rest = args;
			if (strncmp(rest, "select ", 7) != 0)
				return ipc_send_err(c, "desktop expects select NUMBER OUTPUT or cycle");
			rest += 7;
			if (!parse_int32_token(&rest, &number) || number < 1 ||
				sscanf(rest, " %127s %c", output, &extra) != 1 ||
				!tp_desktop_select(tp_monitor_by_name(s, output), (unsigned int)number, false))
				return ipc_send_err(c, "unknown desktop selection or output");
		}
		return ipc_client_queue(c, "OK\nEND\n", 7);
	}

	if (strcmp(line, "version") == 0 || strcmp(line, "monitors") == 0 ||
		strcmp(line, "windows") == 0 || strcmp(line, "focused") == 0 ||
		strcmp(line, "tags") == 0 || strcmp(line, "cursor") == 0 ||
		strcmp(line, "binds") == 0 || strcmp(line, "actions") == 0 ||
		strcmp(line, "keyboards") == 0 ||
		strcmp(line, "devices") == 0 || strcmp(line, "chord") == 0 ||
		strcmp(line, "lock_state") == 0 || strcmp(line, "gamma") == 0 ||
		strcmp(line, "freeze") == 0 || strcmp(line, "visuals") == 0) {
		if (*args)
			return ipc_send_err(c, "command takes no arguments");
		tam_str_t reply = NULL;
		if (strcmp(line, "version") == 0)
			reply = tp_ipc_build_version(s);
		else if (strcmp(line, "monitors") == 0)
			reply = tp_ipc_build_monitors(s);
		else if (strcmp(line, "windows") == 0) {
			tp_arrange_flush(s);
			reply = tp_ipc_build_windows(s);
		} else if (strcmp(line, "focused") == 0) {
			tp_arrange_flush(s);
			reply = tp_ipc_build_focused(s);
		} else if (strcmp(line, "tags") == 0)
			reply = tp_ipc_build_tags(s);
		else if (strcmp(line, "cursor") == 0)
			reply = tp_ipc_build_cursor(s);
		else if (strcmp(line, "binds") == 0)
			reply = tp_ipc_build_binds(s);
		else if (strcmp(line, "actions") == 0)
			reply = tp_ipc_build_actions(s);
		else if (strcmp(line, "keyboards") == 0)
			reply = tp_ipc_build_keyboards(s);
		else if (strcmp(line, "devices") == 0)
			reply = tp_ipc_build_devices(s);
		else if (strcmp(line, "chord") == 0)
			reply = tp_ipc_build_chord(s);
		else if (strcmp(line, "lock_state") == 0)
			reply = tp_ipc_build_lock_state(s);
		else if (strcmp(line, "gamma") == 0)
			reply = tp_ipc_build_gamma(s);
		else if (strcmp(line, "freeze") == 0)
			reply = tp_ipc_build_freeze(s);
		else
			reply = tp_ipc_build_visuals(s);
		if (!reply)
			return ipc_send_err(c, "out of memory");
		return queue_reply(c, reply);
	}

	if (strcmp(line, "pixel") == 0) {
		if (s->locked)
			return ipc_send_err(c, "session is locked");
		int32_t lx = s->cursor ? (int32_t)lround(s->cursor->x) : 0;
		int32_t ly = s->cursor ? (int32_t)lround(s->cursor->y) : 0;
		if (*args) {
			const char *p = args;
			if (!parse_int32_token(&p, &lx) || !parse_int32_token(&p, &ly))
				return ipc_send_err(c, "pixel expects optional integer x y");
			while (*p == ' ' || *p == '\t')
				p++;
			if (*p != '\0')
				return ipc_send_err(c, "pixel expects at most two arguments");
		}
		uint8_t rgb[3] = {0, 0, 0};
		char err[128] = {0};
		if (!tp_capture_sample_pixel(s, lx, ly, rgb, err, sizeof(err)))
			return ipc_send_err(c, err[0] ? err : "pixel sample failed");
		tam_str_t reply = tam_str_new("OK\n");
		if (!reply)
			return ipc_send_err(c, "out of memory");
		reply = tam_str_cat_printf(
			reply,
			"pixel\tx=%d\ty=%d\tr=%u\tg=%u\tb=%u\thex=#%02x%02x%02x\nEND\n",
			lx, ly, (unsigned)rgb[0], (unsigned)rgb[1], (unsigned)rgb[2],
			(unsigned)rgb[0], (unsigned)rgb[1], (unsigned)rgb[2]);
		if (!reply)
			return ipc_send_err(c, "out of memory");
		return queue_reply(c, reply);
	}

	if (strcmp(line, "screen") == 0) {
		if (!*args) {
			if (!tp_screen_linked(s))
				return ipc_send_err(c, "not started from tam-balm");
			tam_str_t reply = tam_str_new("OK\n");
			if (!reply)
				return ipc_send_err(c, "out of memory");
			reply = tam_str_cat_printf(reply, "screen\tlinked=1\tgiven=%d\nEND\n",
				tp_session_is_released(s->session) ? 1 : 0);
			if (!reply)
				return ipc_send_err(c, "out of memory");
			return queue_reply(c, reply);
		}
		const char *why = "screen takes give or take";
		bool done = strcmp(args, "give") == 0 ? tp_screen_give(s, &why) :
			strcmp(args, "take") == 0 && tp_screen_take(s, &why);
		return done ? ipc_client_queue(c, "OK\nEND\n", 7) : ipc_send_err(c, why);
	}

	if (strcmp(line, "lock") == 0) {
		if (*args)
			return ipc_send_err(c, "lock takes no arguments");
		if (tp_session_is_released(s->session))
			return ipc_send_err(c, "the displays are given");
		if (tp_ipc_locker_running(s))
			return ipc_send_err(c, "locker already running");
		if (!s->settings.locker[0])
			return ipc_send_err(c, "no locker configured");
		char *locker = tp_command_path(s->settings.locker);
		const char *argv[] = {locker, NULL};
		bool started = locker && access(locker, X_OK) == 0 &&
			tp_session_lock_launch_argv(s, argv);
		free(locker);
		if (!started)
			return ipc_send_err(c, "could not start configured locker");
		return ipc_client_queue(c, "OK\nEND\n", 7);
	}

	if (strcmp(line, "launch") == 0) {
		char verb[8], err[128] = {0};
		struct tp_launch_notice notice;
		if (!tp_launch_parse(args, verb, &notice, err, sizeof(err)))
			return ipc_send_err(c, err);
		if (s->locked)
			return ipc_send_err(c, "session is locked");
		if (strcmp(verb, "end") == 0)
			return tp_launch_end(s, notice.id) ? ipc_client_queue(c, "OK\nEND\n", 7)
				: ipc_send_err(c, "no such launch");
		const char *id = strcmp(verb, "new") == 0 ? tp_launch_new(s, &notice)
			: tp_launch_join(s, &notice);
		if (!id)
			return ipc_send_err(c, "could not open a frame");
		tam_str_t reply = tam_str_new("OK\nlaunch\tid=");
		reply = tam_str_cat(reply, id);
		reply = tam_str_cat(reply, "\nEND\n");
		if (!reply)
			return ipc_send_err(c, "out of memory");
		return queue_reply(c, reply);
	}

	if (strcmp(line, "reload") == 0) {
		if (*args)
			return ipc_send_err(c, "reload takes no arguments");
		char err[512] = {0};
		if (!tp_server_reload(s, err, sizeof(err)))
			return ipc_send_err(c, err[0] ? err : "reload failed");
		return ipc_client_queue(c, "OK\nEND\n", 7);
	}

	if (strcmp(line, "dispatch") == 0) {
		struct tp_action act;
		char mon_name[128];
		char err[256] = {0};
		if (!tp_ipc_parse_dispatch(args, &act, mon_name, sizeof(mon_name), err,
								   sizeof(err)))
			return ipc_send_err(c, err[0] ? err : "invalid dispatch");

		if (s->locked && act.kind != TP_ACT_DPMS)
			return ipc_send_err(c, "session is locked");

		if ((act.kind == TP_ACT_MONITOR_FOCUS ||
			 act.kind == TP_ACT_MONITOR_MOVE) &&
			act.dir == 0) {
			struct tp_monitor *m = tp_monitor_by_name(s, mon_name);
			if (!m)
				return ipc_send_err(c, "unknown monitor");
			if (act.kind == TP_ACT_MONITOR_FOCUS) {
				tp_monitor_focus(s, m);
			} else {
				struct tp_client *fc = tp_focused(s);
				if (fc)
					tp_client_set_monitor(fc, m, false);
			}
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_MONITOR_SCALE) {
			if (!tp_monitor_set_scale(s, act.cmd, act.scale))
				return ipc_send_err(c, "monitor scale failed");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_MONITOR_MODE) {
			char why[128] = {0};
			if (!tp_monitor_set_mode(s, act.cmd, act.mode_w, act.mode_h,
									 act.mode_refresh, why, sizeof(why)))
				return ipc_send_err(c, why[0] ? why : "monitor mode failed");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_MONITOR_ENABLE) {
			char why[128] = {0};
			if (!tp_monitor_set_enabled(s, act.cmd, act.dir != 0, why,
										sizeof(why)))
				return ipc_send_err(c, why[0] ? why : "monitor enable failed");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if ((act.kind == TP_ACT_CLOSE || act.kind == TP_ACT_PIN ||
			 act.kind == TP_ACT_FLOAT_SET || act.kind == TP_ACT_RESIZE_EXACT ||
			 act.kind == TP_ACT_MOVE_EXACT || act.kind == TP_ACT_CENTER ||
			 act.kind == TP_ACT_RAISE || act.kind == TP_ACT_TAG_MOVE ||
			 act.kind == TP_ACT_TAG_ADD ||
			 act.kind == TP_ACT_TAG_TOGGLE_CLIENT) &&
			act.target_id != 0 && !tp_client_by_id(s, act.target_id)) {
			return ipc_send_err(c, "unknown window");
		}

		if (act.kind == TP_ACT_DPMS) {
			struct tp_monitor *m = tp_monitor_by_name(s, mon_name);
			if (!m || !m->output)
				return ipc_send_err(c, "unknown monitor");
			if (!tp_output_power_set(s, m->output, act.dir != 0))
				return ipc_send_err(c, "dpms failed");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_GAMMA) {
			if (!tp_gamma_set(s, act.gamma_temp))
				return ipc_send_err(c, "gamma failed");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_FREEZE) {
			if (act.dir != 0) {
				if (!tp_capture_freeze(s))
					return ipc_send_err(c, "freeze failed");
			} else {
				tp_capture_unfreeze(s);
			}
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_TAG_VIEW || act.kind == TP_ACT_TAG_TOGGLE_VIEW) {
			struct tp_monitor *m = mon_name[0] ? tp_monitor_by_name(s, mon_name) : s->selmon;
			if (!tp_desktop_tag(m, act.tag, act.kind == TP_ACT_TAG_TOGGLE_VIEW))
				return ipc_send_err(c, "tag unavailable on this desktop or output");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_SEND_KEY) {
			struct tp_client *target = tp_focused(s);
			if (act.target_id && (!target || target->id != act.target_id))
				return ipc_send_err(c, "focused window changed");
			if (!tp_keyboard_send_key(s, act.mods, act.sym))
				return ipc_send_err(c, "could not send key");
			return ipc_client_queue(c, "OK\nEND\n", 7);
		}

		if (act.kind == TP_ACT_QUIT) {
			/* Send reply before requesting termination. */
			ipc_client_queue(c, "OK\nEND\n", 7);
			tp_action_run(s, &act);
			return true;
		}
		tp_action_run(s, &act);
		return ipc_client_queue(c, "OK\nEND\n", 7);
	}

	if (strcmp(line, "run-action") == 0) {
		char id[TAM_ACTIONS_MAX_ID + 1];
		uint64_t window_id = 0;
		char err[256] = {0};
		if (!tp_ipc_parse_run_action(args, id, sizeof(id), &window_id, err,
									 sizeof(err)))
			return ipc_send_err(c, err[0] ? err : "invalid run-action");
		const char *text_status = NULL;
		enum tp_action_run_kind rk =
			tp_actions_run_id(s, id, window_id, &text_status, err, sizeof(err));
		if (rk == TP_ACTION_RUN_TEXT_RESULT) {
			tam_str_t reply = tam_str_new("OK\n");
			if (!reply)
				return ipc_send_err(c, "out of memory");
			reply = tam_str_cat(reply, text_status ? text_status : "no-editor");
			reply = tam_str_cat(reply, "\nEND\n");
			if (!reply)
				return ipc_send_err(c, "out of memory");
			return queue_reply(c, reply);
		}
		if (rk == TP_ACTION_RUN_RAN)
			return ipc_client_queue(c, "OK\nran\nEND\n", 11);
		return ipc_send_err(c, err[0] ? err : "action failed");
	}

	if (strcmp(line, "insert-text") == 0) {
		uint64_t window_id = 0;
		size_t body_len = 0;
		char err[128] = {0};
		if (!tp_ipc_parse_insert_text(args, &window_id, &body_len,
									  err, sizeof(err))) {
			c->close_after_write = true;
			return ipc_send_err(c, err[0] ? err : "invalid insert-text");
		}
		if (body_len == 0)
			return handle_insert_text(c, window_id, "", 0);
		c->body = malloc(body_len + 1);
		if (!c->body) {
			c->close_after_write = true;
			return ipc_send_err(c, "out of memory");
		}
		c->body_need = body_len;
		c->body_len = 0;
		c->body_window_id = window_id;
		return true;
	}

	if (strcmp(line, "subscribe") == 0) {
		uint32_t mask = 0;
		char err[128] = {0};
		if (!tp_ipc_parse_subscribe(args, &mask, err, sizeof(err)))
			return ipc_send_err(c, err[0] ? err : "invalid subscribe");

		for (int k = 0; k < TP_EVENT_COUNT; k++) {
			bool had = (c->sub_mask & (1u << k)) != 0;
			bool want = (mask & (1u << k)) != 0;
			if (!had && want)
				ipc->sub_counts[k]++;
			else if (had && !want && ipc->sub_counts[k] > 0)
				ipc->sub_counts[k]--;
		}
		c->sub_mask = mask;
		return ipc_client_queue(c, "OK\n", 3);
	}

	return ipc_send_err(c, "unknown command");
}

static void on_client_event(int fd, unsigned events, void *data) {
	struct tp_ipc_client *c = data;

	/* A sender may write its request and leave without waiting for the
	 * reply (launch.md), so what it wrote is still read. */
	if ((events & TAM_FD_ERROR) &&
		(!(events & TAM_FD_READ) || c->close_after_write)) {
		ipc_client_destroy(c);
		return;
	}

	if (events & TAM_FD_WRITE) {
		if (!ipc_client_flush(c)) {
			ipc_client_destroy(c);
			return;
		}
		if (c->close_after_write && (!c->wbuf || c->woff >= tam_str_len(c->wbuf))) {
			ipc_client_destroy(c);
			return;
		}
		ipc_client_update_events(c);
	}

	if ((events & TAM_FD_READ) && !c->close_after_write) {
		for (;;) {
			if (c->body_need > 0) {
				size_t rem = c->body_need - c->body_len;
				if (c->rlen > 0) {
					size_t take = c->rlen < rem ? c->rlen : rem;
					memcpy(c->body + c->body_len, c->rbuf, take);
					c->body_len += take;
					c->rlen -= take;
					if (c->rlen > 0)
						memmove(c->rbuf, c->rbuf + take, c->rlen);
					if (c->body_len == c->body_need) {
						if (!finish_body(c)) {
							ipc_client_destroy(c);
							return;
						}
						goto drain_lines;
					}
					continue;
				}
				ssize_t n = read(fd, c->body + c->body_len, rem);
				if (n < 0) {
					if (errno == EINTR)
						continue;
					if (errno == EAGAIN || errno == EWOULDBLOCK)
						break;
					ipc_client_destroy(c);
					return;
				}
				if (n == 0) {
					ipc_client_destroy(c);
					return;
				}
				if (memchr(c->body + c->body_len, '\0', (size_t)n) != NULL) {
					ipc_send_err(c, "NUL byte in request");
					c->close_after_write = true;
					if (!c->wbuf || c->woff >= tam_str_len(c->wbuf)) {
						ipc_client_destroy(c);
						return;
					}
					ipc_client_update_events(c);
					return;
				}
				c->body_len += (size_t)n;
				if (c->body_len == c->body_need) {
					if (!finish_body(c)) {
						ipc_client_destroy(c);
						return;
					}
				}
				continue;
			}
			size_t avail = TP_IPC_MAX_LINE - c->rlen;
			if (avail == 0) {
				ipc_send_err(c, "line too long");
				c->close_after_write = true;
				if (!c->wbuf || c->woff >= tam_str_len(c->wbuf)) {
					ipc_client_destroy(c);
					return;
				}
				ipc_client_update_events(c);
				return;
			}
			ssize_t n = read(fd, c->rbuf + c->rlen, avail);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				if (errno == EAGAIN || errno == EWOULDBLOCK)
					break;
				ipc_client_destroy(c);
				return;
			}
			if (n == 0) {
				ipc_client_destroy(c);
				return;
			}
			if (memchr(c->rbuf + c->rlen, '\0', (size_t)n) != NULL) {
				ipc_send_err(c, "NUL byte in request");
				c->close_after_write = true;
				if (!c->wbuf || c->woff >= tam_str_len(c->wbuf)) {
					ipc_client_destroy(c);
					return;
				}
				ipc_client_update_events(c);
				return;
			}
			c->rlen += (size_t)n;

		drain_lines:
			{
				/* Dispatch in place. Preserve a partial line or the beginning
				 * of an insert-text body with one move per batch. */
				size_t consumed = 0;
				while (!c->body_need && !c->close_after_write && consumed < c->rlen) {
					char *line = c->rbuf + consumed;
					char *nl = memchr(line, '\n', c->rlen - consumed);
					if (!nl)
						break;
					*nl = '\0';
					if (!handle_line(c, line)) {
						ipc_client_destroy(c);
						return;
					}
					consumed = (size_t)(nl - c->rbuf) + 1;
				}
				c->rlen -= consumed;
				if (consumed && c->rlen)
					memmove(c->rbuf, c->rbuf + consumed, c->rlen);
				if (c->close_after_write) {
					if (!c->wbuf || c->woff >= tam_str_len(c->wbuf)) {
						ipc_client_destroy(c);
						return;
					}
					ipc_client_update_events(c);
					return;
				}
			}
		}
	}

}

static void on_accept(int fd, unsigned events, void *data) {
	struct tp_ipc_server *ipc = data;
	if (events & TAM_FD_ERROR)
		return;

	for (;;) {
		int cfd = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (cfd < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			tam_log_warn("ipc accept: %s", strerror(errno));
			break;
		}

		uid_t peer;
		if (tam_sock_peer_uid(cfd, &peer) < 0 || peer != getuid()) {
			tam_log_warn("ipc: rejected peer (uid check failed)");
			close(cfd);
			continue;
		}

		if (ipc->client_count >= TP_IPC_MAX_CLIENTS) {
			tam_log_warn("ipc: client limit (%d) reached", TP_IPC_MAX_CLIENTS);
			close(cfd);
			continue;
		}

		struct tp_ipc_client *c = calloc(1, sizeof(*c));
		if (!c) {
			close(cfd);
			continue;
		}
		c->ipc = ipc;
		c->fd = cfd;
		if (tam_loop_watch(ipc->server->event_loop, cfd, TAM_FD_READ,
						   on_client_event, c) < 0) {
			close(cfd);
			free(c);
			continue;
		}
		tp_list_insert(&ipc->clients, &c->link);
		ipc->client_count++;
	}
}

bool tp_ipc_start(struct tp_server *s) {
	if (!s || !s->event_loop || !s->socket)
		return false;

	const char *rdir = getenv("XDG_RUNTIME_DIR");
	char path[PATH_MAX];
	if (!tp_ipc_socket_path(path, sizeof(path), rdir, s->socket)) {
		tam_log_error("ipc: cannot build socket path for '%s'", s->socket);
		return false;
	}

	/* $XDG_RUNTIME_DIR/tam-pane: created 0700, and refused unless it and
	 * the runtime directory are real directories owned by us and closed
	 * to everyone else. */
	char *dir = tam_runtime_dir("tam-pane");
	if (!dir) {
		tam_log_error("ipc: runtime directory: %s", strerror(errno));
		return false;
	}
	free(dir);

	/* A socket left by a compositor that died is replaced; a live one, or
	 * anything that is not a socket, is never removed. */
	int fd = tam_sock_listen(path, 0600, 16);
	if (fd < 0) {
		tam_log_error("ipc: listen %s: %s", path,
					  errno == EADDRINUSE ? "another compositor is using it"
										  : strerror(errno));
		return false;
	}
	int fl = fcntl(fd, F_GETFL);
	if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) {
		tam_log_error("ipc: %s: %s", path, strerror(errno));
		close(fd);
		unlink(path);
		return false;
	}

	struct tp_ipc_server *ipc = calloc(1, sizeof(*ipc));
	if (!ipc) {
		close(fd);
		unlink(path);
		return false;
	}
	ipc->server = s;
	ipc->listen_fd = fd;
	snprintf(ipc->socket_path, sizeof(ipc->socket_path), "%s", path);
	ipc->socket_created = true;
	tp_list_init(&ipc->clients);

	if (tam_loop_watch(s->event_loop, fd, TAM_FD_READ, on_accept, ipc) < 0) {
		close(fd);
		unlink(path);
		free(ipc);
		return false;
	}

	s->ipc = ipc;
	setenv("TAM_PANE_SOCKET", ipc->socket_path, 1);
	return true;
}

void tp_ipc_finish(struct tp_server *s) {
	if (!s || !s->ipc)
		return;
	struct tp_ipc_server *ipc = s->ipc;
	s->ipc = NULL;

	struct tp_ipc_client *c, *tmp;
	tp_list_for_each_safe(c, tmp, &ipc->clients, link) {
		ipc_client_destroy(c);
	}
	tam_loop_unwatch(s->event_loop, ipc->listen_fd);
	close(ipc->listen_fd);
	if (ipc->socket_created && ipc->socket_path[0])
		unlink(ipc->socket_path);
	free(ipc);
}

bool tp_ipc_has_subscribers(const struct tp_server *s,
							enum tp_event_kind kind) {
	if (!s || !s->ipc || kind >= TP_EVENT_COUNT)
		return false;
	return s->ipc->sub_counts[kind] > 0;
}

void tp_ipc_emit_event(struct tp_server *s, const struct tp_event *ev) {
	if (!s || !s->ipc || !ev || ev->kind >= TP_EVENT_COUNT)
		return;
	struct tp_ipc_server *ipc = s->ipc;
	if (ipc->sub_counts[ev->kind] == 0)
		return;

	tam_str_t line = tam_str_new("");
	if (!line)
		return;
	line = tp_ipc_format_event(line, ev);
	if (!line || tam_str_len(line) == 0) {
		tam_str_free(line);
		return;
	}

	uint32_t bit = 1u << ev->kind;
	struct tp_ipc_client *c, *tmp;
	tp_list_for_each_safe(c, tmp, &ipc->clients, link) {
		if ((c->sub_mask & bit) == 0)
			continue;
		if (!ipc_client_queue(c, line, tam_str_len(line))) {
			tam_log_warn("ipc: disconnecting slow subscriber");
			ipc_client_destroy(c);
		}
	}
	tam_str_free(line);
}
