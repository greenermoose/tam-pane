/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "lua_internal.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/spawn.h"
#include "tam-pane/visuals_math.h"
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <lualib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>


bool tp_cfg_monitor_list_set(struct tp_lua_monitor_list *list,
							 const struct tp_monitor_config *cfg);
int tp_cfg_lua_clear_monitors(lua_State *L);
int tp_cfg_lua_config(lua_State *L);
int tp_cfg_lua_idle_power(lua_State *L);
int tp_cfg_lua_monitor(lua_State *L);
void tp_cfg_monitor_list_clear(struct tp_lua_monitor_list *list);
