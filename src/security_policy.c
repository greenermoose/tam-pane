/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/security.h"
#include <stddef.h>
#include <string.h>

/*
 * Every Wayland global advertised by tam-pane must be explicitly listed in
 * one of the two tables below and documented in arch/protocols.md.
 * Unclassified globals return TP_GLOBAL_UNKNOWN and fail closed (treated as
 * privileged) so a new global cannot be exposed to sandboxed clients by
 * accident.
 */
static const char *const UNPRIVILEGED_GLOBALS[] = {
	"wl_compositor",
	"wl_subcompositor",
	"wl_shm",
	"wl_drm",
	"zwp_linux_dmabuf_v1",
	"wp_linux_drm_syncobj_manager_v1",
	"wl_fixes",
	"wl_data_device_manager",
	"wl_output",
	"wl_seat",
	"xdg_wm_base",
	"wp_viewporter",
	"wp_fractional_scale_manager_v1",
	"wp_presentation",
	"zwp_idle_inhibit_manager_v1",
	"wp_cursor_shape_manager_v1",
	"zxdg_output_manager_v1",
	"zwp_text_input_manager_v3",
	"xdg_activation_v1",
	"zwp_primary_selection_device_manager_v1",
	"zxdg_decoration_manager_v1",
};

static const char *const PRIVILEGED_GLOBALS[] = {
	/* Active in 0.1.18 */
	"wp_security_context_manager_v1",
	"zwlr_layer_shell_v1",
	"tam_panel_hover_v1",
	"tam_guide_v1",
	"tam_pointer_warp_v1",
	/* Planned P3 privileged globals (including capture-source companions and
	 * replacement clipboard protocols). */
	"zwlr_foreign_toplevel_manager_v1",
	"ext_foreign_toplevel_list_v1",
	"ext_workspace_manager_v1",
	"ext_session_lock_manager_v1",
	"ext_idle_notifier_v1",
	"zwlr_output_power_manager_v1",
	"zwlr_screencopy_manager_v1",
	"ext_image_copy_capture_manager_v1",
	"ext_output_image_capture_source_manager_v1",
	"ext_foreign_toplevel_image_capture_source_manager_v1",
	"zwlr_output_manager_v1",
	"zwlr_gamma_control_manager_v1",
	"zwlr_data_control_manager_v1",
	"ext_data_control_manager_v1",
	"zwp_input_method_manager_v2",
	"zwp_virtual_keyboard_manager_v1",
	"zwp_keyboard_shortcuts_inhibit_manager_v1",
};

static bool list_contains(const char *const *list, size_t count,
						  const char *name) {
	for (size_t i = 0; i < count; i++) {
		if (strcmp(list[i], name) == 0)
			return true;
	}
	return false;
}

enum tp_global_class tp_security_classify_global(const char *interface_name) {
	if (!interface_name || !*interface_name)
		return TP_GLOBAL_UNKNOWN;
	if (list_contains(UNPRIVILEGED_GLOBALS,
					  sizeof(UNPRIVILEGED_GLOBALS) /
						  sizeof(UNPRIVILEGED_GLOBALS[0]),
					  interface_name))
		return TP_GLOBAL_UNPRIVILEGED;
	if (list_contains(PRIVILEGED_GLOBALS,
					  sizeof(PRIVILEGED_GLOBALS) /
						  sizeof(PRIVILEGED_GLOBALS[0]),
					  interface_name))
		return TP_GLOBAL_PRIVILEGED;
	return TP_GLOBAL_UNKNOWN;
}

bool tp_security_allow_privileged(bool has_security_context, uid_t peer_uid,
								  uid_t self_uid) {
	if (has_security_context)
		return false;
	if (peer_uid != self_uid)
		return false;
	return true;
}

enum tp_global_role tp_security_global_role(const char *name) {
	if (strcmp(name, "ext_session_lock_manager_v1") == 0)
		return TP_GLOBAL_ROLE_LOCKER;
	if (strcmp(name, "zwlr_screencopy_manager_v1") == 0 ||
		strcmp(name, "ext_image_copy_capture_manager_v1") == 0 ||
		strcmp(name, "ext_output_image_capture_source_manager_v1") == 0 ||
		strcmp(name, "ext_foreign_toplevel_image_capture_source_manager_v1") == 0)
		return TP_GLOBAL_ROLE_CAPTURE;
	return TP_GLOBAL_ROLE_NONE;
}
