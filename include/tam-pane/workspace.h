/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ext-workspace-v1 protocol (0.2.0): exposes each monitor's 9 tags as
 * workspaces in a per-monitor workspace group. Desktop mode coordinates
 * which tags each output shows.
 */
#ifndef TAM_PANE_WORKSPACE_H
#define TAM_PANE_WORKSPACE_H

#include <stdbool.h>

struct tp_server;
struct tp_monitor;
struct tp_client;

#include "tam-pane/tags.h"

enum tp_desktop_mode { TP_DESKTOP_SET, TP_DESKTOP_MIRROR, TP_DESKTOP_OMARCHY };

void tp_desktop_init(struct tp_server *s);
void tp_desktop_update(struct tp_server *s);
bool tp_desktop_cycle(struct tp_server *s);
unsigned int tp_desktop_count(const struct tp_server *s);
tp_tags_t tp_desktop_selection(struct tp_monitor *m);
bool tp_desktop_select(struct tp_monitor *m, unsigned int number, bool toggle);
void tp_desktop_back(struct tp_monitor *m);
bool tp_desktop_tag(struct tp_monitor *m, unsigned int tag, bool toggle);
void tp_desktop_key(struct tp_server *s, unsigned int tag, bool toggle);
bool tp_desktop_reveal(struct tp_client *c);
struct tp_monitor *tp_desktop_output(struct tp_server *s, unsigned int index);

bool tp_workspace_init(struct tp_server *s);
void tp_workspace_finish(struct tp_server *s);

void tp_workspace_monitor_init(struct tp_monitor *m);
void tp_workspace_monitor_finish(struct tp_monitor *m);
void tp_workspace_sync_monitor(struct tp_monitor *m);

#endif
