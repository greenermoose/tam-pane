/* SPDX-License-Identifier: GPL-3.0-or-later */
/* How long programs take on this computer from launch to first paint, kept
 * in ~/.local/state/tamlinux/launch-times. One line per launch, tab-separated:
 *
 *   MS  NAME  EXE  APP_ID  LABEL  UNIX_TIME
 *
 * NAME is what was launched ("google-chrome-stable"), EXE the program that
 * drew the window ("chrome"). tam-launch-times and tam-clam read it too. */
#ifndef TAM_PANE_LAUNCH_TIMES_H
#define TAM_PANE_LAUNCH_TIMES_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	TP_LAUNCH_NAME_MAX = 64,
	TP_LAUNCH_APP_ID_MAX = 128,
	TP_LAUNCH_LABEL_MAX = 96,
	TP_LAUNCH_KEEP = 10, /* the last so many times of each program */
};

struct tp_launch_record {
	char name[TP_LAUNCH_NAME_MAX], exe[TP_LAUNCH_NAME_MAX];
	char app_id[TP_LAUNCH_APP_ID_MAX], label[TP_LAUNCH_LABEL_MAX];
	uint32_t ms[TP_LAUNCH_KEEP];
	int64_t when[TP_LAUNCH_KEEP];
	unsigned count, next;
};

struct tp_launch_times {
	struct tp_launch_record *rows;
	size_t n, cap;
	char path[PATH_MAX]; /* empty: remember until the session ends */
};

/* Reads the file, and rewrites it when most of it is old. */
void tp_launch_times_load(struct tp_launch_times *t, const char *path);
void tp_launch_times_free(struct tp_launch_times *t);
/* $XDG_STATE_HOME or ~/.local/state, then tamlinux/launch-times. */
bool tp_launch_times_path(char *out, size_t size);
/* The name and application ID that the program's desktop entry gives. The dock
 * lists them in the file "programs" beside launch-times, one a line: NAME,
 * APP_ID and LABEL, separated by tabs. False when it is not listed. */
bool tp_program_find(const char *name, char app_id[TP_LAUNCH_APP_ID_MAX],
	char label[TP_LAUNCH_LABEL_MAX]);
/* By the name launched first, then by the program that drew the window. */
const struct tp_launch_record *tp_launch_times_find(
	const struct tp_launch_times *t, const char *name);
/* Remembers one launch and adds its line to the file. */
void tp_launch_times_add(struct tp_launch_times *t, const char *name,
	const char *exe, const char *app_id, const char *label, uint32_t ms);
/* The median, or 0 when nothing is known. */
uint32_t tp_launch_usual_ms(const struct tp_launch_record *r);

#endif
