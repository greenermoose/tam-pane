/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/launch_proc.h"
#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>

enum { ENVIRON_MAX = 256 * 1024 };

static char *read_proc(pid_t pid, const char *file, size_t max, size_t *len) {
	char path[64];
	snprintf(path, sizeof(path), "/proc/%ld/%s", (long)pid, file);
	return tam_fs_read(path, max, len);
}

bool tp_proc_env(pid_t pid, const char *name, char *out, size_t size) {
	size_t len = 0, want = strlen(name);
	char *env = pid > 0 ? read_proc(pid, "environ", ENVIRON_MAX, &len) : NULL;
	bool found = false;
	for (size_t at = 0; env && at < len && !found; at += strlen(env + at) + 1) {
		const char *entry = env + at;
		if (strncmp(entry, name, want) != 0 || entry[want] != '=')
			continue;
		found = strlen(entry + want + 1) < size;
		if (found)
			snprintf(out, size, "%s", entry + want + 1);
	}
	free(env);
	return found;
}

/* The fields of /proc/PID/stat after the name, which may hold anything. */
static bool read_stat(pid_t pid, char *state, long *parent,
					  unsigned long long *start) {
	size_t len = 0;
	char *text = pid > 0 ? read_proc(pid, "stat", 4096, &len) : NULL;
	const char *rest = text ? strrchr(text, ')') : NULL;
	bool ok = rest && sscanf(rest + 1,
		" %c %ld %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d"
		" %*d %*d %llu", state, parent, start) == 3;
	free(text);
	return ok;
}

pid_t tp_proc_parent(pid_t pid) {
	char state;
	long parent = 0;
	unsigned long long start;
	return read_stat(pid, &state, &parent, &start) ? (pid_t)parent : 0;
}

int64_t tp_proc_age_ms(pid_t pid) {
	char state;
	long parent, ticks = sysconf(_SC_CLK_TCK);
	unsigned long long start;
	struct timespec now;
	if (ticks <= 0 || !read_stat(pid, &state, &parent, &start) ||
		clock_gettime(CLOCK_BOOTTIME, &now) < 0)
		return -1;
	int64_t age = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 -
		(int64_t)(start * 1000 / (unsigned long long)ticks);
	return age < 0 ? 0 : age;
}

bool tp_proc_exe(pid_t pid, char *out, size_t size) {
	char link[64], path[PATH_MAX];
	snprintf(link, sizeof(link), "/proc/%ld/exe", (long)pid);
	ssize_t n = pid > 0 ? readlink(link, path, sizeof(path) - 1) : -1;
	if (n <= 0)
		return false;
	path[n] = '\0';
	char *gone = strstr(path, " (deleted)"); /* replaced by an update */
	if (gone)
		*gone = '\0';
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	if (!*base || strlen(base) >= size)
		return false;
	snprintf(out, size, "%s", base);
	return true;
}

pid_t tp_proc_find_env(const char *name, const char *value) {
	DIR *dir = opendir("/proc");
	pid_t found = 0;
	struct dirent *entry;
	while (dir && !found && (entry = readdir(dir))) {
		if (!isdigit((unsigned char)entry->d_name[0]))
			continue;
		struct stat st;
		if (fstatat(dirfd(dir), entry->d_name, &st, 0) < 0 || st.st_uid != getuid())
			continue;
		pid_t pid = (pid_t)strtol(entry->d_name, NULL, 10);
		char have[128], state;
		long parent;
		unsigned long long start;
		if (tp_proc_env(pid, name, have, sizeof(have)) && !strcmp(have, value) &&
			read_stat(pid, &state, &parent, &start) && state != 'Z' && state != 'X')
			found = pid;
	}
	if (dir)
		closedir(dir);
	return found;
}

int tp_proc_pidfd(pid_t pid) {
	return (int)syscall(SYS_pidfd_open, pid, 0);
}
