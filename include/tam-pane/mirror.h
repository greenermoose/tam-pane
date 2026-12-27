/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Mirror mode (B58). Each tag is arranged once, on its lead display, and
 * every display shows that arrangement at one even scale, centered. Outside
 * Mirror mode each display leads itself and every function here changes
 * nothing.
 */
#ifndef TAM_PANE_MIRROR_H
#define TAM_PANE_MIRROR_H

#include "tam-pane/geom.h"
#include <stdbool.h>

struct tp_client;
struct tp_monitor;
struct tp_server;

bool tp_mirror_active(const struct tp_server *s);

/* The display whose layout m shows now. It stays the same for a tag until
 * the mode changes or that display goes away. */
struct tp_monitor *tp_mirror_lead(struct tp_monitor *m);

/* Forget the leads (all of them, or the tags m leads). */
void tp_mirror_reset(struct tp_server *s, const struct tp_monitor *m);

/* The part of m's usable area that shows the lead's usable area. */
struct tp_rect tp_mirror_view(struct tp_monitor *m);

/* The largest centered rectangle in `into` with the shape of `shape`. */
struct tp_rect tp_mirror_fit(struct tp_rect shape, struct tp_rect into);

/* Map a box between two areas of the same shape. */
struct tp_rect tp_mirror_map(struct tp_rect box, struct tp_rect from,
							 struct tp_rect to);

/* Map a point on m to its place in the lead's layout. */
void tp_mirror_to_lead(struct tp_monitor *m, double *x, double *y);

#endif
