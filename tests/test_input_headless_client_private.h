/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#define _GNU_SOURCE
#include "test_input_headless_client.h"
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>
#include "security-context-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "keyboard-shortcuts-inhibit-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include <gbm.h>
#include <glob.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "wlr-gamma-control-unstable-v1-client-protocol.h"
#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "input-method-unstable-v2-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "primary-selection-unstable-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"
#include "ext-data-control-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <tam.h>
#include <stdio.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <fcntl.h>
#include <poll.h>
#include <drm/drm_fourcc.h>
#include "presentation-time-client-protocol.h"

enum tp_global_class { TP_GLOBAL_UNKNOWN = 0, TP_GLOBAL_UNPRIVILEGED, TP_GLOBAL_PRIVILEGED };
enum tp_global_class tp_security_classify_global(const char *interface_name);


extern const struct ext_data_control_device_v1_listener ihc_ext_dc_dev_listener;
extern const struct ext_foreign_toplevel_list_v1_listener ihc_ft_ext_list_listener;
extern const struct ext_idle_notification_v1_listener ihc_idle_notif_listener;
extern const struct ext_session_lock_v1_listener ihc_lock_listener;
extern const struct ext_workspace_manager_v1_listener ihc_ws_mgr_listener;
extern const struct wl_callback_listener ihc_surface_frame_done_listener;
extern const struct wl_data_device_listener ihc_native_data_device_events;
extern const struct wl_registry_listener ihc_native_registry_listener;
extern const struct wl_registry_listener ihc_registry_listener;
extern const struct wl_seat_listener ihc_seat_listener;
extern const struct wl_surface_listener ihc_native_membership_listener;
extern const struct wl_surface_listener ihc_window_surface_listener;
extern const struct wp_fractional_scale_v1_listener ihc_native_fractional_listener;
extern const struct xdg_activation_token_v1_listener ihc_act_token_listener;
extern const struct xdg_popup_listener ihc_popup_listener;
extern const struct xdg_surface_listener ihc_paced_surface_listener;
extern const struct xdg_surface_listener ihc_popup_surface_listener;
extern const struct xdg_surface_listener ihc_surface_listener;
extern const struct xdg_toplevel_listener ihc_paced_toplevel_listener;
extern const struct xdg_toplevel_listener ihc_toplevel_listener;
extern const struct xdg_wm_base_listener ihc_wm_listener;
extern const struct zwlr_data_control_source_v1_listener ihc_wlr_dc_src_listener;
extern const struct zwlr_foreign_toplevel_manager_v1_listener ihc_ft_wlr_mgr_listener;
extern const struct zwlr_gamma_control_v1_listener ihc_gamma_listener;
extern const struct zwlr_output_configuration_v1_listener ihc_om_cfg_listener;
extern const struct zwlr_output_manager_v1_listener ihc_om_mgr_listener;
extern const struct zwlr_output_power_v1_listener ihc_power_listener;
extern const struct zwlr_screencopy_frame_v1_listener ihc_sc_frame_listener;
extern const struct zwp_input_method_keyboard_grab_v2_listener ihc_im_grab_listener;
extern const struct zwp_input_method_v2_listener ihc_im_listener;
extern const struct zwp_primary_selection_device_v1_listener ihc_native_primary_events;
extern const struct zwp_text_input_v3_listener ihc_ti_listener;
extern const struct zxdg_output_v1_listener ihc_xdg_out_listener;
extern const struct zxdg_toplevel_decoration_v1_listener ihc_decor_listener;
extern int ihc_surface_frame_done_count;
extern const struct ext_image_copy_capture_session_v1_listener icc_session_listener;
extern const struct ext_image_copy_capture_frame_v1_listener icc_frame_listener;
