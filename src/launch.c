/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/launch.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/launch_proc.h"
#include "tam-pane/monitor.h"
#include "tam-pane/panel_draw.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/workspace.h"
#include "tam-pane/platform/native.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <tam.h>
#include <tam_loop.h>
#include <tam_uni.h>
#include <unistd.h>

enum {
	TEXT_PT_TENTHS = 130,
	LAUNCH_LIMIT = 16,
	/* A program that never opens a window does not keep its frame. */
	FRAME_LIMIT_MS = 60 * 1000,
	/* An older process that connects or opens a window was not just
	 * launched, so its age says nothing about how long it takes. */
	CONNECT_AGE_MS = 30 * 1000,
	WINDOW_AGE_MS = 120 * 1000,
	ANCESTORS = 8,
};

static const char *const ID_VARIABLE = "TAM_LAUNCH_ID";

struct tp_launch {
	struct tp_list link;
	struct tp_server *server;
	struct tp_client *client; /* the frame, later the window; may be NULL */
	bool frame;				  /* client has shown nothing of the program's */
	bool timed;				  /* started when said, so its time counts */
	struct tp_launch_notice notice;
	char exe[TP_LAUNCH_NAME_MAX];
	uint64_t started;
	uint64_t origin; /* the window that had the keyboard at the launch */
	int pidfd, message_timer, limit_timer;
	bool message;
	struct tp_scene_node *text;
	int text_w, text_h; /* the drawn message, in logical pixels */
	double text_scale;
};

struct tp_launches {
	struct tp_list list;
	struct tp_launch_times times;
	struct tam_vte_font_cache fonts;
	bool font_warned;
};

static void launch_free(struct tp_launch *l);

/* ---- finding ---- */

static struct tp_launch *by_id(struct tp_server *s, const char *id) {
	struct tp_launch *l;
	if (s->launches && id && *id)
		tp_list_for_each(l, &s->launches->list, link)
			if (!strcmp(l->notice.id, id))
				return l;
	return NULL;
}

/* Still waiting for a window of the program's. */
static bool waiting(const struct tp_launch *l) {
	return !l->client || tp_launch_is_frame(l->client);
}

/* By the ID the process was started with, then by the process or one it
 * descends from, then by the name the window gives itself. */
static struct tp_launch *for_process(struct tp_server *s, pid_t pid,
									 const char *app_id) {
	struct tp_launch *l;
	bool any = false;
	if (!s->launches)
		return NULL;
	tp_list_for_each(l, &s->launches->list, link)
		any = any || waiting(l);
	if (!any)
		return NULL;
	char id[TP_LAUNCH_ID_MAX];
	if (tp_proc_env(pid, ID_VARIABLE, id, sizeof(id)) && (l = by_id(s, id)) &&
		waiting(l))
		return l;
	pid_t at = pid;
	for (int i = 0; at > 1 && i < ANCESTORS; i++, at = tp_proc_parent(at))
		tp_list_for_each(l, &s->launches->list, link)
			if (l->notice.pid == at && waiting(l))
				return l;
	if (app_id && *app_id)
		tp_list_for_each(l, &s->launches->list, link)
			if (waiting(l) && !strcasecmp(l->notice.app_id, app_id))
				return l;
	return NULL;
}

/* ---- the message ---- */

static const struct tp_launch_record *record_of(const struct tp_launch *l) {
	return tp_launch_times_find(&l->server->launches->times, l->notice.name);
}

static void message_text(const struct tp_launch *l, char *out, size_t size) {
	uint32_t usual = tp_launch_usual_ms(record_of(l));
	uint32_t seconds = (usual + 500) / 1000;
	if (!seconds)
		snprintf(out, size, "Opening %s", l->notice.label);
	else
		snprintf(out, size, "Opening %s, usually about %u second%s",
			l->notice.label, (unsigned)seconds, seconds == 1 ? "" : "s");
}

static void drop_text(struct tp_launch *l) {
	if (l->text)
		tp_scene_node_destroy(l->text);
	l->text = NULL;
}

static bool draw_text(struct tp_launch *l, double scale, int room) {
	struct tp_launches *all = l->server->launches;
	char err[256] = "", text[TP_LAUNCH_LABEL_MAX + 64];
	message_text(l, text, sizeof(text));
	struct tam_vte_font *font =
		tp_canvas_font(&all->fonts, TEXT_PT_TENTHS, scale, err, sizeof(err));
	if (!font && !all->font_warned) {
		all->font_warned = true;
		tam_log_warn("launch: %s; using the built-in font", err);
	}
	int columns = 0;
	for (size_t len = strlen(text), at = 0; at < len; columns++) {
		uint32_t cp;
		at += tam_utf8_decode(text + at, len - at, &cp);
	}
	/* 12 pixels at each side, as tp_canvas_text leaves. */
	int cell = font ? font->cell_w : 8, high = font ? font->cell_h : 16;
	double drawn = font ? scale : 1.0;
	int w = 25 + (int)(columns * cell / drawn), h = 9 + (int)(high / drawn);
	if (w > room)
		w = room;
	struct tp_canvas cv;
	struct tp_hw_buffer *buffer = w > 24 ?
		tp_canvas_create(&cv, w, h, scale, font) : NULL;
	if (buffer) {
		tp_canvas_text(&cv, 0, h, 0, text, 0xFFE6EDF3u);
		drop_text(l);
		l->text = tp_scene_buffer_create(l->client->tp_tree, buffer);
		tp_hw_buffer_drop(buffer);
	}
	tam_vte_font_cache_release(&all->fonts, font);
	if (!buffer || !l->text)
		return false;
	tp_scene_buffer_set_dest_size(l->text, w, h);
	tp_scene_node_set_input_enabled(l->text, false);
	l->text_w = w;
	l->text_h = h;
	l->text_scale = scale;
	return true;
}

void tp_launch_message(struct tp_client *c, bool show) {
	struct tp_launch *l = c->launch;
	if (!l || !l->message || !show) {
		if (l && l->text)
			tp_scene_node_set_enabled(l->text, false);
		return;
	}
	double scale = c->mon && c->mon->output && c->mon->output->scale > 0 ?
		c->mon->output->scale : 1.0;
	int room = c->content_geom.w;
	if ((!l->text || l->text_scale != scale || l->text_w > room) &&
		!draw_text(l, scale, room)) {
		drop_text(l);
		return;
	}
	int border = c->content_geom.x - c->geom.x;
	tp_scene_node_set_position(l->text,
		border + tp_canvas_snap((room - l->text_w) / 2, scale),
		border + tp_canvas_snap(c->content_geom.h > l->text_h ?
			(c->content_geom.h - l->text_h) / 2 : 0, scale), NULL, NULL);
	tp_scene_node_set_enabled(l->text, true);
}

static bool on_message(void *data) {
	struct tp_launch *l = data;
	l->message_timer = 0;
	l->message = true;
	if (l->client && !l->client->content_shown)
		tp_launch_message(l->client, tp_client_scene_is_enabled(l->client));
	return false;
}

/* The message shows at once when the program is usually slower than the
 * threshold, else when this launch has taken that long. */
static void plan_message(struct tp_launch *l) {
	struct tp_server *s = l->server;
	uint64_t limit = (uint64_t)s->settings.launch_message_after_ms;
	uint64_t waited = tam_loop_now_ms(NULL) - l->started;
	tam_loop_timer_cancel(s->event_loop, l->message_timer);
	l->message_timer = 0;
	l->message = !limit || waited >= limit ||
		tp_launch_usual_ms(record_of(l)) > limit;
	if (!l->message)
		l->message_timer =
			tam_loop_timer(s->event_loop, limit - waited, on_message, l);
}

/* ---- the process ---- */

static void unwatch(struct tp_launch *l) {
	if (l->pidfd < 0)
		return;
	tam_loop_unwatch(l->server->event_loop, l->pidfd);
	close(l->pidfd);
	l->pidfd = -1;
}

static bool watch_process(struct tp_launch *l, pid_t pid);

/* The process ended. A launcher may have left the program running, so look
 * for another process of the same launch before giving up. */
static void on_exit_fd(int fd, unsigned events, void *data) {
	(void)fd;
	(void)events;
	struct tp_launch *l = data;
	unwatch(l);
	if (!waiting(l) || (l->client && l->client->wire_window))
		return;
	pid_t next = tp_proc_find_env(ID_VARIABLE, l->notice.id);
	if (next && watch_process(l, next))
		return;
	tam_log_info("launch: %s ended without a window", l->notice.name);
	launch_free(l);
}

static bool watch_process(struct tp_launch *l, pid_t pid) {
	unwatch(l);
	l->notice.pid = pid;
	int fd = tp_proc_pidfd(pid);
	if (fd < 0)
		return false;
	if (tam_loop_watch(l->server->event_loop, fd, TAM_FD_READ, on_exit_fd, l) < 0) {
		close(fd);
		return false;
	}
	l->pidfd = fd;
	return true;
}

/* ---- launches ---- */

static void launch_free(struct tp_launch *l) {
	struct tp_client *c = l->client;
	bool frame = c && tp_launch_is_frame(c) && !c->wire_window;
	unwatch(l);
	tam_loop_timer_cancel(l->server->event_loop, l->message_timer);
	tam_loop_timer_cancel(l->server->event_loop, l->limit_timer);
	drop_text(l);
	tp_list_remove(&l->link);
	if (c)
		c->launch = NULL;
	free(l);
	if (frame)
		tp_client_destroy_native(c);
}

static bool on_limit(void *data) {
	struct tp_launch *l = data;
	l->limit_timer = 0;
	tam_log_info("launch: %s opened no window in %d s", l->notice.name,
		FRAME_LIMIT_MS / 1000);
	if (waiting(l) && !(l->client && l->client->wire_window))
		launch_free(l);
	return false;
}

static bool valid_id(const char *id) {
	size_t n = strlen(id);
	for (const char *p = id; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_')
			return false;
	return n >= 8 && n < TP_LAUNCH_ID_MAX;
}

static struct tp_launch *launch_create(struct tp_server *s,
									   const struct tp_launch_notice *n) {
	struct tp_launch *l = calloc(1, sizeof(*l));
	if (!l)
		return NULL;
	l->server = s;
	l->notice = *n;
	l->pidfd = -1;
	l->timed = true;
	uint64_t now = tam_loop_now_ms(NULL);
	l->started = now > n->age_ms ? now - n->age_ms : 0;
	l->origin = s->focused_client ? s->focused_client->id : 0;
	const struct tp_launch_record *known =
		tp_launch_times_find(&s->launches->times, n->name);
	char app_id[TP_LAUNCH_APP_ID_MAX] = "", label[TP_LAUNCH_LABEL_MAX] = "";
	if (!l->notice.label[0] || (!l->notice.app_id[0] && !known))
		tp_program_find(known ? known->name : n->name, app_id, label);
	/* The ID that its window had last time is surer than the desktop entry's. */
	if (!l->notice.app_id[0])
		snprintf(l->notice.app_id, sizeof(l->notice.app_id), "%s",
			known ? known->app_id : app_id);
	if (!l->notice.label[0])
		snprintf(l->notice.label, sizeof(l->notice.label), "%s", label[0] ? label :
			known && known->label[0] ? known->label : n->name);
	tp_list_insert(s->launches->list.prev, &l->link);
	return l;
}

const char *tp_launch_new(struct tp_server *s, const struct tp_launch_notice *n) {
	if (!s->launches || s->locked || s->stopping || !n->name[0])
		return NULL;
	struct tp_launch_notice made = *n;
	if (!made.id[0]) {
		unsigned char random[16];
		if (tam_random_bytes(random, sizeof(random)) != 0)
			return NULL;
		for (size_t i = 0; i < sizeof(random); i++)
			snprintf(made.id + 2 * i, 3, "%02x", random[i]);
	}
	if (!valid_id(made.id) || by_id(s, made.id))
		return NULL;
	size_t count = 0;
	struct tp_launch *l;
	tp_list_for_each(l, &s->launches->list, link)
		count++;
	if (count >= LAUNCH_LIMIT || !(l = launch_create(s, &made)))
		return NULL;
	/* A process that is already gone may still have left the program running. */
	if (made.pid > 0 && !watch_process(l, made.pid)) {
		pid_t next = tp_proc_find_env(ID_VARIABLE, made.id);
		if (!next || !watch_process(l, next)) {
			launch_free(l);
			return NULL;
		}
	}
	plan_message(l);
	l->limit_timer = tam_loop_timer(s->event_loop, FRAME_LIMIT_MS, on_limit, l);
	l->client = tp_client_create_native(s, NULL);
	if (l->client) {
		l->client->launch = l;
		l->frame = true;
		tp_client_map_frame(l->client);
		bool follow = made.follow == 1 ||
			(made.follow < 0 && s->settings.launch_follow_workspace);
		if (made.tag > 0 && follow)
			tp_desktop_reveal(l->client);
	}
	tam_log_info("launch: %s, frame #%llu", l->notice.name,
		l->client ? (unsigned long long)l->client->id : 0ull);
	return l->notice.id;
}

const char *tp_launch_join(struct tp_server *s, const struct tp_launch_notice *n) {
	struct tp_launch *l = by_id(s, n->id);
	if (l && waiting(l)) {
		if (n->pid > 0)
			watch_process(l, n->pid);
		return l->notice.id;
	}
	/* The ID of an earlier launch, inherited by a terminal's programs. */
	struct tp_launch_notice fresh = *n;
	fresh.id[0] = '\0';
	return tp_launch_new(s, &fresh);
}

bool tp_launch_end(struct tp_server *s, const char *id) {
	struct tp_launch *l = by_id(s, id);
	if (!l || !waiting(l) || (l->client && l->client->wire_window))
		return false;
	launch_free(l);
	return true;
}

/* Programs that run other people's programs: their own name says nothing. */
static bool is_runner(const char *exe) {
	static const char *const names[] = {"electron", "python", "java", "node",
		"lua", "luajit", "perl", "ruby", "sh", "bash", "dash", "zsh", "env",
		"gjs", "mono", "wine", NULL};
	/* A terminal may have drawn the window of any terminal program. */
	static const char *const terminals[] = {"tam-last", "foot", "kitty",
		"alacritty", "ghostty", "xterm", NULL};
	for (size_t i = 0; terminals[i]; i++)
		if (!strcmp(exe, terminals[i]))
			return true;
	size_t n = strcspn(exe, "0123456789-.");
	for (size_t i = 0; names[i]; i++)
		if (strlen(names[i]) == n && !strncmp(exe, names[i], n))
			return true;
	return false;
}

static bool has_window(struct tp_server *s, const struct tp_client *besides,
					   pid_t pid) {
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link)
		if (c != besides && tp_client_pid(c) == pid)
			return true;
	return false;
}

void tp_launch_connected(struct tp_server *s, pid_t pid) {
	struct tp_launch_notice n = {.pid = pid};
	if (!s->launches || !tp_proc_exe(pid, n.name, sizeof(n.name)) ||
		is_runner(n.name))
		return;
	const struct tp_launch_record *known =
		tp_launch_times_find(&s->launches->times, n.name);
	if (!known || !known->app_id[0])
		return;
	int64_t age = tp_proc_age_ms(pid);
	if (age < 0 || age > CONNECT_AGE_MS || has_window(s, NULL, pid) ||
		for_process(s, pid, known->app_id))
		return;
	struct tp_launch *l; /* one connection of several, the window is up */
	tp_list_for_each(l, &s->launches->list, link)
		if (l->notice.pid == pid)
			return;
	snprintf(n.name, sizeof(n.name), "%s", known->name);
	n.age_ms = (uint64_t)age;
	tp_launch_new(s, &n);
}

/* ---- windows ---- */

bool tp_launch_is_frame(const struct tp_client *c) {
	return c && c->launch && c->launch->frame;
}

struct tp_client *tp_launch_take_frame(struct tp_server *s, pid_t pid,
									   const char *app_id) {
	struct tp_launch *l = for_process(s, pid, app_id);
	return l && l->client && !l->client->wire_window ? l->client : NULL;
}

void tp_launch_follow(struct tp_server *s, struct tp_client *c, pid_t pid) {
	if (!s->launches || c->launch || pid <= 0)
		return;
	struct tp_launch *l = for_process(s, pid, tp_client_app_id(c));
	if (l && l->client)
		return;
	if (!l) {
		/* Nobody announced it. Its first window still tells its time. */
		struct tp_launch_notice n = {.pid = pid};
		int64_t age = tp_proc_age_ms(pid);
		if (age < 0 || age > WINDOW_AGE_MS || has_window(s, c, pid) ||
			!tp_proc_exe(pid, n.name, sizeof(n.name)))
			return;
		tp_list_for_each(l, &s->launches->list, link)
			if (l->notice.pid == pid)
				return;
		const char *app_id = tp_client_app_id(c);
		if (is_runner(n.name))
			snprintf(n.name, sizeof(n.name), "%s", app_id ? app_id : "");
		if (!n.name[0])
			return;
		n.age_ms = (uint64_t)age;
		if (!(l = launch_create(s, &n)))
			return;
	}
	l->client = c;
	l->frame = false;
	c->launch = l;
}

bool tp_launch_token(struct tp_server *s, const char *id, struct tp_client *c,
					 struct tp_client **frame, bool *focus) {
	struct tp_launch *l = by_id(s, id);
	*frame = NULL;
	*focus = false;
	if (!l)
		return false;
	if (l->client == c)
		return true;
	if (l->client && l->client->wire_window)
		return true; /* its window is already here */
	if (!c->mapped) {
		*frame = l->client;
		return true;
	}
	/* A copy that was already running took the launch over. */
	*focus = !l->client || tp_launch_may_focus(l->client);
	tam_log_info("launch: %s handed over to window #%llu", l->notice.name,
		(unsigned long long)c->id);
	launch_free(l);
	return true;
}

void tp_launch_window_lost(struct tp_client *c) {
	struct tp_launch *l = c->launch;
	/* Its process may have ended while the window was there. */
	if (l && l->pidfd < 0 && l->notice.pid > 0) {
		pid_t next = tp_proc_find_env(ID_VARIABLE, l->notice.id);
		if (!next || !watch_process(l, next))
			launch_free(l);
	}
}

void tp_launch_mapped(struct tp_client *c) {
	if (c->launch)
		c->launch->frame = false;
}

bool tp_launch_may_focus(const struct tp_client *c) {
	struct tp_server *s = c->server;
	const struct tp_client *now = s->focused_client;
	if (!c->launch || !now || now == c || now->id == c->launch->origin)
		return true;
	/* That window closed, and the keyboard fell to the next one. */
	return c->launch->origin && !tp_client_by_id(s, c->launch->origin);
}

const char *tp_launch_app_id(const struct tp_client *c) {
	return c->launch && c->launch->notice.app_id[0] ? c->launch->notice.app_id : NULL;
}

const char *tp_launch_title(const struct tp_client *c) {
	return c->launch ? c->launch->notice.label : NULL;
}

pid_t tp_launch_pid(const struct tp_client *c) {
	return c->launch ? c->launch->notice.pid : 0;
}

uint8_t tp_launch_tag(const struct tp_client *c) {
	return c->launch ? c->launch->notice.tag : 0;
}

void tp_launch_painted(struct tp_client *c) {
	struct tp_launch *l = c->launch;
	if (!l)
		return;
	uint64_t ms = tam_loop_now_ms(NULL) - l->started;
	pid_t pid = tp_client_pid(c);
	char exe[TP_LAUNCH_NAME_MAX] = "";
	if (tp_proc_exe(pid, exe, sizeof(exe)) && is_runner(exe))
		exe[0] = '\0';
	tam_log_info("launch: %s drew after %llu ms", l->notice.name,
		(unsigned long long)ms);
	if (l->timed && ms < UINT32_MAX)
		tp_launch_times_add(&l->server->launches->times, l->notice.name, exe,
			tp_client_app_id(c), l->notice.label, (uint32_t)ms);
	l->frame = false;
	launch_free(l);
}

void tp_launch_client_gone(struct tp_client *c) {
	struct tp_launch *l = c->launch;
	if (!l)
		return;
	l->client = NULL;
	c->launch = NULL;
	drop_text(l);
	launch_free(l);
}

void tp_launch_dismiss(struct tp_client *c) {
	struct tp_launch *l = c->launch;
	if (!l || c->wire_window)
		return;
	drop_text(l);
	l->client = NULL;
	l->frame = false;
	c->launch = NULL;
	tp_client_destroy_native(c);
}

/* ---- the request ---- */

bool tp_launch_parse(const char *args, char verb[8], struct tp_launch_notice *n,
					 char *err, size_t err_size) {
	*n = (struct tp_launch_notice){ .follow = -1 };
	size_t len = strcspn(args, " \t");
	snprintf(verb, 8, "%.*s", len < 8 ? (int)len : 0, args);
	if (strcmp(verb, "new") && strcmp(verb, "join") && strcmp(verb, "end")) {
		snprintf(err, err_size, "launch expects new, join or end");
		return false;
	}
	const char *p = args + len;
	for (;;) {
		p += strspn(p, " \t");
		if (!*p)
			break;
		size_t key = strcspn(p, "= \t");
		if (p[key] != '=') {
			snprintf(err, err_size, "launch expects KEY=VALUE");
			return false;
		}
		const char *value = p + key + 1;
		bool label = key == 5 && !strncmp(p, "label", key);
		size_t size = label ? strlen(value) : strcspn(value, " \t");
		char *out = NULL;
		size_t room = 0;
		if (label) {
			out = n->label;
			room = sizeof(n->label);
			while (size >= room || (size && (value[size] & 0xc0) == 0x80))
				size--; /* a long one is cut, between characters */
		} else if (key == 2 && !strncmp(p, "id", key)) {
			out = n->id;
			room = sizeof(n->id);
		} else if (key == 4 && !strncmp(p, "name", key)) {
			out = n->name;
			room = sizeof(n->name);
		} else if (key == 6 && !strncmp(p, "app_id", key)) {
			out = n->app_id;
			room = sizeof(n->app_id);
		} else if (key == 3 && !strncmp(p, "pid", key)) {
			int64_t pid;
			if (tam_parse_i64(value, size, 10, 0, &pid) != 0 || pid < 0 ||
				pid > INT32_MAX) {
				snprintf(err, err_size, "launch: bad pid");
				return false;
			}
			n->pid = (pid_t)pid;
		} else if (key == 3 && !strncmp(p, "tag", key)) {
			int64_t tag;
			if (tam_parse_i64(value, size, 10, 0, &tag) != 0 || tag < 1 ||
				tag > (int64_t)TP_TAG_COUNT) {
				snprintf(err, err_size, "launch: bad tag");
				return false;
			}
			n->tag = (uint8_t)tag;
		} else if (key == 6 && !strncmp(p, "follow", key)) {
			int64_t follow;
			if (tam_parse_i64(value, size, 10, 0, &follow) != 0 ||
				(follow != 0 && follow != 1)) {
				snprintf(err, err_size, "launch: bad follow");
				return false;
			}
			n->follow = (int8_t)follow;
		} else {
			snprintf(err, err_size, "launch: unknown key");
			return false;
		}
		if (out) {
			if (size >= room || (label && !tam_utf8_valid(value, size))) {
				snprintf(err, err_size, "launch: value too long or not UTF-8");
				return false;
			}
			memcpy(out, value, size);
			out[size] = '\0';
		}
		if (label)
			break;
		p = value + size;
	}
	if (n->id[0] && !valid_id(n->id))
		snprintf(err, err_size, "launch: bad id");
	else if (!strcmp(verb, "end") ? !n->id[0] : !n->name[0])
		snprintf(err, err_size, "launch %s needs %s", verb,
			!strcmp(verb, "end") ? "id" : "name");
	else
		return true;
	return false;
}

/* ---- set-up ---- */

void tp_launches_init(struct tp_server *s) {
	struct tp_launches *all = calloc(1, sizeof(*all));
	if (!all)
		return;
	char path[PATH_MAX];
	tp_list_init(&all->list);
	tp_launch_times_load(&all->times,
		tp_launch_times_path(path, sizeof(path)) ? path : NULL);
	tam_vte_font_cache_init(&all->fonts);
	s->launches = all;
}

void tp_launches_reload(struct tp_server *s) {
	struct tp_launch *l;
	if (!s->launches)
		return;
	tp_list_for_each(l, &s->launches->list, link) {
		if (!l->client || !waiting(l))
			continue;
		plan_message(l);
		tp_launch_message(l->client, tp_client_scene_is_enabled(l->client));
	}
}

void tp_launches_finish(struct tp_server *s) {
	struct tp_launches *all = s->launches;
	if (!all)
		return;
	while (!tp_list_empty(&all->list)) {
		struct tp_launch *l = tp_container_of(all->list.next, l, link);
		launch_free(l);
	}
	tp_launch_times_free(&all->times);
	tam_vte_font_cache_free(&all->fonts);
	free(all);
	s->launches = NULL;
}
