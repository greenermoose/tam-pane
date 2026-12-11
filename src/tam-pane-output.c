/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/wire/wlr-output-management-unstable-v1.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { HEAD_LIMIT = 32, MODE_LIMIT = 128 };

struct mode {
	uint32_t id;
	int32_t w, h, refresh;
	bool finished;
};

struct head {
	uint32_t id;
	char name[128];
	struct mode modes[MODE_LIMIT];
	size_t count;
	bool finished;
};

struct app {
	struct tam_wire *wire;
	struct head heads[HEAD_LIMIT];
	size_t count;
	uint32_t manager, serial, version, callback, config;
	bool done, discovered, overflow;
	int result;
};

struct request {
	char name[128];
	int32_t enabled, w, h, refresh, x, y, transform;
	double scale;
};

static bool parse_int(const char **cursor, int32_t *out, char delimiter) {
	char *end;
	errno = 0;
	long n = strtol(*cursor, &end, 10);
	if (end == *cursor || errno || n < INT32_MIN || n > INT32_MAX ||
		*end != delimiter)
		return false;
	*out = (int32_t)n;
	*cursor = delimiter ? end + 1 : end;
	return true;
}

static bool parse_request(const char *s, struct request *r) {
	size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-");
	if (!n || n >= sizeof(r->name) || s[n] != ',')
		return false;
	memcpy(r->name, s, n);
	s += n + 1;
	if (!parse_int(&s, &r->enabled, ',') || !parse_int(&s, &r->w, ',') ||
		!parse_int(&s, &r->h, ',') || !parse_int(&s, &r->refresh, ',') ||
		!parse_int(&s, &r->x, ',') || !parse_int(&s, &r->y, ','))
		return false;
	char *end;
	r->scale = strtod(s, &end);
	if (end == s || *end != ',')
		return false;
	s = end + 1;
	return parse_int(&s, &r->transform, '\0') &&
		(r->enabled == 0 || r->enabled == 1) && isfinite(r->scale) &&
		r->scale >= 0.5 && r->scale <= 4 && r->transform >= 0 && r->transform <= 7 &&
		r->x >= -32768 && r->x <= 32768 && r->y >= -32768 && r->y <= 32768 &&
		(!r->enabled || (r->w >= 320 && r->w <= 16384 && r->h >= 200 &&
			r->h <= 16384 && r->refresh >= 20000 && r->refresh <= 1000000));
}

static bool send(struct app *a, uint32_t id, uint16_t op,
	const union tam_wire_arg *args, size_t count) {
	return id && tam_wire_send(a->wire, id, op, args, count, NULL) == 0;
}

static uint32_t object(struct app *a, const struct tam_wire_interface *iface,
	uint32_t version) {
	return tam_wire_object_new(a->wire, iface, version, NULL, NULL);
}

static bool event(struct app *a, const struct tam_wire_closure *e) {
	const struct tam_wire_interface *iface = e->object->iface;
	const union tam_wire_arg *args = e->args;
	if (iface == &tam_wire_registry_interface && e->opcode == 0 &&
		!strcmp(args[1].s, tam_wire_zwlr_output_manager_v1_interface.name) && !a->manager) {
		a->version = args[2].u < 4 ? args[2].u : 4;
		a->manager = object(a, &tam_wire_zwlr_output_manager_v1_interface, a->version);
		union tam_wire_arg bind[] = {
			{.u = args[0].u}, {.s = args[1].s}, {.u = a->version}, {.n = a->manager},
		};
		return a->manager && send(a, e->object_id, 0, bind, 4);
	}
	if (iface == &tam_wire_zwlr_output_manager_v1_interface) {
		switch (e->opcode) {
		case 0:
			if (a->count == HEAD_LIMIT) {
				a->overflow = true;
				break;
			}
			struct head *h = &a->heads[a->count++];
			h->id = args[0].n;
			return tam_wire_object_set_data(a->wire, h->id, h) == 0;
		case 1:
			a->done = true;
			a->serial = args[0].u;
			break;
		case 2:
			return false;
		}
	}
	if (iface == &tam_wire_zwlr_output_head_v1_interface && e->object->data) {
		struct head *h = e->object->data;
		switch (e->opcode) {
		case 0:
			if (strlen(args[0].s) >= sizeof(h->name))
				return false;
			strcpy(h->name, args[0].s);
			break;
		case 3:
			if (h->count < MODE_LIMIT) {
				struct mode *m = &h->modes[h->count++];
				m->id = args[0].n;
				return tam_wire_object_set_data(a->wire, m->id, m) == 0;
			}
			break;
		case 9:
			h->finished = true;
			break;
		}
	}
	if (iface == &tam_wire_zwlr_output_mode_v1_interface && e->object->data) {
		struct mode *m = e->object->data;
		switch (e->opcode) {
		case 0: m->w = args[0].i; m->h = args[1].i; break;
		case 1: m->refresh = args[0].i; break;
		case 3: m->finished = true; break;
		}
	}
	if (iface == &tam_wire_display_interface && e->opcode == 0)
		return false;
	if (e->object_id == a->callback) {
		tam_wire_object_remove(a->wire, a->callback);
		a->discovered = true;
	}
	if (e->object_id == a->config)
		a->result = e->opcode == 0 ? 1 : -1;
	return true;
}

static int64_t now_ms(void) {
	struct timespec time;
	if (clock_gettime(CLOCK_MONOTONIC, &time) < 0)
		return -1;
	return (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

static bool pump(struct app *a, int64_t deadline, bool applying) {
	while (applying ? !a->result : !a->done) {
		if (!applying && a->discovered && !a->manager)
			return false;
		int pending = tam_wire_flush(a->wire, NULL);
		int64_t now = now_ms();
		if (pending < 0 || now < 0 || now >= deadline)
			return false;
		struct pollfd p = {.fd = tam_wire_fd(a->wire),
			.events = POLLIN | (pending ? POLLOUT : 0)};
		int ready = poll(&p, 1, (int)(deadline - now));
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready <= 0)
			return false;
		if (!(p.revents & POLLIN)) {
			if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
				return false;
			continue;
		}
		long bytes = tam_wire_read(a->wire, NULL);
		if (bytes == -2)
			continue;
		if (bytes <= 0)
			return false;
		for (;;) {
			struct tam_wire_closure message;
			int rc = tam_wire_next(a->wire, &message, NULL);
			if (rc < 0)
				return false;
			if (!rc)
				break;
			bool ok = event(a, &message);
			tam_wire_closure_release(&message);
			if (!ok)
				return false;
		}
	}
	return true;
}

static bool submit_head(struct app *a, const struct head *h,
	const struct request *r, uint32_t *child) {
	if (!r->enabled)
		return send(a, a->config, 1, &(union tam_wire_arg){.o = h->id}, 1);
	*child = object(a, &tam_wire_zwlr_output_configuration_head_v1_interface, a->version);
	union tam_wire_arg enable[] = {{.n = *child}, {.o = h->id}};
	if (!*child || !send(a, a->config, 0, enable, 2))
		return false;
	uint32_t mode = 0;
	for (size_t i = 0; i < h->count; ++i) {
		const struct mode *m = &h->modes[i];
		if (!m->finished && m->w == r->w && m->h == r->h &&
			llabs((int64_t)m->refresh - r->refresh) <= 10) {
			mode = m->id;
			break;
		}
	}
	union tam_wire_arg custom[] = {{.i = r->w}, {.i = r->h}, {.i = r->refresh}};
	bool set_mode = mode ? send(a, *child, 0, &(union tam_wire_arg){.o = mode}, 1) :
		send(a, *child, 1, custom, 3);
	union tam_wire_arg pos[] = {{.i = r->x}, {.i = r->y}};
	return set_mode && send(a, *child, 2, pos, 2) &&
		send(a, *child, 4, &(union tam_wire_arg){.f = (int32_t)nearbyint(r->scale * 256)}, 1) &&
		send(a, *child, 3, &(union tam_wire_arg){.i = r->transform}, 1);
}

static bool apply(struct app *a, const struct request *requests, size_t count,
	int64_t deadline) {
	a->config = object(a, &tam_wire_zwlr_output_configuration_v1_interface, a->version);
	union tam_wire_arg config[] = {{.n = a->config}, {.u = a->serial}};
	if (!a->config || !send(a, a->manager, 0, config, 2))
		return false;
	uint32_t children[HEAD_LIMIT] = {0};
	bool matched[HEAD_LIMIT] = {0};
	for (size_t i = 0; i < a->count; ++i) {
		const struct head *h = &a->heads[i];
		if (h->finished)
			continue;
		size_t j = 0;
		while (j < count && strcmp(requests[j].name, h->name))
			++j;
		if (j == count || matched[j] || !submit_head(a, h, &requests[j], &children[i]))
			return false;
		matched[j] = true;
	}
	if (!send(a, a->config, 2, NULL, 0))
		return false;
	for (size_t i = 0; i < a->count; ++i)
		if (children[i])
			tam_wire_object_remove(a->wire, children[i]);
	return pump(a, deadline, true) && a->result == 1;
}

int main(int argc, char **argv) {
	if (argc < 2 || argc > HEAD_LIMIT + 1) {
		fprintf(stderr, "usage: %s name,enabled,width,height,refresh_mHz,x,y,scale,transform ...\n",
			argv[0]);
		return 2;
	}
	struct request requests[HEAD_LIMIT] = {0};
	size_t count = (size_t)(argc - 1);
	bool enabled = false;
	for (size_t i = 0; i < count; ++i) {
		if (!parse_request(argv[i + 1], &requests[i])) {
			fputs("invalid output request\n", stderr);
			return 2;
		}
		for (size_t j = 0; j < i; ++j) {
			if (!strcmp(requests[i].name, requests[j].name)) {
				fputs("duplicate output\n", stderr);
				return 2;
			}
		}
		enabled |= requests[i].enabled;
	}
	if (!enabled) {
		fputs("all outputs disabled\n", stderr);
		return 2;
	}

	int64_t now = now_ms();
	if (now < 0)
		return 1;
	int64_t deadline = now + 5000;
	/* tam_wire_connect can block while connecting to a full Unix backlog. */
	alarm(5);
	int fd = tam_wire_connect(NULL);
	alarm(0);
	if (fd < 0) {
		fputs("cannot connect to Wayland\n", stderr);
		return 1;
	}
	struct app app = {.wire = tam_wire_create(fd, TAM_WIRE_CLIENT, NULL)};
	if (!app.wire) {
		close(fd);
		return 1;
	}
	uint32_t registry = object(&app, &tam_wire_registry_interface, 1);
	app.callback = object(&app, &tam_wire_callback_interface, 1);
	bool listed = registry && app.callback &&
		send(&app, 1, 1, &(union tam_wire_arg){.n = registry}, 1) &&
		send(&app, 1, 0, &(union tam_wire_arg){.n = app.callback}, 1) &&
		pump(&app, deadline, false);
	const char *error = NULL;
	size_t live = 0;
	for (size_t i = 0; i < app.count; ++i)
		live += !app.heads[i].finished;
	if (!listed || app.overflow || live != count)
		error = "output list unavailable or changed";
	else if (!apply(&app, requests, count, deadline))
		error = "output configuration rejected or stale";
	else if (send(&app, app.config, 4, NULL, 0))
		tam_wire_flush(app.wire, NULL);
	tam_wire_destroy(app.wire);
	if (error)
		fprintf(stderr, "%s\n", error);
	return error != NULL;
}
