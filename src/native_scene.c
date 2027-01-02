/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native_scene_private.h"

struct native_output *tp_ns_find_output(struct tp_native_scene *scene,
	const struct tp_monitor *monitor) {
	struct native_output *output;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->monitor == monitor)
			return output;
	return NULL;
}

struct native_output *tp_ns_find_wire_output(struct tp_native_scene *scene,
	struct tp_wire_output *wire) {
	struct native_output *output;
	if (!wire)
		return NULL;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->wire == wire)
			return output;
	return NULL;
}

void tp_ns_publish_tags(struct tp_native_scene *scene) {
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link)
		tp_wire_desktop_tags(entry->wire,
			tp_desktop_selection(entry->monitor) & TP_TAG_ALL);
}

static bool window_activated(struct tp_native_scene *scene,
	struct surface_tree *tree) {
	return scene->keyboard && tree &&
		(scene->keyboard == tree->surface || scene->keyboard == tree->keyboard_owner);
}

void tp_ns_publish_window(struct tp_native_scene *scene, struct tp_wire_window *window) {
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	const struct tp_wire_window_state *state = tp_wire_window_current(window);
	if (!tree || !state || state->role != TP_WIRE_TOPLEVEL || !state->mapped)
		return;
	struct tp_client *c = tree->client;
	struct native_output *output = c ? tp_ns_find_output(scene, c->mon) : scene->placement;
	tp_wire_desktop_window_state(window, output ? output->wire : NULL,
		c ? c == tp_focused(scene->server) : window_activated(scene, tree),
		c ? c->fullscreen : tree->fullscreen);
}

void tp_ns_publish_desktop_windows(struct tp_native_scene *scene) {
	struct surface_tree *tree;
	tp_list_for_each(tree, &scene->surfaces, link)
		if (tree->window)
			tp_ns_publish_window(scene, tree->window);
}

static void desktop_window_request(struct tp_wire_window *window,
	enum tp_wire_desktop_action action, struct tp_wire_output *output,
	bool enabled, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->locked || s->stopping)
		return;
	struct tp_wire_surface *surface = tp_wire_window_surface(window);
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	if (tree && tree->client) {
		struct tp_client *c = tree->client;
		switch (action) {
		case TP_WIRE_DESKTOP_ACTIVATE:
			if (tp_desktop_reveal(c))
				tp_focus(s, c);
			break;
		case TP_WIRE_DESKTOP_FULLSCREEN: {
			struct native_output *out = tp_ns_find_wire_output(scene, output);
			if (enabled && out)
				tp_client_set_monitor(c, out->monitor, false);
			tp_client_set_fullscreen(c, enabled);
			break;
		}
		case TP_WIRE_DESKTOP_CLOSE:
			tp_client_close(c);
			break;
		}
		tp_ns_publish_window(scene, window);
		return;
	}
	switch (action) {
	case TP_WIRE_DESKTOP_ACTIVATE:
		if (!surface)
			return;
		scene->keyboard = surface;
		tp_ns_keyboard_focus(scene);
		tp_ns_publish_desktop_windows(scene);
		tp_ns_schedule_sync(scene);
		break;
	case TP_WIRE_DESKTOP_FULLSCREEN: {
		struct native_output *out = output ? tp_ns_find_wire_output(scene, output) :
			scene->placement;
		if (tree)
			tree->fullscreen = enabled;
		tp_wire_window_configure(window, &(struct tp_wire_toplevel_configure){
			.width = enabled && out ? out->usable.width : 0,
			.height = enabled && out ? out->usable.height : 0,
			.bounds_width = out ? out->usable.width : 0,
			.bounds_height = out ? out->usable.height : 0,
			.states = enabled ? NATIVE_FULLSCREEN : 0,
			.floating = !enabled,
		});
		tp_wire_desktop_window_state(window, out ? out->wire : NULL,
			window_activated(scene, tree), enabled);
		tp_ns_schedule_sync(scene);
		break;
	}
	case TP_WIRE_DESKTOP_CLOSE:
		tp_wire_window_close(window);
		break;
	}
}

static void desktop_workspace_commit(const struct tp_wire_workspace_request *requests,
	size_t n, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->locked || s->stopping)
		return;
	for (size_t i = 0; i < n; i++) {
		struct native_output *out = tp_ns_find_wire_output(scene, requests[i].output);
		if (!out || !requests[i].tag)
			continue;
		if (!requests[i].activate) {
			tp_tags_t cur = tp_desktop_selection(out->monitor);
			if ((cur & tp_tag_mask(requests[i].tag)) == 0)
				continue;
		}
		tp_desktop_tag(out->monitor, requests[i].tag, !requests[i].activate);
	}
	tp_ns_publish_tags(scene);
}

void tp_ns_preferred(struct tp_wire_surface *surface, float scale, uint32_t transform) {
	tp_wire_surface_preferred(surface, (int32_t)ceilf(scale), transform,
		(uint32_t)lroundf(scale * 120.0f));
}

void tp_ns_output_hint(struct tp_wire_surface *surface, struct native_output *output) {
	if (output)
		tp_ns_preferred(surface, output->monitor->output->scale,
			output->monitor->output->transform);
}

void tp_ns_finish_frame(struct native_output *output,
	const struct tp_wire_presented *completion) {
	while (output->samples) {
		struct tp_wire_presentation *sample = output->samples;
		output->samples = sample->next;
		struct tp_wire_presented result;
		if (completion) {
			result = *completion;
			if (!sample->direct)
				result.flags &= ~TP_HW_OUTPUT_PRESENT_ZERO_COPY;
		}
		tp_wire_presentation_finish(sample, completion ? &result : NULL,
			output->wire);
	}
	output->lock_token = 0;
	output->submitting = false;
}

static bool lock_allowed(void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->stopping || (s->locked && !s->native_lock))
		return false;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link)
		if (!m->disabled && m->output->enabled && !tp_ns_find_output(scene, m))
			return false;
	return true;
}

static bool lock_ready(void *data) {
	struct tp_native_scene *scene = data;
	return !scene->outputs_dirty && !scene->syncing_outputs && lock_allowed(scene);
}

static void lock_changed(bool locked, void *data) {
	struct tp_native_scene *scene = data;
	tp_session_lock_set_native(scene->server, locked);
}

static void lock_frame_needed(struct tp_wire_output *wire, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *output = tp_ns_find_wire_output(scene, wire);
	if (output)
		tp_scene_damage_output(output->monitor);
	/* A freshly created wire output schedules after it is linked below. */
}

void tp_ns_lock_surface_changed(struct tp_wire_output *wire,
	struct tp_wire_surface *surface, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *output = tp_ns_find_wire_output(scene, wire);
	if (!output)
		return;
	if (output->lock_surface && output->lock_surface != surface) {
		if (scene->lock_keyboard == output->lock_surface)
			scene->lock_keyboard = NULL;
		tp_ns_detach(output->lock_surface, scene);
	}
	output->lock_surface = surface;
	if (surface) {
		struct tp_rect area = output->monitor->area;
		struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
		if (tree) {
			tree->keyboard_owner = surface;
			tp_ns_place_role(scene, surface, scene->layers[TP_LAYER_LOCK], area.x, area.y,
				0, 0, output->monitor->output->enabled);
		}
	}
	tp_ns_schedule_sync(scene);
}

static void idle_inhibited_changed(bool inhibited, void *data) {
	struct tp_native_scene *scene = data;
	scene->server->native_idle_inhibited = inhibited;
	if (!scene->finishing && !scene->server->stopping)
		tp_idle_update_inhibit(scene->server);
}

void tp_native_idle_external(struct tp_server *s, bool inhibited) {
	if (s->native_scene)
		tp_wire_idle_external_inhibited(s->native_scene->display, inhibited);
}

void tp_native_idle_activity(struct tp_server *s) {
	if (s->native_scene)
		tp_wire_idle_activity(s->native_scene->display);
}

bool tp_native_shortcuts_inhibited(const struct tp_server *s) {
	return s->native_scene && s->native_scene->owns_keyboard &&
		tp_wire_shortcuts_inhibited(s->native_scene->display);
}

/* The window that asked keeps Meta-drag and Meta-wheel while the pointer is
 * over it. A bar or panel above it, and every other window, do not. */
bool tp_native_mouse_inhibited(struct tp_server *s) {
	if (!tp_native_shortcuts_inhibited(s) || tp_native_layer_at(s))
		return false;
	struct tp_hw_surface *surface = NULL;
	struct tp_client *c =
		tp_client_at(s, s->cursor->x, s->cursor->y, &surface, NULL, NULL);
	return c && tp_wire_shortcuts_inhibited_by(s->native_scene->display,
		tp_client_wire_surface(c));
}

bool tp_native_locker_running(const struct tp_server *s) {
	return s->native_scene && tp_wire_display_has_locker(s->native_scene->display);
}

void tp_native_drop_locker(struct tp_server *s) {
	if (s->native_scene)
		tp_wire_display_drop_locker(s->native_scene->display);
}

bool tp_native_lock_has_owner(const struct tp_server *s) {
	return s->native_scene && tp_wire_lock_has_owner(s->native_scene->display);
}

size_t tp_native_lock_surface_count(const struct tp_server *s) {
	if (!s->native_scene)
		return 0;
	size_t count = 0;
	struct native_output *output;
	tp_list_for_each(output, &s->native_scene->outputs, link)
		if (output->lock_surface && output->monitor->output->enabled)
			count++;
	return count;
}

static void sync_scene(void *data) {
	struct tp_native_scene *scene = data;
	if (scene->outputs_dirty) {
		scene->outputs_dirty = false;
		scene->syncing_outputs = true;
		bool ok = tp_ns_sync_outputs(scene);
		scene->syncing_outputs = false;
		if (ok)
			tp_wire_lock_maybe_ack(scene->display);
		else
			tam_log_error("native scene: cannot publish output state");
	}
	tp_ns_select_layer_output(scene);
	struct surface_tree *tree;
	tp_list_for_each(tree, &scene->surfaces, link)
		tp_ns_sync_membership(scene, tree);
	tp_ns_keyboard_focus(scene);
	if (scene->ime_focus)
		tp_ns_update_ime_geometry(scene, scene->ime_focus);
	tp_pointer_refocus_now(scene->server);
	tp_wire_seat_pointer_frame(scene->seat);
}

void tp_ns_schedule_sync(struct tp_native_scene *scene) {
	if (!scene->finishing && tam_loop_defer(scene->server->event_loop, sync_scene, scene) < 0)
		tam_log_error("native scene: cannot schedule scene update");
}

void tp_native_outputs_changed(struct tp_server *server) {
	if (server->native_scene) {
		server->native_scene->outputs_dirty = true;
		tp_ns_schedule_sync(server->native_scene);
	}
}

void tp_native_output_removed(struct tp_monitor *monitor) {
	struct tp_native_scene *scene = monitor->server->native_scene;
	if (!scene)
		return;
	struct native_output *entry = tp_ns_find_output(scene, monitor);
	tp_native_outputs_changed(monitor->server);
	if (entry)
		tp_ns_remove_output(scene, entry);
}

void tp_native_tags_changed(struct tp_server *server) {
	if (server->native_scene)
		tp_ns_publish_tags(server->native_scene);
}

void tp_server_finish_native_scene(struct tp_server *server) {
	struct tp_native_scene *scene = server->native_scene;
	if (!scene)
		return;
	scene->finishing = true;
	tam_loop_defer_cancel(server->event_loop, sync_scene, scene);
	/* A physical release can arrive after the private display is gone. */
	if (scene->seat && server->kb_group) {
		struct tp_hw_keyboard *kb = &server->kb_group->keyboard;
		for (size_t i = 0; i < kb->num_keycodes; i++) {
			uint32_t key = kb->keycodes[i];
			if (tp_wire_seat_ime_owns_key(scene->seat, key))
				server->kb_consumed_keys[key / 64] |= UINT64_C(1) << (key % 64);
		}
		tp_wire_seat_set_ime_routing(scene->seat, false);
	}
	server->native_scene = NULL;
	struct native_output *output;
	tp_list_for_each(output, &scene->outputs, link)
		tp_ns_finish_frame(output, NULL);
	tp_wire_display_destroy(scene->display);
	server->native_idle_inhibited = false;
	if (!server->stopping)
		tp_idle_update_inhibit(server);
	if (scene->owns_keyboard && !server->stopping && !server->locked)
		tp_focus_refresh(server);
	struct native_output *entry, *next;
	tp_list_for_each_safe(entry, next, &scene->outputs, link) {
		tp_list_remove(&entry->link);
		free(entry);
	}
	for (int i = 0; i < TP_LAYER_COUNT; i++)
		tp_scene_node_destroy(scene->layers[i]);
	tp_scene_node_destroy(scene->ime_overlay);
	tp_scene_node_destroy(scene->drag_overlay);
	tp_scene_node_destroy(scene->parking);
	free(scene->formats);
	free(scene);
}

bool tp_server_adopt_native_scene(struct tp_server *server, int fd) {
	return tp_server_adopt_native_peer(server, fd, 0);
}

static bool start_native_scene(struct tp_server *server) {
	if (server->native_scene)
		return true;
	struct tp_native_scene *scene = calloc(1, sizeof(*scene));
	if (!scene)
		return false;
	server->native_scene = scene;
	scene->server = server;
	tp_list_init(&scene->outputs);
	tp_list_init(&scene->surfaces);
	if (!tp_ns_collect_dmabuf_formats(scene))
		goto fail_scene;
	const enum tp_layer layers[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TILE, TP_LAYER_TOP, TP_LAYER_OVERLAY,
		TP_LAYER_LOCK,
	};
	for (size_t i = 0; i < sizeof(layers) / sizeof(layers[0]); i++) {
		scene->layers[layers[i]] = tp_scene_tree_anchor(server, layers[i], TP_SCENE_ANCHOR_AFTER);
		if (!scene->layers[layers[i]])
			goto fail_scene;
	}
	/* Keep parked textures associated with the compositor's renderer
	 * generation so teardown handles a renderer reset while hidden. */
	scene->parking = tp_scene_tree_anchor(server, TP_LAYER_TILE, TP_SCENE_ANCHOR_BEFORE);
	if (!scene->parking)
		goto fail_scene;
	tp_scene_node_set_enabled(scene->parking, false);
	scene->drag_overlay = tp_scene_tree_anchor(server, TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	scene->ime_overlay = tp_scene_tree_anchor(server, TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	if (!scene->drag_overlay || !scene->ime_overlay)
		goto fail_scene;
	tp_scene_node_set_input_enabled(scene->drag_overlay, false);
	scene->display = tp_wire_display_create(server->event_loop);
	if (scene->display && server->native_public)
		tp_wire_display_on_connect(scene->display, tp_ns_client_connected, server);
	struct tp_wire_surface_options surface_opts = {
		.committed = tp_ns_surface_committed, .destroyed = tp_ns_surface_destroyed,
		.subsurface_detached = tp_ns_detach, .data = scene,
	};
	if (scene->format_count) {
		surface_opts.device = scene->device;
		surface_opts.formats = scene->formats;
		surface_opts.format_count = scene->format_count;
		surface_opts.importable = tp_ns_dmabuf_importable;
	}
	if (!scene->display ||
		!tp_wire_surface_enable(scene->display, &surface_opts) ||
		!tp_wire_shell_enable(scene->display, &(struct tp_wire_shell_options){
			.initial = tp_ns_window_initial, .configured = tp_ns_window_configured, .changed = tp_ns_window_changed,
			.request = tp_ns_window_request, .activate = tp_ns_window_activate,
			.launched = tp_ns_window_launched,
			.destroyed = tp_ns_window_destroyed, .grab_changed = tp_ns_grab_changed, .data = scene,
		}) ||
		!tp_wire_layer_enable(scene->display, &(struct tp_wire_layer_options){
			.created = tp_ns_layer_created, .changed = tp_ns_layer_changed, .destroyed = tp_ns_layer_destroyed,
			.usable = tp_ns_layer_usable, .focus_changed = tp_ns_layer_focus_changed,
			.yielded = tp_ns_layer_yielded, .data = scene,
		}) ||
		!tp_wire_desktop_enable(scene->display, &(struct tp_wire_desktop_options){
			.window_request = desktop_window_request,
			.workspace_commit = desktop_workspace_commit, .data = scene,
		}) ||
		!tp_wire_output_control_init(scene->display, &(struct tp_wire_output_control_options){
			.configure = tp_ns_control_configure, .set_power = tp_ns_control_set_power,
			.set_gamma = tp_ns_control_set_gamma, .data = scene,
		}))
		goto fail_scene;
	scene->seat = tp_wire_seat_enable(scene->display, &(struct tp_wire_seat_options){
		.name = "seat0", .cursor = tp_ns_update_cursor, .warp = tp_ns_warp_pointer,
		.data = scene,
	});
	if (!scene->seat)
		goto fail_scene;
	tp_wire_seat_set_ime_routing(scene->seat, false);
	if (!tp_wire_seat_keymap(scene->seat, &server->tam_keymap,
			server->settings.repeat_rate, server->settings.repeat_delay) ||
		!tp_wire_data_enable(scene->display, &(struct tp_wire_data_options){
			.allow_drag = tp_ns_allow_drag, .icon = tp_ns_drag_icon_changed,
			.drag_changed = tp_ns_drag_changed, .data = scene,
		}) ||
		!tp_wire_lock_idle_enable(scene->display, &(struct tp_wire_lock_idle_options){
			.lock_allowed = lock_allowed, .lock_ready = lock_ready, .lock_changed = lock_changed,
			.lock_frame_needed = lock_frame_needed, .lock_surface_changed = tp_ns_lock_surface_changed,
			.idle_inhibited_changed = idle_inhibited_changed, .data = scene,
		}) ||
		!tp_wire_capture_enable(scene->display, &(struct tp_wire_capture_options){
			.data = scene, .device = scene->device, .formats = scene->formats,
			.format_count = scene->format_count, .request = tp_native_capture_request,
		}) ||
		!tp_wire_ime_enable(scene->display, &(struct tp_wire_ime_options){
			.popup = tp_ns_ime_popup_changed, .data = scene,
		}) || !tp_ns_sync_outputs(scene))
		goto fail_scene;
	tp_wire_shell_locked(scene->display, server->locked);
	tp_ns_select_layer_output(scene);
	tp_input_update_caps(server);
	if (server->kb_group) {
		struct tp_hw_keyboard *keyboard = &server->kb_group->keyboard;
		tp_native_modifiers(server, &keyboard->modifiers);
		uint32_t time = (uint32_t)tam_monotonic_ms();
		for (size_t i = 0; i < keyboard->num_keycodes; i++)
			if (!tp_keyboard_key_consumed(server, keyboard->keycodes[i]))
				tp_wire_seat_key(scene->seat, time, keyboard->keycodes[i], true);
	}
	tp_idle_update_inhibit(server);
	return true;

fail_scene:
	tp_server_finish_native_scene(server);
	return false;
}

const char *tp_server_listen_native(struct tp_server *server) {
	if (!start_native_scene(server))
		return NULL;
	return tp_wire_display_listen(server->native_scene->display, NULL);
}

bool tp_server_adopt_native_peer(struct tp_server *server, int fd, unsigned roles) {
	if (!server->stopping && (server->native_public ||
		(server->socket && server->backends.len == 1 &&
		 server->backends.entries[0].kind == TP_BACKEND_HEADLESS && server->selmon)) &&
		start_native_scene(server))
		return tp_wire_display_adopt(server->native_scene->display, fd, roles);
	close(fd);
	return false;
}

enum tp_wire_ime_insert_result tp_native_ime_insert(struct tp_server *server,
	const struct tp_client *expected_focus, const char *text, size_t len) {
	if (!server)
		return TP_WIRE_IME_NO_FOCUS;
	if (server->locked)
		return TP_WIRE_IME_LOCKED;
	if (!expected_focus)
		return TP_WIRE_IME_NO_FOCUS;
	if (!server->native_scene || !server->native_scene->display)
		return TP_WIRE_IME_NO_EDITOR;
	const char *app_id = tp_client_app_id(expected_focus);
	bool allow_terminal_multiline = app_id && strcmp(app_id, "tam-last") == 0;
	return tp_wire_ime_insert_ex(server->native_scene->display,
		tp_client_wire_surface(expected_focus), text, len,
		allow_terminal_multiline);
}

bool tp_native_set_clipboard_text(struct tp_server *server,
	const char *text, size_t len) {
	if (!server || server->locked || !server->native_scene ||
		!server->native_scene->display)
		return false;
	return tp_wire_data_set_clipboard_text(server->native_scene->display,
		text, len);
}
