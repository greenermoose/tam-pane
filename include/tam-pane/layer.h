/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Layer-shell surfaces: panels, bars, launchers and notifications.
 * Each surface lives on one monitor, reserves exclusive space in
 * tp_monitor.usable, and attaches its popups to TP_LAYER_OVERLAY.
 */
#ifndef TAM_PANE_LAYER_H
#define TAM_PANE_LAYER_H

#include <stdbool.h>
#include <stdint.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wayland-server-core.h>
#else
#include "tam-pane/platform/native.h"
#endif

struct tp_monitor;
struct tp_server;
struct tp_scene_node;
struct tp_hw_layer_surface_v1;
struct tp_hw_surface;

struct tp_layer_surface {
	struct tp_list link; /* tp_monitor.layers */
	struct tp_server *server;
	struct tp_monitor *mon;
	struct tp_hw_layer_surface_v1 *layer_surface;
	struct tp_scene_node *tp_tree;
	struct tp_scene_node *tp_content;
	struct tp_scene_node *tp_popup_tree;
	bool mapped;
	uint32_t layer; /* enum zwlr_layer_shell_v1_layer */
	struct tp_listener map;
	struct tp_listener unmap;
	struct tp_listener commit;
	struct tp_listener destroy;
	struct tp_listener new_popup;
};

void tp_layer_popup_cancel(struct tp_server *s);
void tp_layers_init(struct tp_server *s);
void tp_layers_finish(struct tp_server *s);

/* Configure every layer surface on `m` and recompute `m->usable`. */
void tp_layers_arrange(struct tp_monitor *m);

/* Close and detach every layer surface bound to `m` before `m` is freed. */
void tp_layers_monitor_destroy(struct tp_monitor *m);

/* Return the layer surface owning `surface` (or its popup), or NULL. */
struct tp_layer_surface *tp_layer_from_surface(struct tp_hw_surface *surface);

#endif
