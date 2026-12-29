/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_SPAWN_H
#define TAM_PANE_SPAWN_H
#include <stdbool.h>

/* Start `cmd` with /bin/sh -c in its own session, detached. Never waits on
 * the program, so the event loop never blocks on a child. */
void tp_spawn(const char *cmd);

/* Where a configured command is now: an absolute path as it is, a plain name
 * through tam_command, so a copy in ~/.local/bin comes before the packaged
 * one. Ask each time it runs. NULL when there is none; the caller frees it. */
char *tp_command_path(const char *command);

/* Start argv[0] (found on PATH) with the NULL-terminated argv, detached as
 * tp_spawn does, with no shell: arguments reach the program unchanged. */
void tp_spawn_argv(const char *const argv[]);

/* Same as tp_spawn / tp_spawn_argv, but pass `wayland_fd` (if >= 0) to the
 * spawned child via WAYLAND_SOCKET (clearing FD_CLOEXEC in the child and
 * closing `wayland_fd` in the parent). */
void tp_spawn_with_fd(const char *cmd, int wayland_fd);
bool tp_spawn_with_fd_argv(const char *const argv[], int wayland_fd);

#endif
