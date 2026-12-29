/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/*
 * Lua key bindings, chord parser, and tp.dsp.* dispatcher values.
 *
 * Pure module (no wlroots, no libxkbcommon linkage): uses libtam-keymap.a
 * for keysym lookup and canonicalization. Default bindings are loaded from
 * an embedded Lua chunk using the exact same tp.bind / tp.dsp.* API exposed
 * to init.lua.
 */
#include "lua_internal.h"
#include "tam-pane/gamma.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/tags.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_keymap.h>

#define TP_DSP_MT "tp.dispatcher"

int tp_bind_lua_bind(lua_State *L);
int tp_bind_lua_clear_binds(lua_State *L);
int tp_bind_lua_mouse_bind(lua_State *L);
int tp_bind_lua_mouse_unbind(lua_State *L);
int tp_bind_lua_unbind(lua_State *L);
