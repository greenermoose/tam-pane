/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "tam-pane/cursor.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/input.h"
#include "tam-pane/idle.h"
#include "tam-pane/launch.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/scene.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/swapchain.h"
#include "tam-pane/wire/capture.h"
#include "tam-pane/wire/lock_idle.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/output_layout.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/output_power.h"
#include "tam-pane/presentation.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/server.h"
#include "tam-pane/tags.h"
#include "tam-pane/tp_backend.h"
#include "tam-pane/tp_output.h"
#include "tam-pane/wire/data.h"
#include "tam-pane/wire/desktop.h"
#include "tam-pane/wire/ime.h"
#include "tam-pane/wire/layer.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/output_control.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "tam-pane/workspace.h"
#include <drm/drm_fourcc.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tam.h>
#include <time.h>
#include <unistd.h>
#include "tam-pane/platform/native.h"

#include "native_scene_internal.h"

/* XDG_TOPLEVEL_STATE_FULLSCREEN bit in the wire configure states field. */
enum { NATIVE_FULLSCREEN = 1u << 2 };

bool tp_ns_allow_drag(struct tp_wire_surface *origin, void *data);
bool tp_ns_collect_dmabuf_formats(struct tp_native_scene *scene);
bool tp_ns_control_configure(const struct tp_wire_output_config *configs, size_t n,
	bool test, void *data);
bool tp_ns_control_set_gamma(struct tp_wire_output *wire, const uint16_t *table,
	uint32_t size, void *data);
bool tp_ns_control_set_power(struct tp_wire_output *wire, bool enabled, void *data);
bool tp_ns_dmabuf_importable(const struct tp_wire_dmabuf *dmabuf, void *data);
bool tp_ns_publish_control(struct tp_native_scene *scene);
bool tp_ns_surface_visible(struct tp_wire_surface *surface, int *x, int *y);
bool tp_ns_sync_outputs(struct tp_native_scene *scene);
bool tp_ns_window_launched(struct tp_wire_window *window, const char *token, void *data);
struct native_output *tp_ns_find_output(struct tp_native_scene *scene,
	const struct tp_monitor *monitor);
struct native_output *tp_ns_find_wire_output(struct tp_native_scene *scene,
	struct tp_wire_output *wire);
struct native_output *tp_ns_monitor_output(struct tp_monitor *m);
struct surface_tree *tp_ns_surface_tree(struct tp_native_scene *scene,
	struct tp_wire_surface *surface);
struct tp_wire_surface *tp_ns_lock_keyboard(struct tp_native_scene *scene);
void tp_ns_client_connected(int pid, void *data);
void tp_ns_detach(struct tp_wire_surface *surface, void *data);
void tp_ns_drag_changed(bool active, void *data);
void tp_ns_drag_icon_changed(struct tp_wire_surface *surface,
	int32_t x, int32_t y, void *data);
void tp_ns_finish_frame(struct native_output *output,
	const struct tp_wire_presented *completion);
void tp_ns_grab_changed(struct tp_wire_window *window, void *data);
void tp_ns_ime_popup_changed(struct tp_wire_surface *surface,
	const struct tp_wire_shell_box *box, void *data);
void tp_ns_keyboard_focus(struct tp_native_scene *scene);
void tp_ns_layer_changed(struct tp_wire_layer *layer, void *data);
void tp_ns_layer_created(struct tp_wire_layer *layer, void *data);
void tp_ns_layer_destroyed(struct tp_wire_layer *layer, void *data);
void tp_ns_layer_focus_changed(void *data);
void tp_ns_layer_usable(struct tp_wire_output *output,
	const struct tp_wire_shell_box *box, void *data);
void tp_ns_layer_yielded(struct tp_wire_layer *layer, void *data);
void tp_ns_lock_surface_changed(struct tp_wire_output *wire,
	struct tp_wire_surface *surface, void *data);
void tp_ns_output_hint(struct tp_wire_surface *surface, struct native_output *output);
void tp_ns_place_role(struct tp_native_scene *scene, struct tp_wire_surface *surface,
	struct tp_scene_node *parent, int x, int y, int gx, int gy, bool visible);
void tp_ns_position_drag_icon(struct tp_native_scene *scene);
void tp_ns_preferred(struct tp_wire_surface *surface, float scale, uint32_t transform);
void tp_ns_preserve_panel_hover(struct tp_native_scene *scene, struct tp_wire_surface *surface);
void tp_ns_warp_pointer(struct tp_wire_surface *surface, double x, double y, void *data);
void tp_ns_publish_desktop_windows(struct tp_native_scene *scene);
void tp_ns_publish_tags(struct tp_native_scene *scene);
void tp_ns_publish_window(struct tp_native_scene *scene, struct tp_wire_window *window);
void tp_ns_remove_output(struct tp_native_scene *scene, struct native_output *entry);
void tp_ns_schedule_sync(struct tp_native_scene *scene);
void tp_ns_select_layer_output(struct tp_native_scene *scene);
void tp_ns_surface_committed(struct tp_wire_surface *surface, void *data);
void tp_ns_surface_destroyed(struct tp_wire_surface *surface, void *data);
void tp_ns_sync_membership(struct tp_native_scene *scene, struct surface_tree *tree);
void tp_ns_update_buffer(struct surface_tree *tree, struct tp_wire_surface *surface);
void tp_ns_update_cursor(const struct tp_wire_cursor_request *request, void *data);
void tp_ns_update_ime_geometry(struct tp_native_scene *scene,
	struct tp_wire_surface *target);
void tp_ns_window_activate(struct tp_wire_window *window, const char *app_id, void *data);
void tp_ns_window_changed(struct tp_wire_window *window, void *data);
void tp_ns_window_configured(struct tp_wire_window *window, uint32_t serial, void *data);
void tp_ns_window_destroyed(struct tp_wire_window *window, void *data);
void tp_ns_window_initial(struct tp_wire_window *window, void *data);
void tp_ns_window_request(struct tp_wire_window *window,
	const struct tp_wire_window_request *request, void *data);
