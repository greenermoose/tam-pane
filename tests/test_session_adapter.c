/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hardware-free unit tests for src/backend/session.c (tp_session adapter). */
#include "tam-pane/session.h"
#include <assert.h>
#include <dbus/dbus.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <tam_session.h>
#include <unistd.h>

struct fake_session_ctx {
	int next_fd;
	int open_count;
	int close_count;
	int last_closed_fd;
	char last_path[64];
	int gpu_fd;
	int gpu_result;
	unsigned int last_vt;
	int vt_calls;
	int destroy_calls;
};

static int fake_open(void *ctx, const char *path) {
	struct fake_session_ctx *f = ctx;
	f->open_count++;
	snprintf(f->last_path, sizeof(f->last_path), "%s", path ? path : "");
	return f->next_fd++;
}

static void fake_close(void *ctx, int fd) {
	struct fake_session_ctx *f = ctx;
	f->close_count++;
	f->last_closed_fd = fd;
}

static int fake_find_gpu(void *ctx, int *out_fd) {
	struct fake_session_ctx *f = ctx;
	if (f->gpu_result > 0)
		*out_fd = f->gpu_fd;
	return f->gpu_result;
}

static bool fake_change_vt(void *ctx, unsigned int vt) {
	struct fake_session_ctx *f = ctx;
	f->vt_calls++;
	f->last_vt = vt;
	return true;
}

static void fake_destroy(void *ctx) {
	struct fake_session_ctx *f = ctx;
	f->destroy_calls++;
}

struct listener_state {
	struct tp_listener active;
	struct tp_listener destroy;
	struct tp_session *sess;
	int active_events;
	bool last_active;
	int destroy_events;
};

static void on_active(struct tp_listener *l, void *data) {
	(void)data;
	struct listener_state *st = tp_container_of(l, st, active);
	st->active_events++;
	st->last_active = st->sess->active;
}

static void on_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct listener_state *st = tp_container_of(l, st, destroy);
	st->destroy_events++;
	tp_list_remove(&st->active.link);
	tp_list_remove(&st->destroy.link);
	st->active.notify = NULL;
	st->destroy.notify = NULL;
}

static void test_env_validation(void) {
	bool use_tam = false;
	unsetenv("TAM_PANE_SESSION");
	assert(tp_session_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_SESSION", "tam", 1);
	use_tam = false;
	assert(tp_session_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_SESSION", "wlr", 1);
	assert(!tp_session_env_valid(&use_tam));

	setenv("TAM_PANE_SESSION", "bogus", 1);
	assert(!tp_session_env_valid(&use_tam));

	unsetenv("TAM_PANE_SESSION");
}

static void test_ops_adapter(void) {
	struct fake_session_ctx f = {
		.next_fd = 40,
		.gpu_fd = 33,
		.gpu_result = 1,
	};
	struct tp_session_ops ops = {
		.open_file = fake_open,
		.close_file = fake_close,
		.find_gpu = fake_find_gpu,
		.change_vt = fake_change_vt,
		.destroy = fake_destroy,
	};

	struct tp_session *s = tp_session_create_with_ops(NULL, true, &ops, &f);
	assert(s != NULL);
	assert(tp_session_is_active(s));
	assert(!tp_session_is_tam(s));

	struct listener_state st = { .sess = s };
	st.active.notify = on_active;
	st.destroy.notify = on_destroy;
	tp_signal_add(&s->events.active, &st.active);
	tp_signal_add(&s->events.destroy, &st.destroy);

	/* Active/inactive transitions (duplicate transitions are ignored). */
	tp_session_test_set_active(s, true);
	assert(st.active_events == 0);
	tp_session_test_set_active(s, false);
	assert(st.active_events == 1 && !st.last_active && !tp_session_is_active(s));
	tp_session_test_set_active(s, false);
	assert(st.active_events == 1);
	tp_session_test_set_active(s, true);
	assert(st.active_events == 2 && st.last_active && tp_session_is_active(s));

	/* Open/close file and GPU discovery. */
	int fd = tp_session_open_file(s, "/dev/input/event3");
	assert(fd == 40 && f.open_count == 1);
	assert(strcmp(f.last_path, "/dev/input/event3") == 0);
	tp_session_close_file(s, fd);
	assert(f.close_count == 1 && f.last_closed_fd == 40);

	int gpu_fd = -1;
	assert(tp_session_find_gpu(s, &gpu_fd) == 1 && gpu_fd == 33);

	/* VT switch. */
	assert(tp_session_change_vt(s, 3));
	assert(f.vt_calls == 1 && f.last_vt == 3);
	assert(!tp_session_change_vt(s, 0));

	/* Destroy emits destroy once and invokes ops.destroy. */
	tp_session_destroy(s);
	assert(st.destroy_events == 1);
	assert(f.destroy_calls == 1);
}

/* ---- Fake logind over a socketpair (B49) ---- */

#define SESSION_PATH "/org/freedesktop/login1/session/c1"
#define SEAT_PATH "/org/freedesktop/login1/seat/seat0"

struct fake_logind {
	int client_fd, peer_fd;
	uint32_t serial;
	unsigned int switched_vt;
};

static bool read_line(int fd, char *out, size_t cap) {
	size_t pos = 0;
	while (pos + 1 < cap) {
		if (recv(fd, &out[pos], 1, 0) != 1)
			return false;
		if (++pos >= 2 && out[pos - 2] == '\r' && out[pos - 1] == '\n') {
			out[pos - 2] = '\0';
			return true;
		}
	}
	return false;
}

static bool read_exact(int fd, void *buf, size_t len) {
	for (size_t got = 0; got < len;) {
		ssize_t n = recv(fd, (char *)buf + got, len - got, 0);
		if (n <= 0)
			return false;
		got += (size_t)n;
	}
	return true;
}

/* One D-Bus message: 16-byte fixed header, fields padded to 8, body. */
static DBusMessage *read_message(int fd) {
	unsigned char head[16];
	if (!read_exact(fd, head, sizeof(head)) || head[0] != 'l')
		return NULL;
	uint32_t body, fields;
	memcpy(&body, head + 4, 4);
	memcpy(&fields, head + 12, 4);
	size_t total = ((16u + fields + 7u) & ~7u) + body;
	char *buf = malloc(total);
	assert(buf);
	memcpy(buf, head, sizeof(head));
	DBusMessage *msg = NULL;
	if (read_exact(fd, buf + 16, total - 16))
		msg = dbus_message_demarshal(buf, (int)total, NULL);
	free(buf);
	return msg;
}

static void send_message(struct fake_logind *f, DBusMessage *msg) {
	dbus_message_set_serial(msg, ++f->serial);
	char *data = NULL;
	int len = 0;
	assert(dbus_message_marshal(msg, &data, &len));
	assert(send(f->peer_fd, data, (size_t)len, MSG_NOSIGNAL) == len);
	dbus_free(data);
	dbus_message_unref(msg);
}

static void reply_variant(struct fake_logind *f, DBusMessage *call, const char *prop) {
	DBusMessage *rep = dbus_message_new_method_return(call);
	DBusMessageIter it, var, st;
	dbus_message_iter_init_append(rep, &it);
	if (strcmp(prop, "Active") == 0) {
		dbus_bool_t yes = TRUE;
		dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
		dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &yes);
	} else if (strcmp(prop, "Seat") == 0) {
		const char *name = "seat0", *path = SEAT_PATH;
		dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "(so)", &var);
		dbus_message_iter_open_container(&var, DBUS_TYPE_STRUCT, NULL, &st);
		dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &name);
		dbus_message_iter_append_basic(&st, DBUS_TYPE_OBJECT_PATH, &path);
		dbus_message_iter_close_container(&var, &st);
	} else {
		dbus_uint32_t vt = 1;
		dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "u", &var);
		dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &vt);
	}
	dbus_message_iter_close_container(&it, &var);
	send_message(f, rep);
}

/* logind pauses the session's devices and marks it inactive before it
 * answers SwitchTo. */
static void send_switch_away(struct fake_logind *f) {
	DBusMessage *pause = dbus_message_new_signal(SESSION_PATH,
		"org.freedesktop.login1.Session", "PauseDevice");
	dbus_uint32_t major = 226, minor = 0;
	const char *kind = "pause";
	dbus_message_append_args(pause, DBUS_TYPE_UINT32, &major,
		DBUS_TYPE_UINT32, &minor, DBUS_TYPE_STRING, &kind, DBUS_TYPE_INVALID);
	send_message(f, pause);

	DBusMessage *props = dbus_message_new_signal(SESSION_PATH,
		"org.freedesktop.DBus.Properties", "PropertiesChanged");
	DBusMessageIter it, dict, entry, var, inval;
	const char *iface = "org.freedesktop.login1.Session", *key = "Active";
	dbus_bool_t no = FALSE;
	dbus_message_iter_init_append(props, &it);
	dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);
	dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
	dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
	dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &var);
	dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &no);
	dbus_message_iter_close_container(&entry, &var);
	dbus_message_iter_close_container(&dict, &entry);
	dbus_message_iter_close_container(&it, &dict);
	dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &inval);
	dbus_message_iter_close_container(&it, &inval);
	send_message(f, props);
}

static void *fake_logind_thread(void *arg) {
	struct fake_logind *f = arg;
	int fd = f->peer_fd;
	char nul = 1, line[256];
	assert(recv(fd, &nul, 1, 0) == 1 && nul == '\0');
	assert(read_line(fd, line, sizeof(line)) && strncmp(line, "AUTH EXTERNAL ", 14) == 0);
	assert(send(fd, "OK 0123456789abcdef\r\n", 21, MSG_NOSIGNAL) == 21);
	assert(read_line(fd, line, sizeof(line)) && strcmp(line, "NEGOTIATE_UNIX_FD") == 0);
	assert(send(fd, "AGREE_UNIX_FD\r\n", 15, MSG_NOSIGNAL) == 15);
	assert(read_line(fd, line, sizeof(line)) && strcmp(line, "BEGIN") == 0);

	DBusMessage *call;
	while ((call = read_message(fd))) {
		const char *member = dbus_message_get_member(call);
		if (dbus_message_get_type(call) != DBUS_MESSAGE_TYPE_METHOD_CALL || !member ||
			dbus_message_get_no_reply(call)) {
			dbus_message_unref(call);
			continue;
		}
		if (strcmp(member, "Get") == 0) {
			const char *iface = NULL, *prop = NULL;
			assert(dbus_message_get_args(call, NULL, DBUS_TYPE_STRING, &iface,
				DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID));
			reply_variant(f, call, prop);
		} else {
			DBusMessage *rep = dbus_message_new_method_return(call);
			if (strcmp(member, "Hello") == 0) {
				const char *name = ":1.42";
				dbus_message_append_args(rep, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
			} else if (strcmp(member, "GetSession") == 0 ||
				strcmp(member, "GetSessionByPID") == 0) {
				const char *path = SESSION_PATH;
				dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
			} else if (strcmp(member, "SwitchTo") == 0) {
				dbus_uint32_t vt = 0;
				assert(dbus_message_get_args(call, NULL, DBUS_TYPE_UINT32, &vt,
					DBUS_TYPE_INVALID));
				f->switched_vt = vt;
				send_switch_away(f);
			}
			send_message(f, rep);
		}
		dbus_message_unref(call);
	}
	return NULL;
}

static int fake_connect_bus(void *ctx, int *out_errno) {
	(void)out_errno;
	return ((struct fake_logind *)ctx)->client_fd;
}

static ssize_t fake_send(void *ctx, int fd, const void *buf, size_t len, int *out_errno) {
	(void)ctx;
	ssize_t n = send(fd, buf, len, MSG_NOSIGNAL);
	if (n < 0 && out_errno)
		*out_errno = errno;
	return n;
}

static ssize_t fake_recv(void *ctx, int fd, void *buf, size_t len, int *out_fds,
	size_t max_fds, size_t *out_nfds, int *out_errno) {
	(void)ctx;
	(void)out_fds;
	(void)max_fds;
	if (out_nfds)
		*out_nfds = 0;
	ssize_t n = recv(fd, buf, len, 0);
	if (n < 0 && out_errno)
		*out_errno = errno;
	return n;
}

static int fake_poll(void *ctx, int fd, short events, int timeout_ms, int *out_errno) {
	(void)ctx;
	struct pollfd p = {.fd = fd, .events = events};
	int r = poll(&p, 1, timeout_ms);
	if (r < 0 && out_errno)
		*out_errno = errno;
	return r;
}

static void fake_close_fd(void *ctx, int fd) {
	(void)ctx;
	close(fd);
}

static int fake_stat(void *ctx, const char *path, uint32_t *major, uint32_t *minor,
	int *out_errno) {
	(void)ctx;
	(void)path;
	(void)out_errno;
	*major = 226;
	*minor = 0;
	return 0;
}

static uid_t fake_uid(void *ctx) { (void)ctx; return 1000; }
static pid_t fake_pid(void *ctx) { (void)ctx; return 1234; }

/* SwitchTo's own reply wait reads logind's pause. The compositor must see
 * the session go inactive on the next loop pass, not on its return (B49). */
static void test_switch_vt_delivers_pause(void) {
	struct fake_logind f = {0};
	int sv[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) == 0);
	f.client_fd = sv[0];
	f.peer_fd = sv[1];
	assert(fcntl(f.client_fd, F_SETFL, O_NONBLOCK) == 0);
	pthread_t th;
	assert(pthread_create(&th, NULL, fake_logind_thread, &f) == 0);

	const struct tam_session_transport_ops ops = {
		.connect_bus = fake_connect_bus, .send_bytes = fake_send,
		.recv_chunk = fake_recv, .poll_fd = fake_poll, .close_fd = fake_close_fd,
		.stat_device = fake_stat, .get_uid = fake_uid, .get_pid = fake_pid,
	};
	tam_loop_t *loop = tam_loop_new();
	assert(loop);
	struct tp_session *s = tp_session_create_with_transport(loop, &ops, &f);
	assert(s && tp_session_is_active(s));
	struct listener_state st = {.sess = s};
	st.active.notify = on_active;
	tp_signal_add(&s->events.active, &st.active);
	st.destroy.notify = on_destroy;
	tp_signal_add(&s->events.destroy, &st.destroy);

	assert(tp_session_change_vt(s, 3));
	assert(f.switched_vt == 3);
	for (int i = 0; i < 4 && tp_session_is_active(s); ++i)
		assert(tam_loop_iterate(loop, 0) >= 0);
	assert(!tp_session_is_active(s));
	assert(st.active_events == 1 && !st.last_active);

	tp_session_destroy(s);
	assert(st.destroy_events == 1);
	shutdown(f.peer_fd, SHUT_RDWR);
	pthread_join(th, NULL);
	close(f.peer_fd);
	tam_loop_free(loop);
}

static void write_connector_status(const char *sys_dir, const char *connector,
	const char *status) {
	char dir[512];
	char path[528];
	snprintf(dir, sizeof(dir), "%s/%s", sys_dir, connector);
	assert(mkdir(dir, 0755) == 0);
	snprintf(path, sizeof(path), "%s/status", dir);
	FILE *f = fopen(path, "w");
	assert(f != NULL);
	fputs(status, f);
	fclose(f);
}

static void test_gpu_selection(void) {
	char tmpl[] = "/tmp/tp-gpu-select-XXXXXX";
	char *sys = mkdtemp(tmpl);
	assert(sys != NULL);

	struct tam_session_gpu_info two[2] = {
		{ .path = "/dev/dri/card0", .major = 226, .minor = 0, .boot_vga = true },
		{ .path = "/dev/dri/card1", .major = 226, .minor = 1, .boot_vga = false },
	};
	size_t idx = 99;
	unsigned int conn = 99;

	/* 0 GPUs fails cleanly. */
	assert(!tp_session_select_gpu_at(sys, two, 0, NULL, &idx, &conn));

	/* Single GPU always picks index 0. */
	assert(tp_session_select_gpu_at(sys, two, 1, NULL, &idx, &conn));
	assert(idx == 0 && conn == 0);

	/* Dual GPU with neither connected falls back to index 0 (boot_vga). */
	write_connector_status(sys, "card0-eDP-1", "disconnected\n");
	write_connector_status(sys, "card1-eDP-2", "disconnected\n");
	assert(tp_session_select_gpu_at(sys, two, 2, NULL, &idx, &conn));
	assert(idx == 0 && conn == 0);

	/* Secondary GPU connected wins over boot_vga disconnected GPU. */
	char p[512];
	snprintf(p, sizeof(p), "%s/card1-eDP-2/status", sys);
	FILE *f = fopen(p, "w");
	assert(f != NULL);
	fputs("connected\n", f);
	fclose(f);
	assert(tp_session_select_gpu_at(sys, two, 2, NULL, &idx, &conn));
	assert(idx == 1 && conn == 1);

	/* Both connected: picks first (boot_vga) GPU. */
	snprintf(p, sizeof(p), "%s/card0-eDP-1/status", sys);
	f = fopen(p, "w");
	assert(f != NULL);
	fputs("connected\n", f);
	fclose(f);
	assert(tp_session_select_gpu_at(sys, two, 2, NULL, &idx, &conn));
	assert(idx == 0 && conn == 1);

	/* MacBookPro11,3 layout: card0 connected, card1 disconnected -> card0. */
	snprintf(p, sizeof(p), "%s/card1-eDP-2/status", sys);
	f = fopen(p, "w");
	assert(f != NULL);
	fputs("disconnected\n", f);
	fclose(f);
	assert(tp_session_select_gpu_at(sys, two, 2, NULL, &idx, &conn));
	assert(idx == 0 && conn == 1);

	/* Explicit TAM_PANE_DRM_DEVICE override matches full path or basename. */
	assert(tp_session_select_gpu_at(sys, two, 2, "/dev/dri/card1", &idx, &conn));
	assert(idx == 1 && conn == 0);
	assert(tp_session_select_gpu_at(sys, two, 2, "card0", &idx, &conn));
	assert(idx == 0 && conn == 1);
	assert(!tp_session_select_gpu_at(sys, two, 2, "/dev/dri/card9", &idx, &conn));

	char rm_cmd[512];
	snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", sys);
	assert(system(rm_cmd) == 0);
}

int main(void) {
	test_env_validation();
	test_ops_adapter();
	test_switch_vt_delivers_pause();
	test_gpu_selection();
	printf("test_session_adapter: ok\n");
	return 0;
}
