/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/native_scene.h"
#include "tam-pane/layer.h"
#include "tam-pane/focus.h"
#include "tam-pane/client.h"
#include "tam-pane/input.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/monitor.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/wallpaper.h"
#include <stdlib.h>
#include <tam.h>
#include "tam-pane/platform/native.h"

void tp_layers_arrange(struct tp_monitor *m) {
	m->usable = m->disabled ? (struct tp_rect){0} : m->area;
	if (!m->disabled)
		tp_native_layer_usable(m, &m->usable);
	tp_wallpaper_monitor_update(m);
}
