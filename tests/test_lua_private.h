/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
/* Pure unit tests for tam-pane's sandboxed Lua 5.5 runtime (no wlroots). */
#include "check.h"
#include "tam-pane/lua.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>


bool lt_write_text(const char *path, const char *text);
extern char lt_last_argv[512];
extern char lt_last_spawned[256];
extern char lt_spawn_log[16][256];
extern int lt_action_count;
extern int lt_argv_spawn_count;
extern int lt_spawn_count;
extern int lt_spawn_log_count;
extern struct tp_action lt_last_action;
uint64_t lt_now_ms(void);
void lt_mock_action(const struct tp_action *act, void *userdata);
void lt_mock_spawn(const char *cmd);
void lt_mock_spawn_argv(const char *const argv[]);
void lt_reset_spawn_log(void);
void lt_test_capture_launcher(void);
void lt_test_chord_parser(void);
void lt_test_controls_0_2_8(void);
void lt_test_controls_and_borders_0_2_17(void);
void lt_test_custom_bindings_and_callbacks(void);
void lt_test_default_bindings(void);
void lt_test_event_hooks(void);
void lt_test_focused_window(void);
void lt_test_gamma_freeze_and_lock_events_0_2_16(void);
void lt_test_layouts_and_scratchpad(void);
void lt_test_live_reload(void);
void lt_test_lock_and_binding_gate(void);
void lt_test_memory_and_pattern_limits(void);
void lt_test_r1_17_pattern_and_utf8_0_3_0(void);
void lt_test_startup_hook(void);
void lt_test_visuals_config_0_4_0(void);
void lt_test_window_rules(void);
