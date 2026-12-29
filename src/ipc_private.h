/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/*
 * Server-side Unix domain IPC listener, request dispatcher, and non-blocking
 * event fan-out.
 *
 * No blocking I/O on the compositor event loop: every socket is non-blocking,
 * outbound data is buffered per client with a hard TP_IPC_MAX_OUTBUF cap, and
 * slow subscribers that exceed the cap are disconnected cleanly.
 */
#define _GNU_SOURCE
#include "tam-pane/ipc.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/cursor.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/visuals.h"
#include "tam-pane/visuals_math.h"
#include "tam-pane/input.h"
#include "tam-pane/layer.h"
#include "tam-pane/launch.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/output_power.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/workspace.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <tam.h>
#include <tam_keymap.h>
#include <tam_uni.h>
#include <unistd.h>
#include "tam-pane/platform/native.h"

struct tp_ipc_client {
	struct tp_list link;
	struct tp_ipc_server *ipc;
	int fd;
	char rbuf[TP_IPC_MAX_LINE + 1];
	size_t rlen;
	char *body;
	size_t body_need;
	size_t body_len;
	uint64_t body_window_id;
	tam_str_t wbuf;
	size_t woff;
	uint32_t sub_mask;
	bool close_after_write;
};

struct tp_ipc_server {
	struct tp_server *server;
	int listen_fd;
	char socket_path[PATH_MAX];
	bool socket_created;
	struct tp_list clients; /* tp_ipc_client.link */
	size_t client_count;
	uint32_t sub_counts[TP_EVENT_COUNT];
};

bool tp_ipc_locker_running(struct tp_server *s);
tam_str_t tp_ipc_build_actions(const struct tp_server *s);
tam_str_t tp_ipc_build_binds(const struct tp_server *s);
tam_str_t tp_ipc_build_chord(const struct tp_server *s);
tam_str_t tp_ipc_build_cursor(struct tp_server *s);
tam_str_t tp_ipc_build_desktop(struct tp_server *s);
tam_str_t tp_ipc_build_devices(const struct tp_server *s);
tam_str_t tp_ipc_build_focused(struct tp_server *s);
tam_str_t tp_ipc_build_freeze(struct tp_server *s);
tam_str_t tp_ipc_build_gamma(struct tp_server *s);
tam_str_t tp_ipc_build_keyboards(const struct tp_server *s);
tam_str_t tp_ipc_build_lock_state(struct tp_server *s);
tam_str_t tp_ipc_build_monitors(const struct tp_server *s);
tam_str_t tp_ipc_build_tags(const struct tp_server *s);
tam_str_t tp_ipc_build_version(const struct tp_server *s);
tam_str_t tp_ipc_build_visuals(struct tp_server *s);
tam_str_t tp_ipc_build_windows(const struct tp_server *s);
