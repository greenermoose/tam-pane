/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Legacy wlroots protocol managers for in-process fixtures only.
 * Production links server_fixture_stub.c instead. */
#include "tam-pane/server.h"
#include "tam-pane/capture.h"
#include "tam-pane/client.h"
#include "tam-pane/decoration.h"
#include "tam-pane/foreign_toplevel.h"
#include "tam-pane/layer.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/output_power.h"
#include "tam-pane/presentation.h"
#include "tam-pane/security.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/tp_backend.h"
#include "tam-pane/workspace.h"
#include "tam-pane/xdg_activation.h"
#include <tam.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_shell.h>

bool tp_fixture_install_protocols(struct tp_server *s) {
	wlr_renderer_init_wl_display(s->renderer, s->display);
	s->compositor = wlr_compositor_create(s->display, 6, s->renderer);
	if (s->compositor)
		tp_presentations_init(s);
	if (!s->compositor) {
		tam_log_error("cannot create compositor global");
		return false;
	}
	wlr_subcompositor_create(s->display);
	wlr_data_device_manager_create(s->display);
	s->primary_selection_mgr =
		wlr_primary_selection_v1_device_manager_create(s->display);
	s->data_control_mgr = wlr_data_control_manager_v1_create(s->display);
	s->ext_data_control_mgr =
		wlr_ext_data_control_manager_v1_create(s->display, 1);
	wlr_viewporter_create(s->display);
	wlr_fractional_scale_manager_v1_create(s->display, 1);
	/* The scene sends the feedback. GTK 4 needs it: without it, GTK times
	 * frames from the output's refresh, and divides by zero on a nested
	 * output, whose refresh is 0 (B6). */
	wlr_presentation_create(s->display,
		tp_backend_registry_primary_wlr(&s->backends), 2);

	s->xdg_shell = wlr_xdg_shell_create(s->display, 6);
	s->layer_shell = wlr_layer_shell_v1_create(s->display, 4);
	if (!s->xdg_shell || !s->layer_shell) {
		tam_log_error("cannot create xdg-shell or layer-shell");
		return false;
	}
	if (!tp_security_init(s) || !tp_foreign_toplevel_init(s) ||
		!tp_workspace_init(s) || !tp_session_lock_init(s) ||
		!tp_output_power_init(s) || !tp_capture_init(s) ||
		!tp_output_mgmt_init(s) || !tp_xdg_activation_init(s) ||
		!tp_decoration_init(s))
		return false;

	tp_layers_init(s);
	tp_clients_init(s);
	return true;
}
