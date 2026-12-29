/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/*
 * Pure IPC wire helpers and the `tam-pane msg` CLI client (no wlroots).
 */
#include "tam-pane/ipc.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/tags.h"
#include <ctype.h>
#include <errno.h>
#include <tam_sock.h>
#include <sys/time.h>
#include <poll.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#include <tam_parse.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

bool tp_proto_parse_positive_int(const char *s, long min_v, long max_v,
							   long *out);
bool tp_proto_parse_window_id(const char *token, uint64_t *out);
const char *tp_proto_cardinal_dir_name(int dir);
uint32_t tp_proto_all_subscribable_mask(void);
