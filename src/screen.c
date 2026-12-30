/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Giving the displays, input devices and login session to tam-balm, and
 * taking them again. Windows and their programs run on meanwhile. */
#include "tam-pane/screen.h"
#include "tam-pane/backend.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/server.h"
#include "tam-pane/session.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>

#define SCREEN_CRASH_RETRY_MS 50
#define SCREEN_CRASH_RETRY_MAX 20

static double now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static struct tp_hw_backend *kms(struct tp_server *s) {
	struct tp_hw_backend *w = tp_backend_registry_primary_wlr(&s->backends);
	return tp_backend_is_tam(w) ? w : NULL;
}

static bool send_line(struct tp_server *s, const char *line) {
	if (!s || s->screen_fd < 0 || !line)
		return false;
	size_t len = strlen(line);
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(s->screen_fd, line + off, len - off, MSG_NOSIGNAL);
		if (n > 0) {
			off += (size_t)n;
		} else if (n < 0 && errno == EINTR) {
			continue;
		} else {
			return false;
		}
	}
	return true;
}

static void cancel_retry(struct tp_server *s) {
	if (s->screen_retry_timer > 0 && s->event_loop) {
		tam_loop_timer_cancel(s->event_loop, s->screen_retry_timer);
	}
	s->screen_retry_timer = 0;
	s->screen_retry_left = 0;
}

static bool on_crash_retry(void *data) {
	struct tp_server *s = data;
	s->screen_retry_timer = 0;
	if (s->stopping || !s->session || !tp_session_is_released(s->session))
		return false;
	const char *why = NULL;
	if (tp_screen_take(s, &why))
		return false;
	if (--s->screen_retry_left > 0) {
		s->screen_retry_timer = tam_loop_timer(
			s->event_loop, SCREEN_CRASH_RETRY_MS, on_crash_retry, s);
	} else {
		tam_log_error("screen: gave up retaking after link closed: %s",
			why ? why : "unknown error");
	}
	return false;
}

static void on_link_closed(struct tp_server *s) {
	if (s->screen_fd >= 0) {
		if (s->event_loop)
			tam_loop_unwatch(s->event_loop, s->screen_fd);
		close(s->screen_fd);
		s->screen_fd = -1;
	}
	s->screen_len = 0;
	if (s->stopping || !s->session || !tp_session_is_released(s->session))
		return;
	const char *why = NULL;
	if (!tp_screen_take(s, &why)) {
		/* On SIGKILL of tam-balm, logind may need a few milliseconds to
		 * notice the dead peer's D-Bus disconnect. */
		s->screen_retry_left = SCREEN_CRASH_RETRY_MAX;
		s->screen_retry_timer = tam_loop_timer(
			s->event_loop, SCREEN_CRASH_RETRY_MS, on_crash_retry, s);
	}
}

static void handle_link_line(struct tp_server *s, const char *line) {
	if (strcmp(line, "yours") == 0) {
		const char *why = NULL;
		if (!tp_screen_take(s, &why)) {
			tam_log_error("screen: could not take displays: %s",
				why ? why : "unknown error");
			(void)send_line(s, "yours\n");
		}
	}
	/* "mine" is an acknowledgement from tam-balm; nothing to do. */
}

static void on_screen_read(int fd, unsigned mask, void *data) {
	struct tp_server *s = data;
	(void)fd;
	for (;;) {
		if (s->screen_len + 1 >= sizeof(s->screen_buf)) {
			s->screen_len = 0;
		}
		ssize_t n = read(s->screen_fd, s->screen_buf + s->screen_len,
			sizeof(s->screen_buf) - 1 - s->screen_len);
		if (n > 0) {
			s->screen_len += (size_t)n;
			s->screen_buf[s->screen_len] = '\0';
			size_t off = 0;
			for (;;) {
				char *nl = memchr(s->screen_buf + off, '\n',
					s->screen_len - off);
				if (!nl)
					break;
				*nl = '\0';
				if (nl > s->screen_buf + off && nl[-1] == '\r')
					nl[-1] = '\0';
				handle_link_line(s, s->screen_buf + off);
				off = (size_t)(nl - s->screen_buf) + 1;
				if (s->screen_fd < 0)
					return;
			}
			if (off > 0) {
				s->screen_len -= off;
				memmove(s->screen_buf, s->screen_buf + off, s->screen_len);
			}
		} else if (n == 0) {
			on_link_closed(s);
			return;
		} else if (errno == EINTR) {
			continue;
		} else if (errno == EAGAIN || errno == EWOULDBLOCK) {
			if (mask & TAM_FD_ERROR)
				on_link_closed(s);
			return;
		} else {
			on_link_closed(s);
			return;
		}
	}
}

void tp_screen_adopt(struct tp_server *s) {
	s->screen_fd = -1;
	s->screen_len = 0;
	s->screen_retry_timer = 0;
	s->screen_retry_left = 0;
	const char *raw = getenv("TAM_BALM_LINK_FD");
	if (!raw || !*raw)
		return;
	int64_t val = 0;
	if (tam_parse_i64(raw, strlen(raw), 10, 0, &val) != 0 || val < 3 || val > 65535) {
		unsetenv("TAM_BALM_LINK_FD");
		return;
	}
	int fd = (int)val;
	int fdflags = fcntl(fd, F_GETFD, 0);
	int flflags = fcntl(fd, F_GETFL, 0);
	unsetenv("TAM_BALM_LINK_FD");
	if (fdflags < 0 || flflags < 0)
		return;
	(void)fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
	(void)fcntl(fd, F_SETFL, flflags | O_NONBLOCK);
	s->screen_fd = fd;
}

void tp_screen_start(struct tp_server *s) {
	if (!s || s->screen_fd < 0 || !s->event_loop)
		return;
	if (tam_loop_watch(s->event_loop, s->screen_fd, TAM_FD_READ,
			on_screen_read, s) < 0) {
		tam_log_warn("screen: cannot watch link fd");
		close(s->screen_fd);
		s->screen_fd = -1;
		return;
	}
	(void)send_line(s, "mine\n");
}

void tp_screen_finish(struct tp_server *s) {
	if (!s)
		return;
	cancel_retry(s);
	if (s->screen_fd >= 0 && s->event_loop)
		tam_loop_unwatch(s->event_loop, s->screen_fd);
}

void tp_screen_close_fd(struct tp_server *s) {
	if (!s || s->screen_fd < 0)
		return;
	close(s->screen_fd);
	s->screen_fd = -1;
}

bool tp_screen_linked(const struct tp_server *s) {
	return s && s->screen_fd >= 0;
}

void tp_screen_notify_lock(struct tp_server *s, bool covered) {
	if (!s || s->screen_fd < 0)
		return;
	(void)send_line(s, covered ? "covered\n" : "uncovered\n");
}

bool tp_screen_give(struct tp_server *s, const char **why) {
	if (!s->session || !kms(s))
		return *why = "this desktop has no displays to give", false;
	if (s->screen_fd < 0)
		return *why = "not started from tam-balm", false;
	if (s->locked || tp_native_locker_running(s))
		return *why = "session is locked", false;
	if (tp_session_is_released(s->session))
		return *why = "the displays are already given", false;
	double t0 = now_ms();
	tp_session_pause(s->session);
	double t1 = now_ms();
	if (!tp_kms_backend_lend(kms(s)))
		tam_log_error("screen: cannot let go of the graphics card");
	tp_session_release(s->session);
	tam_log_info("screen: given (input %.1f ms, card and session %.1f ms)",
		t1 - t0, now_ms() - t1);
	if (!send_line(s, "yours\n")) {
		tam_log_warn("screen: link closed while giving; taking back");
		on_link_closed(s);
	}
	return true;
}

bool tp_screen_take(struct tp_server *s, const char **why) {
	if (!s->session || !tp_session_is_released(s->session))
		return *why = "the displays are not given", false;
	cancel_retry(s);
	double t0 = now_ms();
	int fd = -1;
	if (!tp_session_retake(s->session, &fd))
		return *why = "cannot take the login session", false;
	double t1 = now_ms();
	if (!tp_kms_backend_reclaim(kms(s), fd))
		return *why = "cannot use the graphics card", false;
	double t2 = now_ms();
	tp_session_resume(s->session);
	tam_log_info("screen: taken (session and card %.1f ms, buffers %.1f ms, "
		"input %.1f ms)", t1 - t0, t2 - t1, now_ms() - t2);
	if (s->screen_fd >= 0)
		(void)send_line(s, "mine\n");
	return true;
}
