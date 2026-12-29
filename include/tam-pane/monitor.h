/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TAM_PANE_MONITOR_H
#define TAM_PANE_MONITOR_H

#include "tam-pane/geom.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/tags.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "tam-pane/platform/native.h"

struct tp_server;
struct tp_client;
struct tp_color_transform;
struct tp_monitor_workspaces;
struct tp_monitor_wallpaper;
struct tp_hw_output;

struct tp_monitor {
	struct tp_list link; /* tp_server.monitors */
	struct tp_server *server;
	struct tp_hw_output *output;
	struct tp_scene_output_state *scene_output; /* lazy, detached before output removal */
	struct tp_rect area;   /* the whole output, layout coordinates */
	struct tp_rect usable; /* area minus panels' exclusive zones */
	struct tp_list layers; /* tp_layer_surface.link */
	struct tp_tagview view;
	struct tp_tagview independent_view;
	unsigned int desktop_index;
	struct tp_client *focus[TP_TAG_SLOTS]; /* slot 0: combined views */
	struct tp_layout layouts[TP_TAG_SLOTS]; /* see tp_tags_slot() */
	struct tp_listener frame;
	struct tp_listener request_state;
	struct tp_listener commit; /* logs each modeset */
	struct tp_listener present; /* times commit -> light (stall evidence) */
	struct tp_listener destroy;
	/* Stall evidence: monotonic ms of the oldest committed frame not yet
	 * presented (0 when none), and when a failed commit was last logged. */
	double frame_commit_ms;
	double commit_fail_logged_ms;
	unsigned int commit_fail_count;
	/* Nested Wayland output: native fractional scale on the host
	 * surface. The wire objects live in the nested backend
	 * (0.7.55); the monitor keeps only the negotiated values. */
	float host_scale;
	int32_t host_w, host_h;
	struct tp_monitor_workspaces *workspaces;
	struct tp_monitor_wallpaper *wallpaper;
	bool disabled; /* logically disabled (clamshell / tp.monitor disabled) */
	bool idle_powered_off; /* DPMS off owned by the compositor idle timer */
	bool arrange_dirty;
	uint64_t arrange_count;
	uint64_t gamma_serial;
	/* Private-display client gamma LUT (0.8.20). Prefers over public
	 * wlr_gamma_control_v1 and night-light when set. */
	struct tp_color_transform *native_client_gamma;
	bool gamma_dirty;
};

/* What a removed monitor was showing, kept by output name so the same
 * output picks up where it left off when it returns, as after a suspend
 * that drops and re-adds a display. The layouts still hold the windows
 * that were tiled there; those windows are on another monitor meanwhile,
 * and tp_monitors_forget_parked drops one that closes or is moved for good. */
struct tp_parked_monitor {
	struct tp_list link; /* tp_server.parked_monitors */
	char *name;
	bool idle_was_dark; /* already dark before the idle blank */
	struct tp_tagview view, independent_view;
	struct tp_layout layouts[TP_TAG_SLOTS];
};

/* At most this many removed monitors are remembered; the oldest goes. */
#define TP_PARKED_MONITORS_MAX 8

void tp_monitors_init(struct tp_server *s);
void tp_monitors_finish(struct tp_server *s);
void tp_monitor_schedule_frame(struct tp_monitor *monitor);

/* The monitor under a layout point, or NULL. */
struct tp_monitor *tp_monitor_at(struct tp_server *s, double x, double y);

/* The connected monitor with output->name matching `name`, or NULL. */
struct tp_monitor *tp_monitor_by_name(struct tp_server *s, const char *name);

/* The next (dir > 0) or previous monitor from s->selmon, or NULL if < 2. */
struct tp_monitor *tp_monitor_cycle(struct tp_server *s, int dir);

/* The adjacent monitor in `dir` from `m`, or NULL. */
struct tp_monitor *tp_monitor_in_dir(struct tp_server *s, struct tp_monitor *m,
									 enum tp_dir dir);

/* Select `m`, move the pointer onto it if needed, and refresh focus. */
void tp_monitor_focus(struct tp_server *s, struct tp_monitor *m);

/* The layout for the monitor's current view. */
struct tp_layout *tp_monitor_layout(struct tp_monitor *m);

/* The remembered state of the removed output `name`, or NULL. */
struct tp_parked_monitor *tp_monitor_parked_find(struct tp_server *s,
												 const char *name);

/* Drop a window from every remembered monitor's layouts. */
void tp_monitors_forget_parked(struct tp_server *s, struct tp_client *c);

/* Drop a window from every layout slot on the monitor. */
void tp_monitor_forget(struct tp_monitor *m, struct tp_client *c);

/* Propagate live layout settings to every connected monitor's layout slots. */
void tp_monitors_apply_settings(struct tp_server *s);

/* Apply staged tp.monitor rules to all connected monitors (on reload). */
void tp_monitors_apply_config(struct tp_server *s);

/* Change a connected, powered-on monitor's mode (NULL or "focused" =
 * s->selmon). refresh_mhz 0 takes the highest refresh for that size; else
 * the output's own mode within 10 mHz of it. An output with no fixed modes
 * (headless, nested) gets a custom mode. True only when the commit went
 * through, which on DRM is a full modeset; on failure, err says why. */
bool tp_monitor_set_mode(struct tp_server *s, const char *name, int32_t w,
						 int32_t h, int32_t refresh_mhz, char *err,
						 size_t err_size);

/* Change scale on a connected monitor (NULL or "focused" = s->selmon). */
bool tp_monitor_set_scale(struct tp_server *s, const char *name, float scale);

/* Logically enable or disable a connected monitor (clamshell / laptop display).
 * Disabling removes the output from the layout and displaces its windows to an
 * enabled heir; enabling restores it and reclaims displaced windows. */
bool tp_monitor_set_enabled(struct tp_server *s, const char *name, bool enabled,
							char *err, size_t err_size);

/* Reconcile logical monitor state after an already committed output change. */
void tp_monitor_output_management_state(struct tp_server *s,
										struct tp_monitor *m, bool enabled);

#endif
