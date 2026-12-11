/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_PRESENTATION_H
#define TAM_PANE_PRESENTATION_H

#include "tam-pane/geom.h"
#include <stdbool.h>

struct tp_client;
struct tp_monitor;
struct tp_server;
struct tp_scene_node;

void tp_presentations_init(struct tp_server *s);
void tp_presentations_finish(struct tp_server *s);
void tp_presentations_monitor_finish(struct tp_monitor *m);
void tp_presentations_client_finish(struct tp_client *c);
void tp_presentations_clear_hidden(struct tp_monitor *m);
void tp_presentations_sync(struct tp_server *s);
void tp_presentations_schedule(struct tp_server *s);
void tp_presentation_place(struct tp_client *c, struct tp_monitor *m,
                           struct tp_rect box, bool visible);
struct tp_rect tp_presentation_geometry(const struct tp_client *c,
                                         const struct tp_monitor *m);

bool tp_presentation_copy_bounds(const struct tp_client *, const struct tp_monitor *,
	const struct tp_scene_node *, struct tp_rect *);

struct tp_rect tp_presentation_float_box(const struct tp_client *c,
                                          const struct tp_monitor *m);

#endif
