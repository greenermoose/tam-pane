/* SPDX-License-Identifier: GPL-3.0-or-later */
/* What /proc says about a program that is starting. Each call reads one or
 * two small files of the kernel's; only tp_proc_find_env walks them all. */
#ifndef TAM_PANE_LAUNCH_PROC_H
#define TAM_PANE_LAUNCH_PROC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* The value a process was started with for an environment variable. */
bool tp_proc_env(pid_t pid, const char *name, char *out, size_t size);
/* 0 when there is none, or it cannot be read. */
pid_t tp_proc_parent(pid_t pid);
/* Milliseconds since the process started, or -1. */
int64_t tp_proc_age_ms(pid_t pid);
/* The file name of the program a process runs. */
bool tp_proc_exe(pid_t pid, char *out, size_t size);
/* One of our processes, not itself ending, that was started with name=value;
 * 0 when there is none. */
pid_t tp_proc_find_env(const char *name, const char *value);
/* Readable when the process ends. -1 with errno when it already has. */
int tp_proc_pidfd(pid_t pid);

#endif
