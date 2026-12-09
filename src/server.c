/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/server.h"
#include "tam-pane/allocator.h"
#include "tam-pane/backend.h"
#include "tam-pane/capture.h"
#include "tam-pane/chord_overlay.h"
#include "tam-pane/client.h"
#include "tam-pane/decoration.h"
#include "tam-pane/focus.h"
#include "tam-pane/foreign_toplevel.h"
#include "tam-pane/gamma.h"
#include "tam-pane/headless.h"
#include "tam-pane/nested.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/ipc.h"
#include "tam-pane/layer.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/output_mgmt.h"
#include "tam-pane/output_power.h"
#include "tam-pane/security.h"
#include "tam-pane/session_lock.h"
#include "tam-pane/shortcuts_inhibit.h"
#include "tam-pane/text_input.h"
#include "tam-pane/visuals.h"
#include "tam-pane/workspace.h"
#include "tam-pane/presentation.h"
#include "tam-pane/renderer.h"
#include "tam-pane/scene.h"
#include "tam-pane/scene_node.h"
#include "tam-pane/xcursor.h"
#include "tam-pane/xdg_activation.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <tam.h>
#include <wlr/backend.h>
#include "tam-pane/session.h"
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include "tam-pane/output_layout.h"
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_shell.h>

static void on_renderer_lost(struct wl_listener *l, void *data);

/* The backend renderer/allocator/presentation creation sees: first
 * backend with a DRM fd (KMS on DRM sessions), else the first. */
static struct wlr_backend *primary_backend(struct tp_server *s) {
	return tp_backend_registry_primary_wlr(&s->backends);
}

static void on_renderer_lost_idle(void *data) {
	struct tp_server *s = data;
	s->renderer_lost_idle = NULL;
	if (!s || s->stopping)
		return;

	tam_log_warn("renderer lost (GPU reset); recreating renderer and allocator");

	struct wlr_renderer *renderer = tp_renderer_create(primary_backend(s));
	if (!renderer) {
		tam_log_error("renderer recovery failed: cannot create a new renderer");
		/* The lost listener was removed when the reset fired.
		 * Re-arm it on the old renderer so the next lost
		 * emission (the reset status persists until recreation)
		 * retries recovery instead of never trying again. */
		s->renderer_lost.notify = on_renderer_lost;
		wl_signal_add(&s->renderer->events.lost, &s->renderer_lost);
		return;
	}
	struct wlr_allocator *allocator =
		tp_allocator_create(primary_backend(s), renderer);
	if (!allocator) {
		tam_log_error("renderer recovery failed: cannot create a new allocator");
		wlr_renderer_destroy(renderer);
		s->renderer_lost.notify = on_renderer_lost;
		wl_signal_add(&s->renderer->events.lost, &s->renderer_lost);
		return;
	}

	tp_visuals_reset_renderer(s);

	struct wlr_renderer *old_renderer = s->renderer;
	struct wlr_allocator *old_allocator = s->allocator;

	s->renderer = renderer;
	s->allocator = allocator;
	s->renderer_lost.notify = on_renderer_lost;
	wl_signal_add(&s->renderer->events.lost, &s->renderer_lost);

	if (s->compositor)
		wlr_compositor_set_renderer(s->compositor, s->renderer);

	tp_capture_unfreeze(s);

	struct tp_monitor *m;
	wl_list_for_each(m, &s->monitors, link) {
		if (!m->output)
			continue;
		if (!wlr_output_init_render(m->output, s->allocator, s->renderer)) {
			tam_log_error("output %s: failed to re-initialize rendering after GPU reset",
						  m->output->name ? m->output->name : "?");
			continue;
		}
		/* The new swapchain's buffers hold undefined content, and with no
		 * damage the frame would be skipped and keep the old scanout (B27). */
		tp_scene_damage_output(m);
	}

	tp_xcursor_cache_clear();
	tp_pointer_invalidate_named_cursor(s);

	if (old_allocator)
		wlr_allocator_destroy(old_allocator);
	if (old_renderer)
		wlr_renderer_destroy(old_renderer);

	tp_pointer_refresh_cursor(s);

	s->renderer_recoveries++;
	tam_log_info("renderer recovered (#%u)", s->renderer_recoveries);
}

static void on_renderer_lost(struct wl_listener *l, void *data) {
	(void)data;
	struct tp_server *s = wl_container_of(l, s, renderer_lost);
	if (!s || s->stopping)
		return;
	if (s->renderer_lost.notify) {
		wl_list_remove(&s->renderer_lost.link);
		s->renderer_lost.notify = NULL;
	}
	if (!s->renderer_lost_idle && s->loop)
		s->renderer_lost_idle =
			wl_event_loop_add_idle(s->loop, on_renderer_lost_idle, s);
}

static int on_signal(int signo, void *data) {
	tam_log_info("signal %d: shutting down", signo);
	tp_server_quit(data);
	return 0;
}

static void on_reload_idle(void *data) {
	struct tp_server *s = data;
	s->reload_idle = NULL;
	if (s->stopping)
		return;
	tp_server_reload(s, NULL, 0);
}

static bool session_change_vt(struct tp_server *s, unsigned int vt) {
	return tp_session_change_vt(s->session, vt);
}

static void server_run_action(const struct tp_action *act, void *userdata) {
	tp_action_run(userdata, act);
}

static void server_lock(const char *cmd, void *userdata) {
	tp_session_lock_launch(userdata, cmd);
}

static void server_lock_argv(const char *const argv[], void *userdata) {
	tp_session_lock_launch_argv(userdata, argv);
}

static void server_capture(const char *cmd, void *userdata) {
	tp_capture_launch(userdata, cmd);
}

static void server_capture_argv(const char *const argv[], void *userdata) {
	tp_capture_launch_argv(userdata, argv);
}

static bool server_focused_window(struct tp_lua_window_info *out,
								  void *userdata) {
	struct tp_server *s = userdata;
	struct tp_client *c = tp_focused(s);
	if (!c || !out)
		return false;
	const char *app_id = tp_client_app_id(c);
	const char *title = tp_client_title(c);
	snprintf(out->app_id, sizeof(out->app_id), "%s", app_id ? app_id : "");
	snprintf(out->title, sizeof(out->title), "%s", title ? title : "");
	out->floating = c->floating;
	out->fullscreen = c->fullscreen;
	return true;
}

static bool wlr_backends_requests_drm(const char *val) {
	if (!val || !*val)
		return false;
	const char *p = val;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		if (len == 3 && strncmp(p, "drm", 3) == 0)
			return true;
		if (!comma)
			break;
		p = comma + 1;
	}
	return false;
}

/* Register the session backends (P6 0.7.56): explicit selection only,
 * no autocreate probing. DRM registers KMS + libinput; headless and
 * nested register their single backend. On failure the registry is
 * left empty and any created backend is destroyed here. */
static bool create_backend(struct tp_server *s) {
	const char *choice = getenv("TAM_PANE_BACKEND");
	if (choice && *choice) {
		if (strcmp(choice, "wlroots") == 0) {
			tam_log_error("TAM_PANE_BACKEND=wlroots was retired in P8 K5; "
						  "tam KMS is the only DRM backend");
			return false;
		}
		if (strcmp(choice, "tam") != 0) {
			tam_log_error("unknown TAM_PANE_BACKEND='%s' "
						  "(wlroots DRM backend was retired in P8 K5)",
						  choice);
			return false;
		}
	}

	const char *input_choice = getenv("TAM_PANE_INPUT");
	if (input_choice && *input_choice) {
		if (strcmp(input_choice, "wlr") == 0) {
			tam_log_error("TAM_PANE_INPUT=wlr was retired in P6 0.6.2; "
						  "tam direct libinput is the only DRM input backend");
			return false;
		}
		if (strcmp(input_choice, "tam") != 0) {
			tam_log_error("unknown TAM_PANE_INPUT='%s' "
						  "(wlroots libinput backend was retired in P6 0.6.2)",
						  input_choice);
			return false;
		}
	}

	if (!tp_session_env_valid(NULL))
		return false;
	if (!tp_allocator_env_valid(NULL))
		return false;
	if (!tp_headless_env_valid(NULL))
		return false;
	if (!tp_nested_env_valid(NULL))
		return false;

	const char *wlr_backends = getenv("WLR_BACKENDS");
	if (wlr_backends_requests_drm(wlr_backends)) {
		tam_log_error("WLR_BACKENDS='%s' requests the retired wlroots DRM backend "
					  "(P8 K5); unset WLR_BACKENDS to use tam KMS",
					  wlr_backends);
		return false;
	}

	/* P6 0.7.26: headless sessions always use the own tam backend. */
	if (wlr_backends && strcmp(wlr_backends, "headless") == 0) {
		struct wlr_backend *b = tp_headless_backend_create(s->loop);
		if (!b)
			return false;
		if (!tp_backend_registry_add(&s->backends, b, TP_BACKEND_HEADLESS)) {
			wlr_backend_destroy(b);
			return false;
		}
		return true;
	}

	/* P6 0.7.29: nested Wayland sessions always use the own tam backend. */
	bool nested_wayland =
		(wlr_backends && strcmp(wlr_backends, "wayland") == 0) ||
		((!wlr_backends || !*wlr_backends) && getenv("WAYLAND_DISPLAY"));
	if (nested_wayland) {
		struct wlr_backend *b = tp_nested_backend_create(s->loop);
		if (!b)
			return false;
		if (!tp_backend_registry_add(&s->backends, b, TP_BACKEND_NESTED)) {
			wlr_backend_destroy(b);
			return false;
		}
		return true;
	}

	/* P6 0.7.56: wlr_backend_autocreate is retired. Anything that used
	 * to fall through to probing (other WLR_BACKENDS values, X11 via
	 * DISPLAY) is an explicit error instead of a guessed backend. */
	if ((wlr_backends && *wlr_backends) || getenv("DISPLAY")) {
		tam_log_error("backend autocreate was retired in P6 0.7.56; "
					  "unset WLR_BACKENDS and DISPLAY for tam KMS, or use "
					  "WLR_BACKENDS=headless / WAYLAND_DISPLAY (nested)");
		return false;
	}

	s->session = tp_session_create(s->loop);
	if (!s->session) {
		tam_log_error("tam backend: cannot create session");
		return false;
	}
	int drm_fd = -1;
	int ngpus = tp_session_find_gpu(s->session, &drm_fd);
	if (ngpus <= 0 || drm_fd < 0) {
		tp_session_destroy(s->session);
		s->session = NULL;
		return false;
	}

	struct wlr_backend *kms = tp_kms_backend_create(s->loop, s->session, drm_fd);
	if (!kms) {
		tp_session_close_file(s->session, drm_fd);
		tp_session_destroy(s->session);
		s->session = NULL;
		return false;
	}
	struct wlr_backend *input = tp_input_backend_create(s->loop, s->session);
	bool kms_added = tp_backend_registry_add(&s->backends, kms, TP_BACKEND_KMS);
	bool input_added = kms_added && input &&
		tp_backend_registry_add(&s->backends, input, TP_BACKEND_INPUT);
	if (!input_added) {
		tam_log_error("tam backend: cannot register KMS + input backends");
		if (input && !input_added)
			wlr_backend_destroy(input);
		if (!kms_added)
			wlr_backend_destroy(kms);
		tp_backend_registry_destroy(&s->backends);
		tp_session_destroy(s->session);
		s->session = NULL;
		return false;
	}
	tam_log_info("backend: tam KMS + tam libinput (%s session)",
		tp_session_is_tam(s->session) ? "tam" : "wlr");
	return true;
}

bool tp_server_init(struct tp_server *s) {
	tp_backend_registry_init(&s->backends);
	wl_list_init(&s->monitors);
	wl_list_init(&s->parked_monitors);
	tp_scene_slots_init(s);
	for (int i = 0; i < TP_LAYER_COUNT; i++)
		s->layer_enabled[i] = true;
	wl_list_init(&s->clients);
	wl_list_init(&s->presentations);
	wl_list_init(&s->focus_stack);
	wl_list_init(&s->keyboards);
	wl_list_init(&s->input_devices);
	tp_desktop_init(s);
	tp_events_init(s);
	tp_gamma_init(s);
	if (!tp_visuals_init(s)) {
		tam_log_error("cannot allocate visuals state");
		return false;
	}
	tp_chord_init(&s->chord);
	tp_chord_configure(&s->chord, s->settings.chord_enabled,
					   s->settings.chord_key, s->settings.chord_secondary_key,
					   s->settings.chord_cancel_key);

	if (!s->lua)
		s->lua = tp_lua_create();
	if (s->lua) {
		tp_lua_set_action_fn(s->lua, server_run_action, s);
		tp_lua_set_lock_fn(s->lua, server_lock, s);
		tp_lua_set_lock_argv_fn(s->lua, server_lock_argv, s);
		tp_lua_set_capture_fn(s->lua, server_capture, s);
		tp_lua_set_capture_argv_fn(s->lua, server_capture_argv, s);
		tp_lua_set_focused_fn(s->lua, server_focused_window, s);
	}

	s->display = wl_display_create();
	if (!s->display) {
		tam_log_error("cannot create the Wayland display");
		return false;
	}
	s->loop = wl_display_get_event_loop(s->display);
	s->sigterm = wl_event_loop_add_signal(s->loop, SIGTERM, on_signal, s);
	s->sigint = wl_event_loop_add_signal(s->loop, SIGINT, on_signal, s);
	s->sighup = wl_event_loop_add_signal(s->loop, SIGHUP, on_signal, s);

	if (!create_backend(s)) {
		tam_log_error("cannot create a backend");
		return false;
	}
	if (s->session)
		s->change_vt = session_change_vt;
	s->renderer = tp_renderer_create(primary_backend(s));
	if (!s->renderer) {
		tam_log_error("cannot create a renderer");
		return false;
	}
	s->renderer_lost.notify = on_renderer_lost;
	wl_signal_add(&s->renderer->events.lost, &s->renderer_lost);
	wlr_renderer_init_wl_display(s->renderer, s->display);
	s->allocator = tp_allocator_create(primary_backend(s), s->renderer);
	if (!s->allocator) {
		tam_log_error("cannot create an allocator");
		return false;
	}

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
	wlr_presentation_create(s->display, primary_backend(s), 2);

	if (!tp_scene_env_valid(NULL))
		return false;
	if (!tp_scene_nodes_env_valid(NULL))
		return false;
	tp_scene_node_set_damager(tp_scene_damage_layout_box);
	tam_log_info("scene: tam (render list)");
	tam_log_info("nodes: tam (freeze, lock, chrome, live clients)");
	s->output_layout = tp_output_layout_create(s->display);
	if (!s->output_layout) {
		tam_log_error("cannot create output layout");
		return false;
	}
	s->xdg_shell = wlr_xdg_shell_create(s->display, 6);
	s->layer_shell = wlr_layer_shell_v1_create(s->display, 4);
	if (!s->xdg_shell || !s->layer_shell) {
		tam_log_error("cannot create xdg-shell or layer-shell");
		return false;
	}
	if (!tp_security_init(s) || !tp_foreign_toplevel_init(s) ||
		!tp_workspace_init(s) || !tp_session_lock_init(s) ||
		!tp_idle_init(s) || !tp_output_power_init(s) || !tp_capture_init(s) ||
		!tp_output_mgmt_init(s) || !tp_xdg_activation_init(s) ||
		!tp_decoration_init(s))
		return false;

	tp_monitors_init(s);
	tp_layers_init(s);
	tp_clients_init(s);
	if (!tp_input_init(s) || !tp_shortcuts_inhibit_init(s) ||
		!tp_pointer_init(s) || !tp_text_input_init(s) ||
		!tp_chord_overlay_init(s))
		return false;
	return true;
}

bool tp_server_start(struct tp_server *s) {
	s->socket = wl_display_add_socket_auto(s->display);
	if (!s->socket) {
		tam_log_error("cannot open a Wayland socket");
		return false;
	}
	if (!tp_backend_registry_start(&s->backends)) {
		tam_log_error("cannot start the backend");
		return false;
	}
	setenv("WAYLAND_DISPLAY", s->socket, 1);
	if (!tp_ipc_start(s)) {
		tam_log_error("cannot start the IPC socket");
		return false;
	}
	tp_idle_reconfigure(s);
	/* Autostart: startup hooks run once, now that spawned programs can
	 * reach this compositor. Reloads replace hooks but never re-send it. */
	tp_events_emit(s, &(struct tp_event){.kind = TP_EVENT_STARTUP});
	return true;
}

/* One pass of event handling longer than this is logged: while it runs no
 * window gets a frame, a buffer back or input (stall evidence, 2026-12-06). */
#define TP_SLOW_DISPATCH_MS 250.0

static double loop_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* wl_display_run(), split so the wait is not counted: flush clients, sleep
 * in poll() until the loop has work, then time one non-blocking dispatch.
 * tp_server_quit() sets quit_requested and its wl_display_terminate()
 * wakes the poll. */
void tp_server_run(struct tp_server *s) {
	struct pollfd pfd = {.fd = wl_event_loop_get_fd(s->loop), .events = POLLIN};
	while (!s->quit_requested) {
		wl_display_flush_clients(s->display);
		if (poll(&pfd, 1, -1) < 0 && errno != EINTR) {
			tam_log_error("main loop: poll failed: %s", strerror(errno));
			break;
		}
		double started = loop_ms();
		wl_event_loop_dispatch(s->loop, 0);
		double took = loop_ms() - started;
		if (took >= TP_SLOW_DISPATCH_MS)
			tam_log_warn("main loop: one pass took %.0f ms", took);
	}
}

void tp_server_quit(struct tp_server *s) {
	s->quit_requested = true;
	wl_display_terminate(s->display);
}

void tp_server_set_config_path(struct tp_server *s, const char *path) {
	if (!s)
		return;
	if (!path || !*path) {
		s->config_path[0] = '\0';
		return;
	}
	snprintf(s->config_path, sizeof(s->config_path), "%s", path);
}

bool tp_server_reload(struct tp_server *s, char *err_buf, size_t err_buf_size) {
	if (!s || s->stopping) {
		if (err_buf && err_buf_size > 0)
			snprintf(err_buf, err_buf_size, "compositor is not running");
		return false;
	}

	char resolved[PATH_MAX];
	const char *path = NULL;
	if (s->config_path[0]) {
		path = s->config_path;
	} else if (tp_lua_default_config_path(resolved, sizeof(resolved))) {
		path = resolved;
	} else {
		const char *msg = "cannot determine config path (HOME/XDG_CONFIG_HOME unset)";
		if (err_buf && err_buf_size > 0)
			snprintf(err_buf, err_buf_size, "%s", msg);
		tam_log_error("reload failed: %s (keeping previous configuration)", msg);
		return false;
	}

	struct tp_settings prev = s->settings;
	char local_err[512] = {0};
	if (!tp_lua_reload_file(&s->lua, path, &s->settings, local_err,
							sizeof(local_err))) {
		if (err_buf && err_buf_size > 0)
			snprintf(err_buf, err_buf_size, "%s", local_err);
		tam_log_error("reload failed (%s): %s (keeping previous configuration)",
					  path, local_err[0] ? local_err : "unknown error");
		return false;
	}

	tp_keyboard_cancel_pending_releases(s);
	tp_idle_reconfigure(s);
	tp_monitors_apply_settings(s);
	tp_monitors_apply_config(s);
	tp_chord_configure(&s->chord, s->settings.chord_enabled,
					   s->settings.chord_key, s->settings.chord_secondary_key,
					   s->settings.chord_cancel_key);
	tp_chord_overlay_update(s);
	if (prev.repeat_rate != s->settings.repeat_rate ||
		prev.repeat_delay != s->settings.repeat_delay ||
		strcmp(prev.kb_layout, s->settings.kb_layout) != 0 ||
		strcmp(prev.kb_variant, s->settings.kb_variant) != 0 ||
		strcmp(prev.kb_model, s->settings.kb_model) != 0 ||
		strcmp(prev.kb_options, s->settings.kb_options) != 0 ||
		strcmp(prev.kb_rules, s->settings.kb_rules) != 0) {
		tp_keyboards_apply_settings(s);
	}
	if (prev.cursor_size != s->settings.cursor_size ||
		strcmp(prev.cursor_theme, s->settings.cursor_theme) != 0) {
		tp_pointer_apply_settings(s);
	}
	tp_arrange_all(s);
	if (prev.corner_radius != s->settings.corner_radius ||
		prev.shadow_enabled != s->settings.shadow_enabled ||
		prev.shadow_radius != s->settings.shadow_radius ||
		prev.shadow_offset_x != s->settings.shadow_offset_x ||
		prev.shadow_offset_y != s->settings.shadow_offset_y ||
		memcmp(prev.shadow_color, s->settings.shadow_color,
			   sizeof(prev.shadow_color)) != 0 ||
		memcmp(prev.shadow_inactive_color, s->settings.shadow_inactive_color,
			   sizeof(prev.shadow_inactive_color)) != 0 ||
		prev.blur_enabled != s->settings.blur_enabled ||
		prev.blur_radius != s->settings.blur_radius ||
		prev.blur_passes != s->settings.blur_passes ||
		prev.blur_panels != s->settings.blur_panels ||
		prev.animations_enabled != s->settings.animations_enabled ||
		prev.animations_on_battery != s->settings.animations_on_battery ||
		prev.animation_duration_ms != s->settings.animation_duration_ms ||
		prev.animation_curve != s->settings.animation_curve) {
		tp_visuals_on_config_reload(s);
	}
	tp_events_emit_config_reload(s);

	tam_log_info("reloaded config: %s", path);
	return true;
}

void tp_server_request_reload(struct tp_server *s) {
	if (!s || s->stopping || !s->loop || s->reload_idle)
		return;
	s->reload_idle = wl_event_loop_add_idle(s->loop, on_reload_idle, s);
}

/*
 * wlroots asserts that nobody still listens to an object it destroys, so
 * every module removes its listeners first, then objects go in reverse
 * order of creation.
 */
void tp_server_finish(struct tp_server *s) {
	if (!s->display) {
		tp_chord_finish(&s->chord);
		tp_visuals_finish(s);
		tp_lua_destroy(s->lua);
		s->lua = NULL;
		return;
	}
	s->stopping = true;
	tp_arrange_finish(s);
	tp_presentations_finish(s);
	if (s->reload_idle) {
		wl_event_source_remove(s->reload_idle);
		s->reload_idle = NULL;
	}
	if (s->renderer_lost_idle) {
		wl_event_source_remove(s->renderer_lost_idle);
		s->renderer_lost_idle = NULL;
	}
	tp_ipc_finish(s);
	tp_events_finish(s);
	wl_display_destroy_clients(s->display);

	tp_chord_overlay_finish(s);
	tp_chord_finish(&s->chord);
	tp_text_input_finish(s);
	tp_pointer_finish(s);
	tp_shortcuts_inhibit_finish(s);
	tp_input_finish(s);
	tp_clients_finish(s);
	tp_layers_finish(s);
	tp_monitors_finish(s);
	tp_decoration_finish(s);
	tp_xdg_activation_finish(s);
	tp_output_mgmt_finish(s);
	tp_capture_unfreeze(s);
	tp_gamma_finish(s);
	tp_output_power_finish(s);
	tp_idle_finish(s);
	tp_session_lock_finish(s);
	tp_workspace_finish(s);
	tp_foreign_toplevel_finish(s);
	tp_security_finish(s);

	tp_backend_registry_destroy(&s->backends); /* outputs and devices go here */
	tp_keyboards_finish(s);
	tp_input_devices_finish(s);
	if (s->sigterm)
		wl_event_source_remove(s->sigterm);
	if (s->sigint)
		wl_event_source_remove(s->sigint);
	if (s->sighup)
		wl_event_source_remove(s->sighup);

	/* Globals (shell, seat, layout, compositor) go with the display; the
	 * allocator and renderer outlive everything that used them. */
	wl_display_destroy(s->display);
	s->display = NULL;
	if (s->renderer_lost.notify) {
		wl_list_remove(&s->renderer_lost.link);
		s->renderer_lost.notify = NULL;
	}
	tp_xcursor_cache_clear();
	tp_visuals_finish(s);
	if (s->allocator)
		wlr_allocator_destroy(s->allocator);
	if (s->renderer)
		wlr_renderer_destroy(s->renderer);
	if (s->session) {
		tp_session_destroy(s->session);
		s->session = NULL;
	}
	tp_lua_destroy(s->lua);
	s->lua = NULL;
}
