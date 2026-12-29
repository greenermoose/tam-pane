/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Server-side Unix domain IPC listener, request dispatcher, and non-blocking
 * event fan-out.
 *
 * No blocking I/O on the compositor event loop: every socket is non-blocking,
 * outbound data is buffered per client with a hard TP_IPC_MAX_OUTBUF cap, and
 * slow subscribers that exceed the cap are disconnected cleanly.
 */
#define _GNU_SOURCE
#include "tam-pane/ipc.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/cursor.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/visuals.h"
#include "tam-pane/visuals_math.h"
#include "tam-pane/input.h"
#include "tam-pane/layer.h"
#include "tam-pane/launch.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/output_power.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/workspace.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <tam.h>
#include <tam_keymap.h>
#include <tam_uni.h>
#include <unistd.h>
#include "tam-pane/platform/native.h"

struct tp_ipc_client {
	struct tp_list link;
	struct tp_ipc_server *ipc;
	int fd;
	char rbuf[TP_IPC_MAX_LINE + 1];
	size_t rlen;
	char *body;
	size_t body_need;
	size_t body_len;
	uint64_t body_window_id;
	tam_str_t wbuf;
	size_t woff;
	uint32_t sub_mask;
	bool close_after_write;
};

struct tp_ipc_server {
	struct tp_server *server;
	int listen_fd;
	char socket_path[PATH_MAX];
	bool socket_created;
	struct tp_list clients; /* tp_ipc_client.link */
	size_t client_count;
	uint32_t sub_counts[TP_EVENT_COUNT];
};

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
#define TP_IPC_MAX_FIELD 512

/* ---- Reply builders ---- */

static tam_str_t append_window_line(tam_str_t out, const struct tp_server *s,
									const struct tp_client *c) {
	const char *mon = (c->mon && c->mon->output && c->mon->output->name)
						  ? c->mon->output->name
						  : "";
	const char *app_id = tp_client_app_id(c);
	const char *title = tp_client_title(c);
	if (!app_id)
		app_id = "";
	if (!title)
		title = "";
	bool focused = (s->focused_client == c);

	out = tam_str_cat(out, "window\tmonitor=");
	out = tp_ipc_escape_append(out, mon);
	/* Only the empty frame of a program that is starting says so. */
	if (tp_launch_is_frame(c))
		out = tam_str_cat(out, "\tloading=1");
	out = tam_str_cat_printf(
		out,
		"\tid=0x%llx\tpid=%d\ttags=%u\tfocused=%d\tfloating=%d\tfullscreen=%d"
		"\tpinned=%d\tscratchpad=%d\txwayland=%d\tx=%d\ty=%d\tw=%d\th=%d\tapp_id=",
		(unsigned long long)c->id, tp_client_pid(c), c->tags, focused ? 1 : 0,
		c->floating ? 1 : 0, c->fullscreen ? 1 : 0, c->pinned ? 1 : 0,
		c->scratchpad ? 1 : 0, 0, c->geom.x,
		c->geom.y, c->geom.w, c->geom.h);
	out = tp_ipc_escape_append_capped(out, app_id, TP_IPC_MAX_FIELD);
	out = tam_str_cat(out, "\ttitle=");
	out = tp_ipc_escape_append_capped(out, title, TP_IPC_MAX_FIELD);
	return tam_str_cat_len(out, "\n", 1);
}

static tam_str_t build_version(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\nversion\tversion=");
	out = tp_ipc_escape_append(out, TP_VERSION);
	out = tam_str_cat(out, "\tsocket=");
	out = tp_ipc_escape_append(out, s->socket ? s->socket : "");
	out = tam_str_cat(out, "\tdisplay=");
	return tam_str_cat(out, "\nEND\n");
}

static tam_str_t build_monitors(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		const char *name =
			(m->output && m->output->name) ? m->output->name : "";
		const char *desc = "";
		if (m->output && m->output->description && *m->output->description)
			desc = m->output->description;
		else if (m->output && m->output->model && *m->output->model)
			desc = m->output->model;
		int dpms = (m->output && !m->output->enabled) ? 0 : 1;
		int enabled = m->disabled ? 0 : 1;
		float scale = m->output ? m->output->scale : 1.0f;
		int phys_w = m->output ? m->output->width : m->area.w;
		int phys_h = m->output ? m->output->height : m->area.h;
		int refresh = m->output ? m->output->refresh : 0;
		int transform = m->output ? (int)m->output->transform : 0;
		tp_tags_t cur = tp_tagview_current(&m->view);
		tp_tags_t prev = m->view.slot[m->view.cur ^ 1u];
		out = tam_str_cat(out, "monitor\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_printf(
			out,
			"\tx=%d\ty=%d\tw=%d\th=%d\tphys_w=%d\tphys_h=%d\trefresh=%d\ttransform=%d"
			"\tusable_x=%d\tusable_y=%d\tusable_w=%d\tusable_h=%d"
			"\tscale=%.2f\ttags=%u\tprev_tags=%u\tfocused=%d\tlayout=%s\tdpms=%d\tdescription=",
			m->area.x, m->area.y, m->area.w, m->area.h, phys_w, phys_h, refresh,
			transform, m->usable.x, m->usable.y, m->usable.w, m->usable.h,
			scale, cur, prev, s->selmon == m ? 1 : 0,
			tp_layout_kind_name(tp_monitor_layout(m)->kind), dpms);
		out = tp_ipc_escape_append(out, desc);
		out = tam_str_cat_printf(out, "\tenabled=%d\n", enabled);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_windows(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!c->mapped)
			continue;
		out = append_window_line(out, s, c);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_focused(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_client *c = tp_focused(s);
	if (c && c->mapped)
		out = append_window_line(out, s, c);
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_tags(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		tp_tags_t occupied = 0;
		struct tp_client *c;
		tp_list_for_each(c, &s->clients, link) {
			if (c->mapped && c->mon == m && !c->scratchpad)
				occupied |= c->tags;
		}
		const char *name =
			(m->output && m->output->name) ? m->output->name : "";
		out = tam_str_cat(out, "tag\tmonitor=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_printf(
			out, "\tview=%u\tprev_view=%u\toccupied=%u\tfocused=%d\n",
			tp_tagview_current(&m->view), m->view.slot[m->view.cur ^ 1u],
			occupied, s->selmon == m ? 1 : 0);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static bool desktop_list_window(const struct tp_client *c, const char **local) {
	*local = NULL;
	if (!c->mapped || (c->scratchpad && !c->scratchpad_visible))
		return false;
	if (c->scratchpad || (c->floating && c->pinned)) {
		if (!c->mon || !tp_client_visible(c))
			return false;
		*local = c->mon->output->name;
	}
	return true;
}

static tam_str_t build_desktop(struct tp_server *s) {
	enum { WINDOW_LIMIT = 128 };
	struct tp_client *c;
	tp_tags_t occupied = 0, omitted = 0;
	unsigned int total = 0;
	const char *local;
	tp_list_for_each(c, &s->clients, link) {
		if (!desktop_list_window(c, &local))
			continue;
		total++;
		if (!local) {
			occupied |= c->tags;
			if (total > WINDOW_LIMIT)
				omitted |= c->tags;
		}
	}
	tam_str_t out = tam_str_new("OK\n");
	const char *mode = s->desktop_outputs < 2 ? "-" :
		s->desktop_mode == TP_DESKTOP_SET ? "S" :
		s->desktop_mode == TP_DESKTOP_MIRROR ? "M" : "O";
	out = tam_str_cat_printf(out, "desktop\t%s\t%u\t%u\t%u\t%u\n",
		mode, tp_desktop_count(s), s->desktop_outputs, occupied, omitted);
	struct tp_monitor *focus_mon =
		(s->focused_layer && s->focused_layer->mon) ? s->focused_layer->mon :
		(s->focused_client && s->focused_client->mon) ? s->focused_client->mon :
		s->selmon;
	struct tp_monitor *pointer_mon =
		s->cursor ? tp_monitor_at(s, s->cursor->x, s->cursor->y) : NULL;
	for (unsigned int i = 0; out && i < s->desktop_outputs; i++) {
		struct tp_monitor *m = tp_desktop_output(s, i);
		unsigned int flags = (m == focus_mon ? 1u : 0u) |
			(m == pointer_mon ? 2u : 0u);
		out = tam_str_cat(out, "output\t");
		out = tp_ipc_escape_append(out, m->output->name);
		out = tam_str_cat_printf(out, "\t%u\t%u\n", tp_desktop_selection(m), flags);
	}
	unsigned int windows = 0;
	tp_list_for_each(c, &s->clients, link) {
		if (!out || windows == WINDOW_LIMIT)
			break;
		if (!desktop_list_window(c, &local))
			continue;
		const char *title = tp_client_title(c);
		if (!title || !*title)
			title = tp_client_app_id(c);
		char label[145];
		snprintf(label, sizeof(label), "%.144s", title && *title ? title : "Untitled window");
		out = tam_str_cat_printf(out, "window\t%u\t", local ? 0 : c->tags);
		out = tp_ipc_escape_append(out, local ? local : "");
		out = tam_str_cat(out, "\t");
		out = tp_ipc_escape_append(out, label);
		out = tam_str_cat(out, "\n");
		windows++;
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_cursor(struct tp_server *s) {
	int x = 0, y = 0;
	const char *mon_name = "";
	if (s->cursor) {
		x = (int)s->cursor->x;
		y = (int)s->cursor->y;
		struct tp_monitor *m = tp_monitor_at(s, s->cursor->x, s->cursor->y);
		if (m && m->output && m->output->name)
			mon_name = m->output->name;
	}
	tam_str_t out = tam_str_new("OK\ncursor\t");
	out = tam_str_cat_printf(out, "x=%d\ty=%d\tmonitor=", x, y);
	out = tp_ipc_escape_append(out, mon_name);
	return tam_str_cat(out, "\nEND\n");
}

struct bind_iter_ctx {
	tam_str_t out;
};

static void append_mods(tam_str_t *outp, uint32_t mods) {
	if (!*outp)
		return;
	if (mods == 0) {
		*outp = tam_str_cat(*outp, "none");
		return;
	}
	bool first = true;
	static const struct {
		uint32_t bit;
		const char *name;
	} table[] = {
		{TP_MOD_META, "Meta"},
		{TP_MOD_CTRL, "Ctrl"},
		{TP_MOD_ALT, "Alt"},
		{TP_MOD_SHIFT, "Shift"},
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (mods & table[i].bit) {
			if (!first)
				*outp = tam_str_cat_len(*outp, "+", 1);
			*outp = tam_str_cat(*outp, table[i].name);
			first = false;
			if (!*outp)
				return;
		}
	}
}

static void on_each_bind(const struct tp_lua_bind_info *info, void *userdata) {
	struct bind_iter_ctx *ctx = userdata;
	if (!ctx->out)
		return;
	char key_name[64];
	if (info->keycode > 0) {
		snprintf(key_name, sizeof(key_name), "code:%u", info->keycode);
	} else if (tam_keysym_to_name(info->sym, key_name, sizeof(key_name)) < 0) {
		snprintf(key_name, sizeof(key_name), "0x%x", (unsigned)info->sym);
	}

	ctx->out = tam_str_cat(ctx->out, "bind\tmods=");
	append_mods(&ctx->out, info->mods);
	ctx->out = tam_str_cat(ctx->out, "\tkey=");
	ctx->out = tp_ipc_escape_append(ctx->out, key_name);
	ctx->out = tam_str_cat_printf(ctx->out, "\tlocked=%d\taction=",
								  info->allow_locked ? 1 : 0);
	if (info->is_lua)
		ctx->out = tam_str_cat(ctx->out, "lua");
	else
		ctx->out = tp_ipc_format_action(ctx->out, &info->action);
	if (info->desc[0]) {
		ctx->out = tam_str_cat(ctx->out, "\tdesc=");
		ctx->out = tp_ipc_escape_append(ctx->out, info->desc);
	}
	ctx->out = tam_str_cat_len(ctx->out, "\n", 1);
}

static tam_str_t build_binds(const struct tp_server *s) {
	struct bind_iter_ctx ctx = {.out = tam_str_new("OK\n")};
	if (s->lua)
		tp_lua_for_each_bind(s->lua, on_each_bind, &ctx);
	size_t n = tp_actions_count(&s->actions);
	for (size_t i = 0; i < n && ctx.out; i++) {
		const struct tam_action_entry *e = tp_actions_get(&s->actions, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		for (size_t ti = 0; ti < e->trigger_count && ctx.out; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_CHORD)
				continue;
			if (tp_actions_chord_conflicted(&s->actions, e->id, &t->chord))
				continue;
			char key_name[64];
			if (t->chord.keycode > 0) {
				snprintf(key_name, sizeof(key_name), "code:%u",
						 t->chord.keycode);
			} else if (tam_keysym_to_name(t->chord.keysym, key_name,
										  sizeof(key_name)) < 0) {
				snprintf(key_name, sizeof(key_name), "0x%x",
						 (unsigned)t->chord.keysym);
			}
			ctx.out = tam_str_cat(ctx.out, "bind\tmods=");
			append_mods(&ctx.out, tp_actions_mods_to_tp(t->chord.mods));
			ctx.out = tam_str_cat(ctx.out, "\tkey=");
			ctx.out = tp_ipc_escape_append(ctx.out, key_name);
			ctx.out = tam_str_cat(ctx.out, "\tlocked=0\taction=action:");
			ctx.out = tp_ipc_escape_append(ctx.out, e->id ? e->id : "");
			if (e->title && e->title[0]) {
				ctx.out = tam_str_cat(ctx.out, "\tdesc=");
				ctx.out = tp_ipc_escape_append(ctx.out, e->title);
			}
			ctx.out = tam_str_cat_len(ctx.out, "\n", 1);
		}
	}
	return tam_str_cat(ctx.out, "END\n");
}

static tam_str_t build_actions(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	size_t count = tp_actions_count(&s->actions);
	size_t conflicts = tp_actions_conflict_count(&s->actions);
	out = tam_str_cat(out, "actions\tsha256=");
	out = tp_ipc_escape_append(out, tp_actions_sha256(&s->actions));
	out = tam_str_cat_printf(out, "\tcount=%zu\tconflicts=%zu\n", count,
							 conflicts);
	for (size_t i = 0; i < count && out; i++) {
		const struct tam_action_entry *e = tp_actions_get(&s->actions, i);
		char triggers[512];
		tp_actions_format_triggers(e, triggers, sizeof(triggers));
		out = tam_str_cat(out, "action\tid=");
		out = tp_ipc_escape_append(out, e->id ? e->id : "");
		out = tam_str_cat(out, "\ttitle=");
		out = tp_ipc_escape_append(out, (e->title && e->title[0]) ? e->title
																  : (e->id ? e->id : ""));
		out = tam_str_cat(out, "\tcontext=");
		out = tp_ipc_escape_append(out, e->context ? e->context : "");
		out = tam_str_cat_printf(out, "\tkind=%s\tdisabled=%d\ttriggers=",
								 tp_actions_kind_name(e->kind),
								 e->disabled ? 1 : 0);
		out = tp_ipc_escape_append(out, triggers);
		out = tam_str_cat(out, "\tfile=");
		out = tp_ipc_escape_append(out, e->file ? e->file : "");
		out = tam_str_cat_printf(out, "\tline=%u\n", e->line);
	}
	for (size_t i = 0; i < conflicts && out; i++) {
		const struct tp_action_conflict *cf =
			tp_actions_conflict_get(&s->actions, i);
		out = tam_str_cat(out, "conflict\tid=");
		out = tp_ipc_escape_append(out, cf->id);
		out = tam_str_cat(out, "\tchord=");
		out = tp_ipc_escape_append(out, cf->chord_str);
		out = tam_str_cat(out, "\tfile=");
		out = tp_ipc_escape_append(out, cf->file);
		out = tam_str_cat_printf(out, "\tline=%u\tlua_desc=", cf->line);
		out = tp_ipc_escape_append(out, cf->lua_desc);
		out = tam_str_cat_len(out, "\n", 1);
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_keyboards(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_hw_keyboard *seat_kb = s->kb_group ? &s->kb_group->keyboard : NULL;
	struct tp_hw_keyboard *group_kb = s->kb_group ? &s->kb_group->keyboard : NULL;
	struct tp_keyboard *k;
	bool first = true;
	tp_list_for_each(k, &s->keyboards, link) {
		if (!k->wlr)
			continue;
		struct tp_hw_keyboard *state_kb = (k->grouped && group_kb) ? group_kb : k->wlr;
		const char *name = k->wlr->base.name ? k->wlr->base.name : "";
		uint32_t group = state_kb->modifiers.group;
		const char *active_keymap = "";
		tam_str_t layouts = tam_str_new("");
		if (tam_keymap_num_groups(&s->tam_keymap) > 0) {
			uint32_t num = tam_keymap_num_groups(&s->tam_keymap);
			if (group >= num)
				group = 0;
			active_keymap = tam_keymap_group_name(&s->tam_keymap, group);
			for (uint32_t i = 0; i < num; i++) {
				if (i > 0)
					layouts = tam_str_cat_len(layouts, ",", 1);
				layouts = tam_str_cat(
					layouts, tam_keymap_group_name(&s->tam_keymap, i));
			}
		}
		bool is_main = (k->wlr == seat_kb) ||
					   (k->grouped && group_kb && seat_kb == group_kb && first);
		out = tam_str_cat(out, "keyboard\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat(out, "\tlayout=");
		out = tp_ipc_escape_append(out, layouts ? layouts : "");
		out = tam_str_cat(out, "\tactive_keymap=");
		out = tp_ipc_escape_append(out, active_keymap);
		out = tam_str_cat_printf(out, "\tactive_layout_index=%u\tmain=%d\n",
								 group, is_main ? 1 : 0);
		first = false;
		tam_str_free(layouts);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_devices(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_input_device *d;
	tp_list_for_each(d, &s->input_devices, link) {
		if (!d->wlr)
			continue;
		const char *type = tp_input_device_kind_name(d->kind);
		const char *name = d->name[0] ? d->name
			: (d->wlr->name ? d->wlr->name : "");
		out = tam_str_cat(out, "device\ttype=");
		out = tp_ipc_escape_append(out, type);
		out = tam_str_cat(out, "\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_len(out, "\n", 1);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_chord(const struct tp_server *s) {
	const struct tp_chord_state *st = &s->chord;
	char cbuf[64];
	tp_chord_format(st->mods, st->sym, cbuf, sizeof(cbuf));
	tam_str_t out = tam_str_new("OK\nchord\tmode=");
	out = tp_ipc_escape_append(out, tp_chord_mode_name(st->mode));
	out = tam_str_cat(out, "\tchord=");
	out = tp_ipc_escape_append(out, cbuf);
	out = tam_str_cat(out, "\tfilter=");
	out = tp_ipc_escape_append(out, st->filter);
	out = tam_str_cat_printf(out, "\tmatches=%zu\tselected=%zu\n",
							 st->filtered_len, st->selected);
	return tam_str_cat(out, "END\n");
}

static bool locker_running(struct tp_server *s) {
	return tp_native_locker_running(s);
}

static tam_str_t build_lock_state(struct tp_server *s) {
	size_t outputs = 0;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->output && m->output->enabled)
			outputs++;
	}
	size_t surfaces = tp_session_lock_mapped_surface_count(s);
	bool active = tp_native_lock_has_owner(s);
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(
		out,
		"lock\tlocked=%d\tactive=%d\tlocker_running=%d\tsurfaces=%zu\toutputs=%zu\n",
		s->locked ? 1 : 0, active ? 1 : 0,
		locker_running(s) ? 1 : 0,
		surfaces, outputs);
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_gamma(struct tp_server *s) {
	uint32_t temp = s->gamma_temp ? s->gamma_temp : TP_GAMMA_TEMP_IDENTITY;
	int enabled = (temp != TP_GAMMA_TEMP_IDENTITY) ? 1 : 0;
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(out, "gamma\ttemperature=%u\tenabled=%d\n", temp,
							 enabled);
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_freeze(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(out, "freeze\tactive=%d\n", s->frozen ? 1 : 0);
	return tam_str_cat(out, "END\n");
}

static tam_str_t build_visuals(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	struct tp_visuals_stats st;
	tp_visuals_get_stats(s, &st);
	out = tam_str_cat_printf(
		out,
		"visuals\tactive=%d\tgles2=%d\tcorner_radius=%d\tshadow=%d\t"
		"shadow_radius=%d\tblur=%d\tblur_radius=%d\tblur_passes=%d\t"
		"blur_panels=%d\tblur_ops=%llu\tanimations=%d\tanimations_active=%d\t"
		"animations_on_battery=%d\ton_battery=%d\tanimation_duration_ms=%d\t"
		"animation_curve=%s\tactive_animations=%u\tframes_visual=%llu\t"
		"frames_plain=%llu\n",
		st.active ? 1 : 0, st.gles2 ? 1 : 0, s->settings.corner_radius,
		s->settings.shadow_enabled ? 1 : 0, s->settings.shadow_radius,
		s->settings.blur_enabled ? 1 : 0, s->settings.blur_radius,
		s->settings.blur_passes, s->settings.blur_panels ? 1 : 0,
		(unsigned long long)st.blur_ops,
		s->settings.animations_enabled ? 1 : 0, st.animations_active ? 1 : 0,
		s->settings.animations_on_battery ? 1 : 0, st.on_battery ? 1 : 0,
		s->settings.animation_duration_ms,
		tp_visuals_curve_name(s->settings.animation_curve),
		(unsigned)st.active_animations, (unsigned long long)st.frames_visual,
		(unsigned long long)st.frames_plain);
	return tam_str_cat(out, "END\n");
}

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
			tam_str_t reply = build_desktop(s);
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
			reply = build_version(s);
		else if (strcmp(line, "monitors") == 0)
			reply = build_monitors(s);
		else if (strcmp(line, "windows") == 0) {
			tp_arrange_flush(s);
			reply = build_windows(s);
		} else if (strcmp(line, "focused") == 0) {
			tp_arrange_flush(s);
			reply = build_focused(s);
		} else if (strcmp(line, "tags") == 0)
			reply = build_tags(s);
		else if (strcmp(line, "cursor") == 0)
			reply = build_cursor(s);
		else if (strcmp(line, "binds") == 0)
			reply = build_binds(s);
		else if (strcmp(line, "actions") == 0)
			reply = build_actions(s);
		else if (strcmp(line, "keyboards") == 0)
			reply = build_keyboards(s);
		else if (strcmp(line, "devices") == 0)
			reply = build_devices(s);
		else if (strcmp(line, "chord") == 0)
			reply = build_chord(s);
		else if (strcmp(line, "lock_state") == 0)
			reply = build_lock_state(s);
		else if (strcmp(line, "gamma") == 0)
			reply = build_gamma(s);
		else if (strcmp(line, "freeze") == 0)
			reply = build_freeze(s);
		else
			reply = build_visuals(s);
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

	if (strcmp(line, "lock") == 0) {
		if (*args)
			return ipc_send_err(c, "lock takes no arguments");
		if (locker_running(s))
			return ipc_send_err(c, "locker already running");
		if (!s->settings.locker[0])
			return ipc_send_err(c, "no locker configured");
		const char *argv[] = {s->settings.locker, NULL};
		if (access(argv[0], X_OK) != 0 || !tp_session_lock_launch_argv(s, argv))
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
			 act.kind == TP_ACT_RAISE) &&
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
				char *nl;
				while (c->body_need == 0 && !c->close_after_write &&
					   (nl = memchr(c->rbuf, '\n', c->rlen)) != NULL) {
					size_t line_len = (size_t)(nl - c->rbuf);
					*nl = '\0';
					bool ok = handle_line(c, c->rbuf);
					size_t consumed = line_len + 1;
					c->rlen -= consumed;
					if (c->rlen > 0)
						memmove(c->rbuf, c->rbuf + consumed, c->rlen);
					if (!ok) {
						ipc_client_destroy(c);
						return;
					}
				}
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
