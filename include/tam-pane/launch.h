/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * A program that is starting (arch/launch.md). Whoever starts one says so
 * with the IPC request `launch`, and its frame opens at once: a tp_client
 * with no window of the program's behind it yet. The program's first window
 * takes that client over, so its place, tags and size are already right.
 */
#ifndef TAM_PANE_LAUNCH_H
#define TAM_PANE_LAUNCH_H

#include "tam-pane/launch_times.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

struct tp_server;
struct tp_client;
struct tp_launch;
struct tp_launches;

enum { TP_LAUNCH_ID_MAX = 65 };

struct tp_launch_notice {
	char id[TP_LAUNCH_ID_MAX]; /* empty: make one up */
	char name[TP_LAUNCH_NAME_MAX];
	char app_id[TP_LAUNCH_APP_ID_MAX], label[TP_LAUNCH_LABEL_MAX];
	pid_t pid; /* 0: not known yet */
	uint64_t age_ms; /* how long ago it was started */
	uint8_t tag; /* 0: focused workspace tag; 1..9: explicit tag */
	int8_t follow; /* -1: use launch_follow_workspace, 0: stay, 1: switch */
};

void tp_launches_init(struct tp_server *s);
void tp_launches_finish(struct tp_server *s);
/* The threshold or the font's scale may have changed. */
void tp_launches_reload(struct tp_server *s);

/* Parse the arguments of `launch`: "new|join|end KEY=VALUE...", where label
 * comes last and takes the rest of the line. */
bool tp_launch_parse(const char *args, char verb[8], struct tp_launch_notice *n,
	char *err, size_t err_size);
/* Open a frame for a program that is starting. The launch's ID, or NULL. */
const char *tp_launch_new(struct tp_server *s, const struct tp_launch_notice *n);
/* The same, unless the ID is that of a launch still waiting for its window:
 * then only its process becomes known. */
const char *tp_launch_join(struct tp_server *s, const struct tp_launch_notice *n);
/* It could not be started. */
bool tp_launch_end(struct tp_server *s, const char *id);

/* A program connected. If it is known to open windows and nobody announced
 * it, its frame opens now. */
void tp_launch_connected(struct tp_server *s, pid_t pid);
/* The frame that a program's new window takes over, or NULL. Otherwise
 * tp_launch_follow ties the launch, if any, to the window's own client. */
struct tp_client *tp_launch_take_frame(struct tp_server *s, pid_t pid,
	const char *app_id);
void tp_launch_follow(struct tp_server *s, struct tp_client *c, pid_t pid);
/* A window was activated with a launch's ID. Gives the frame for an unmapped
 * window to take over; for a mapped one the launch is over. */
bool tp_launch_token(struct tp_server *s, const char *id, struct tp_client *c,
	struct tp_client **frame, bool *focus);

/* c->launch is set for the calls below. */
bool tp_launch_is_frame(const struct tp_client *c);
/* The window went away before it showed anything; the frame waits on. */
void tp_launch_window_lost(struct tp_client *c);
/* The program's window has mapped in the frame. */
void tp_launch_mapped(struct tp_client *c);
/* Whether the window that just mapped may take the keyboard: not when the
 * user turned to something else meanwhile. */
bool tp_launch_may_focus(const struct tp_client *c);
const char *tp_launch_app_id(const struct tp_client *c);
const char *tp_launch_title(const struct tp_client *c);
pid_t tp_launch_pid(const struct tp_client *c);
uint8_t tp_launch_tag(const struct tp_client *c);
/* Show, move or hide the message with the empty frame. */
void tp_launch_message(struct tp_client *c, bool show);
/* The program has drawn: record its time and forget the launch. */
void tp_launch_painted(struct tp_client *c);
/* The client is going away. */
void tp_launch_client_gone(struct tp_client *c);
/* The user closed the frame. The program goes on, and its window opens
 * normally. */
void tp_launch_dismiss(struct tp_client *c);

#endif
