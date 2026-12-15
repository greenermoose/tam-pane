/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/native_scene.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/monitor.h"
#include "tam-pane/focus.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/scene.h"
#include "tam-pane/server.h"
#include "tam-pane/session_lock.h"
#include <stdlib.h>
#include <tam.h>
#include "tam-pane/platform/native.h"
#include "tam-pane/output_layout.h"

void tp_output_mgmt_update(struct tp_server *s) {
	if (s && !s->stopping)
		tp_native_outputs_changed(s);
}
