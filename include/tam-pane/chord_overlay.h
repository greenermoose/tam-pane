/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Built-in chord composer overlay rendered onto TP_LAYER_OVERLAY via a scene
 * buffer, with the monospace font at the display's own pixel size. An embedded
 * bitmap font stands in when no font file can be read.
 */
#ifndef TAM_PANE_CHORD_OVERLAY_H
#define TAM_PANE_CHORD_OVERLAY_H

#include <stdbool.h>

struct tp_server;
struct tp_chord_overlay;
struct tp_rect;

bool tp_chord_overlay_init(struct tp_server *s);
void tp_chord_overlay_finish(struct tp_server *s);

/* Redraw and show/hide the overlay to match s->chord, s->locked and s->frozen.
 * A frozen screen already shows the composer, so the live one hides. */
void tp_chord_overlay_update(struct tp_server *s);

/* Where the panel is drawn, in layout coordinates. False while it is hidden.
 * box may be NULL. */
bool tp_chord_overlay_box(const struct tp_server *s, struct tp_rect *box);

#endif
