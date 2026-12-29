/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/launch_times.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_uni.h>
#include <time.h>
#include <unistd.h>

enum { ROWS_MAX = 512, FILE_MAX = 1024 * 1024 };

/* A field of the file: no tabs, newlines or other control characters. */
static void copy_field(char *out, size_t size, const char *in) {
	size_t n = 0;
	for (; in && *in && n + 1 < size; in++)
		out[n++] = (unsigned char)*in < 0x20 || *in == 0x7f ? ' ' : *in;
	out[n] = '\0';
}

bool tp_launch_times_path(char *out, size_t size) {
	const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	const char *backend = getenv("WLR_BACKENDS");
	int n = -1;
	/* A headless session is a test: it stays out of the user's own times. */
	if (backend && strcmp(backend, "headless") == 0 && !(state && *state == '/'))
		return false;
	if (state && *state == '/')
		n = snprintf(out, size, "%s/tamlinux/launch-times", state);
	else if (home && *home == '/')
		n = snprintf(out, size, "%s/.local/state/tamlinux/launch-times", home);
	return n > 0 && (size_t)n < size;
}

bool tp_program_find(const char *name, char app_id[TP_LAUNCH_APP_ID_MAX],
					 char label[TP_LAUNCH_LABEL_MAX]) {
	char path[PATH_MAX];
	if (!tp_launch_times_path(path, sizeof(path)))
		return false;
	snprintf(strrchr(path, '/'), sizeof("/programs"), "/programs");
	char *text = tam_fs_read(path, FILE_MAX, NULL), *save = NULL;
	bool found = false;
	for (char *line = text ? strtok_r(text, "\n", &save) : NULL; line && !found;
		 line = strtok_r(NULL, "\n", &save)) {
		char *id = strchr(line, '\t'), *title = id ? strchr(id + 1, '\t') : NULL;
		if (!title)
			continue;
		*id++ = *title++ = '\0';
		if (strcmp(line, name) || !tam_utf8_valid(title, strlen(title)))
			continue;
		copy_field(app_id, TP_LAUNCH_APP_ID_MAX, id);
		copy_field(label, TP_LAUNCH_LABEL_MAX, title);
		found = true;
	}
	free(text);
	return found;
}

const struct tp_launch_record *tp_launch_times_find(
		const struct tp_launch_times *t, const char *name) {
	if (!name || !*name)
		return NULL;
	for (size_t i = 0; i < t->n; i++)
		if (!strcmp(t->rows[i].name, name))
			return &t->rows[i];
	for (size_t i = 0; i < t->n; i++)
		if (!strcmp(t->rows[i].exe, name))
			return &t->rows[i];
	return NULL;
}

static bool remember(struct tp_launch_times *t, const char *name,
					 const char *exe, const char *app_id, const char *label,
					 uint32_t ms, int64_t when) {
	struct tp_launch_record *r = NULL;
	for (size_t i = 0; i < t->n && !r; i++)
		if (!strcmp(t->rows[i].name, name))
			r = &t->rows[i];
	if (!r) {
		if (t->n >= ROWS_MAX)
			return false;
		if (t->n == t->cap) {
			size_t cap = t->cap ? t->cap * 2 : 32;
			struct tp_launch_record *rows = realloc(t->rows, cap * sizeof(*rows));
			if (!rows)
				return false;
			t->rows = rows;
			t->cap = cap;
		}
		r = &t->rows[t->n++];
		*r = (struct tp_launch_record){0};
		copy_field(r->name, sizeof(r->name), name);
	}
	if (exe && *exe)
		copy_field(r->exe, sizeof(r->exe), exe);
	if (app_id && *app_id)
		copy_field(r->app_id, sizeof(r->app_id), app_id);
	if (label && *label)
		copy_field(r->label, sizeof(r->label), label);
	r->ms[r->next] = ms;
	r->when[r->next] = when;
	r->next = (r->next + 1) % TP_LAUNCH_KEEP;
	if (r->count < TP_LAUNCH_KEEP)
		r->count++;
	return true;
}

static int write_line(char *out, size_t size, const struct tp_launch_record *r,
					  unsigned slot) {
	return snprintf(out, size, "%" PRIu32 "\t%s\t%s\t%s\t%s\t%" PRId64 "\n",
		r->ms[slot], r->name, r->exe, r->app_id, r->label, r->when[slot]);
}

static void rewrite(const struct tp_launch_times *t) {
	size_t size = t->n * TP_LAUNCH_KEEP * 420 + 1, len = 0;
	char *text = malloc(size);
	if (!text)
		return;
	for (size_t i = 0; i < t->n; i++) {
		const struct tp_launch_record *r = &t->rows[i];
		for (unsigned k = 0; k < r->count; k++)
			len += (size_t)write_line(text + len, size - len, r,
				(r->next + TP_LAUNCH_KEEP - r->count + k) % TP_LAUNCH_KEEP);
	}
	if (tam_fs_write_atomic(t->path, text, len, TAM_FS_KEEP_MODE, 0600) < 0)
		tam_log_warn("launch times: cannot rewrite %s: %s", t->path, strerror(errno));
	free(text);
}

void tp_launch_times_load(struct tp_launch_times *t, const char *path) {
	*t = (struct tp_launch_times){0};
	if (!path || strlen(path) >= sizeof(t->path))
		return;
	snprintf(t->path, sizeof(t->path), "%s", path);
	size_t len = 0, lines = 0, kept = 0;
	char *text = tam_fs_read(path, FILE_MAX, &len);
	if (!text) {
		if (errno != ENOENT)
			tam_log_warn("launch times: cannot read %s: %s", path, strerror(errno));
		return;
	}
	char *save = NULL;
	for (char *line = strtok_r(text, "\n", &save); line;
		 line = strtok_r(NULL, "\n", &save)) {
		char *field[6];
		int n = 0;
		for (char *p = line; p && n < 6; n++) {
			field[n] = p;
			p = strchr(p, '\t');
			if (p)
				*p++ = '\0';
		}
		lines++;
		char *end;
		unsigned long ms = strtoul(field[0], &end, 10);
		if (n == 6 && *field[0] && !*end && ms <= UINT32_MAX && *field[1])
			remember(t, field[1], field[2], field[3], field[4], (uint32_t)ms,
				strtoll(field[5], NULL, 10));
	}
	free(text);
	for (size_t i = 0; i < t->n; i++)
		kept += t->rows[i].count;
	if (lines > 2 * kept + 100)
		rewrite(t);
}

void tp_launch_times_free(struct tp_launch_times *t) {
	free(t->rows);
	*t = (struct tp_launch_times){0};
}

void tp_launch_times_add(struct tp_launch_times *t, const char *name,
						 const char *exe, const char *app_id,
						 const char *label, uint32_t ms) {
	char clean[TP_LAUNCH_NAME_MAX];
	copy_field(clean, sizeof(clean), name);
	if (!clean[0] ||
		!remember(t, clean, exe, app_id, label, ms, (int64_t)time(NULL)) ||
		!t->path[0])
		return;
	const struct tp_launch_record *r = tp_launch_times_find(t, clean);
	char line[512], dir[PATH_MAX];
	int len = write_line(line, sizeof(line), r,
		(r->next + TP_LAUNCH_KEEP - 1) % TP_LAUNCH_KEEP);
	snprintf(dir, sizeof(dir), "%s", t->path);
	char *slash = strrchr(dir, '/');
	if (slash)
		*slash = '\0';
	/* Added, not rewritten and synced: the event loop must not wait for the
	 * disk, and a line lost in a crash does not matter. */
	int fd = tam_fs_mkdir_p(dir, 0700) ? open(t->path,
		O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600) : -1;
	if (fd < 0 || write(fd, line, (size_t)len) != len)
		tam_log_warn("launch times: cannot write %s: %s", t->path, strerror(errno));
	if (fd >= 0)
		close(fd);
}

uint32_t tp_launch_usual_ms(const struct tp_launch_record *r) {
	uint32_t v[TP_LAUNCH_KEEP];
	unsigned n = r ? r->count : 0;
	for (unsigned i = 0; i < n; i++) {
		unsigned at = i;
		for (; at && v[at - 1] > r->ms[i]; at--)
			v[at] = v[at - 1];
		v[at] = r->ms[i];
	}
	return !n ? 0 : n % 2 ? v[n / 2] :
		(uint32_t)(((uint64_t)v[n / 2 - 1] + v[n / 2]) / 2);
}
