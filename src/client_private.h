/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "tam-pane/client.h"
#include "tam-pane/capture.h"
#include "tam-pane/focus.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/launch.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/mirror.h"
#include "tam-pane/monitor.h"
#include "tam-pane/presentation.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/visuals.h"
#include "tam-pane/wire/shell.h"
#include "tam-pane/wire/surface.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include "tam-pane/platform/native.h"

bool tp_client_default_float_size(struct tp_client *c);
bool tp_client_float_on_monitor(const struct tp_client *c);
void tp_client_apply_floating(struct tp_client *c);
void tp_client_apply_fullscreen(struct tp_client *c, bool fullscreen);
void tp_client_center_float(struct tp_client *c);
void tp_client_half_monitor_size(struct tp_client *c);
