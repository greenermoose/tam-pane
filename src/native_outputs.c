/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native_scene_private.h"

void tp_ns_layer_created(struct tp_wire_layer *layer, void *data) {
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
		if (entry->wire == state->output) {
			tp_ns_output_hint(tp_wire_layer_surface(layer), entry);
			break;
		}
	}
}

void tp_ns_layer_changed(struct tp_wire_layer *layer, void *data) {
	static const enum tp_layer scene_layer[] = {
		TP_LAYER_BACKGROUND, TP_LAYER_BOTTOM, TP_LAYER_TOP, TP_LAYER_OVERLAY,
	};
	struct tp_native_scene *scene = data;
	const struct tp_wire_layer_state *state = tp_wire_layer_current(layer);
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	tp_pointer_cancel_bar(scene->server, surface);
	struct surface_tree *tree = tp_ns_surface_tree(scene, surface);
	if (tree)
		tree->keyboard_owner = surface;
	tp_ns_place_role(scene, surface, scene->layers[scene_layer[state->layer]],
		state->box.x, state->box.y, 0, 0, state->mapped && state->visible);
}

void tp_ns_layer_destroyed(struct tp_wire_layer *layer, void *data) {
	struct tp_wire_surface *surface = tp_wire_layer_surface(layer);
	struct tp_native_scene *scene = data;
	tp_pointer_cancel_bar(scene->server, surface);
	tp_ns_detach(surface, data);
	struct surface_tree *tree = tp_wire_surface_data(surface);
	if (tree)
		tp_ns_update_buffer(tree, surface);
}

void tp_ns_layer_usable(struct tp_wire_output *output,
	const struct tp_wire_shell_box *box, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link) {
		if (entry->wire != output)
			continue;
		bool changed = !entry->reserved || memcmp(box, &entry->usable, sizeof(*box));
		entry->usable = *box;
		entry->reserved = true;
		if (scene->server->native_public && changed) {
			tp_layers_arrange(entry->monitor);
			tp_arrange(entry->monitor);
		}
		if (entry == scene->placement)
			tp_scene_node_set_position(scene->layers[TP_LAYER_TILE],
				box->x, box->y, NULL, NULL);
		break;
	}
	tp_ns_schedule_sync(scene);
}

bool tp_native_layer_usable(const struct tp_monitor *monitor, struct tp_rect *box) {
	struct tp_native_scene *scene = monitor->server->native_scene;
	struct native_output *entry = scene ? tp_ns_find_output(scene, (struct tp_monitor *)monitor) : NULL;
	if (!entry || !entry->reserved)
		return false;
	*box = (struct tp_rect){entry->usable.x, entry->usable.y,
		entry->usable.width, entry->usable.height};
	return true;
}

void tp_ns_remove_output(struct tp_native_scene *scene, struct native_output *entry) {
	if (scene->placement == entry)
		scene->placement = NULL;
	tp_ns_finish_frame(entry, NULL);
	struct surface_tree *tree, *next;
	tp_list_for_each_safe(tree, next, &entry->frame_waiters, frame_link) {
		tp_list_remove(&tree->frame_link);
		tp_list_init(&tree->frame_link);
	}
	/* Removal frees the capture target, then closes layers on the output.
	 * Closing one under the pointer updates every capture cursor. */
	entry->capture = NULL;
	tp_wire_output_remove(entry->wire);
	tp_list_remove(&entry->link);
	free(entry);
}

static bool fill_output_state(struct tp_hw_output *output,
	const struct tp_wire_output_config *cfg, struct tp_hw_output_state *state) {
	tp_hw_output_state_init(state);
	tp_hw_output_state_set_enabled(state, cfg->enabled);
	if (!cfg->enabled)
		return true;
	if (cfg->mode.key) {
		struct tp_output snap;
		tp_output_snapshot(output, &snap);
		size_t idx = cfg->mode.key - 1;
		if (idx >= snap.modes_len || !snap.modes[idx].wlr)
			return false;
		tp_hw_output_state_set_mode(state, snap.modes[idx].wlr);
	} else {
		tp_hw_output_state_set_custom_mode(state, cfg->mode.width, cfg->mode.height,
			cfg->mode.refresh_mhz);
	}
	tp_hw_output_state_set_scale(state, (float)cfg->scale / 256.0f);
	tp_hw_output_state_set_transform(state, (enum tp_hw_output_transform)cfg->transform);
	tp_hw_output_state_set_adaptive_sync_enabled(state, cfg->adaptive_sync);
	return true;
}

bool tp_ns_control_configure(const struct tp_wire_output_config *configs, size_t n,
	bool test, void *data) {
	struct tp_native_scene *scene = data;
	struct tp_server *s = scene->server;
	if (scene->finishing || s->stopping || n > TP_BACKEND_STATES_MAX)
		return false;
	struct tp_hw_backend_output_state states[TP_BACKEND_STATES_MAX] = {0};
	size_t states_len = 0;
	for (size_t i = 0; i < n; i++) {
		struct native_output *entry = tp_ns_find_wire_output(scene, configs[i].output);
		if (!entry || !entry->monitor || !entry->monitor->output)
			goto fail;
		if (!fill_output_state(entry->monitor->output, &configs[i], &states[states_len].base))
			goto fail;
		states[states_len].output = entry->monitor->output;
		states_len++;
	}
	bool ok = tp_backend_registry_test_or_commit(&s->backends, states, states_len, !test);
	if (ok && !test) {
		s->output_mgmt_applying = true;
		for (int pass = 0; pass < 2; pass++) {
			for (size_t i = 0; i < n; i++) {
				if ((pass == 0) != configs[i].enabled)
					continue;
				struct native_output *entry = tp_ns_find_wire_output(scene, configs[i].output);
				struct tp_monitor *m = entry->monitor;
				struct tp_hw_output *out = m->output;
				if (configs[i].enabled) {
					tp_output_layout_add(s->output_layout, out, configs[i].x, configs[i].y);
					tp_monitor_output_management_state(s, m, true);
				} else {
					tp_monitor_output_management_state(s, m, false);
					tp_output_layout_remove(s->output_layout, out);
				}
			}
		}
		s->output_mgmt_applying = false;
		tp_desktop_update(s);
		tp_arrange_all(s);
		tp_session_lock_arrange(s);
		tp_focus_refresh(s);
		tp_output_mgmt_update(s);
		tp_native_outputs_changed(s);
	}
	for (size_t i = 0; i < states_len; i++)
		tp_hw_output_state_finish(&states[i].base);
	return ok;

fail:
	for (size_t i = 0; i < states_len; i++)
		tp_hw_output_state_finish(&states[i].base);
	return false;
}

bool tp_ns_control_set_power(struct tp_wire_output *wire, bool enabled, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry = tp_ns_find_wire_output(scene, wire);
	if (!entry || !entry->monitor || scene->finishing || scene->server->stopping)
		return false;
	return tp_output_power_set(scene->server, entry->monitor->output, enabled);
}

bool tp_ns_control_set_gamma(struct tp_wire_output *wire, const uint16_t *table,
	uint32_t size, void *data) {
	struct tp_native_scene *scene = data;
	struct native_output *entry = tp_ns_find_wire_output(scene, wire);
	if (!entry || !entry->monitor || scene->finishing || scene->server->stopping)
		return false;
	return tp_gamma_set_native_client(entry->monitor, table, size);
}

bool tp_ns_publish_control(struct tp_native_scene *scene) {
	size_t n = 0;
	struct native_output *entry;
	tp_list_for_each(entry, &scene->outputs, link)
		n++;
	if (n == 0)
		return true;
	struct tp_wire_output_head *specs = calloc(n, sizeof(*specs));
	struct tp_wire_output_mode (*modes)[TP_OUTPUT_MAX_MODES] =
		calloc(n, sizeof(*modes));
	if (!specs || !modes) {
		free(specs);
		free(modes);
		return false;
	}
	size_t i = 0;
	tp_list_for_each(entry, &scene->outputs, link) {
		struct tp_monitor *m = entry->monitor;
		struct tp_hw_output *o = m->output;
		struct tp_rect area = m->area;
		struct tp_output snap;
		tp_output_snapshot(o, &snap);
		uint32_t current_key = 0;
		size_t mode_count = snap.modes_len;
		if (mode_count > TP_OUTPUT_MAX_MODES)
			mode_count = TP_OUTPUT_MAX_MODES;
		for (size_t mi = 0; mi < mode_count; mi++) {
			modes[i][mi] = (struct tp_wire_output_mode){
				.key = (uint32_t)(mi + 1),
				.width = snap.modes[mi].width,
				.height = snap.modes[mi].height,
				.refresh_mhz = snap.modes[mi].refresh,
				.preferred = snap.modes[mi].preferred,
			};
			if (snap.modes[mi].wlr && snap.modes[mi].wlr == o->current_mode)
				current_key = modes[i][mi].key;
		}
		struct tp_wire_output_mode current = {
			.key = current_key,
			.width = o->width,
			.height = o->height,
			.refresh_mhz = o->refresh,
			.preferred = false,
		};
		if (current_key) {
			size_t idx = current_key - 1;
			current = modes[i][idx];
		}
		size_t gamma_size = tp_hw_output_get_gamma_size(o);
		if (gamma_size < 2)
			gamma_size = TP_GAMMA_LUT_SIZE;
		specs[i] = (struct tp_wire_output_head){
			.config = {
				.output = entry->wire,
				.mode = current,
				.x = area.x,
				.y = area.y,
				.transform = o->transform,
				.scale = (int32_t)lroundf(o->scale * 256.0f),
				.enabled = true,
				.adaptive_sync = o->adaptive_sync_status ==
					TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED,
			},
			.modes = mode_count ? modes[i] : NULL,
			.mode_count = mode_count,
			.power_supported = true,
			.powered = o->enabled,
			.gamma_size = (uint32_t)gamma_size,
		};
		i++;
	}
	bool ok = tp_wire_output_control_publish(scene->display, specs, n);
	free(specs);
	free(modes);
	return ok;
}

/* wlroots declares this on the renderer impl; expose the call for format
 * collection without pulling egl internals into the host. */
const struct tp_hw_drm_format_set *tp_hw_renderer_get_render_formats(
	struct tp_hw_renderer *renderer);

bool tp_ns_dmabuf_importable(const struct tp_wire_dmabuf *dmabuf, void *data) {
	struct tp_native_scene *scene = data;
	if (!dmabuf)
		return false;
	for (size_t i = 0; i < scene->format_count; i++)
		if (scene->formats[i].format == dmabuf->format &&
			scene->formats[i].modifier == dmabuf->modifier)
			return true;
	return false;
}

bool tp_ns_collect_dmabuf_formats(struct tp_native_scene *scene) {
	struct tp_hw_renderer *renderer = scene->server->renderer;
	int fd = renderer ? tp_hw_renderer_get_drm_fd(renderer) : -1;
	if (fd < 0)
		return true;
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISCHR(st.st_mode))
		return true;
	scene->device = st.st_rdev;
	const struct tp_hw_drm_format_set *set = tp_hw_renderer_get_render_formats(renderer);
	if (!set)
		return true;
	static const uint32_t wanted[] = {
		DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888,
	};
	size_t count = 0;
	for (size_t wi = 0; wi < sizeof(wanted) / sizeof(wanted[0]); wi++) {
		const struct tp_hw_drm_format *fmt = tp_hw_drm_format_set_get(set, wanted[wi]);
		if (!fmt)
			continue;
		count += fmt->len ? fmt->len : 1;
	}
	if (!count)
		return true;
	scene->formats = calloc(count, sizeof(*scene->formats));
	if (!scene->formats)
		return false;
	for (size_t wi = 0; wi < sizeof(wanted) / sizeof(wanted[0]); wi++) {
		const struct tp_hw_drm_format *fmt = tp_hw_drm_format_set_get(set, wanted[wi]);
		if (!fmt)
			continue;
		if (!fmt->len) {
			scene->formats[scene->format_count++] = (struct tp_wire_dmabuf_format){
				.format = fmt->format, .modifier = DRM_FORMAT_MOD_LINEAR,
			};
			continue;
		}
		for (size_t mi = 0; mi < fmt->len; mi++)
			scene->formats[scene->format_count++] = (struct tp_wire_dmabuf_format){
				.format = fmt->format, .modifier = fmt->modifiers[mi],
			};
	}
	return true;
}

bool tp_ns_sync_outputs(struct tp_native_scene *scene) {
	struct tp_monitor *m;
	bool ok = true;
	tp_list_for_each(m, &scene->server->monitors, link) {
		struct native_output *entry = tp_ns_find_output(scene, m);
		struct tp_hw_output *o = m->output;
		struct tp_rect area = m->area;
		if (m->disabled || area.w <= 0 || area.h <= 0 ||
			!tp_output_layout_get(scene->server->output_layout, o)) {
			if (entry)
				tp_ns_remove_output(scene, entry);
			continue;
		}
		struct tp_wire_output_state state = {
			.name = o->name, .description = o->description ? o->description : o->name,
			.make = o->make ? o->make : "", .model = o->model ? o->model : "",
			.width = o->width, .height = o->height, .refresh_mhz = o->refresh,
			.mm_width = o->phys_width, .mm_height = o->phys_height,
			.subpixel = o->subpixel, .transform = o->transform, .scale = (int32_t)ceilf(o->scale),
			.x = area.x, .y = area.y, .logical_width = area.w, .logical_height = area.h,
		};
		if (entry) {
			if (!tp_wire_output_update(entry->wire, &state))
				ok = false;
			if (entry->lock_surface)
				tp_ns_lock_surface_changed(entry->wire, entry->lock_surface, scene);
			if (tp_wire_lock_frame_token(entry->wire))
				tp_scene_damage_output(m);
			if (!entry->reserved)
				entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
			tp_native_publish_output_capture(scene, entry);
			continue;
		}
		entry = calloc(1, sizeof(*entry));
		if (entry)
			entry->wire = tp_wire_output_create(scene->display, &state);
		if (!entry || !entry->wire) {
			free(entry);
			ok = false;
			continue;
		}
		entry->monitor = m;
		tp_list_init(&entry->frame_waiters);
		tp_wire_lock_output_quiescent(entry->wire, !o->enabled);
		entry->usable = (struct tp_wire_shell_box){area.x, area.y, area.w, area.h};
		tp_list_insert(scene->outputs.prev, &entry->link);
		tp_native_publish_output_capture(scene, entry);
		if (tp_wire_lock_frame_token(entry->wire))
			tp_scene_damage_output(m);
	}
	if (!scene->placement && !tp_list_empty(&scene->outputs))
		scene->placement = tp_container_of(scene->outputs.next, scene->placement, link);
	struct tp_scene_node *root = scene->layers[TP_LAYER_TILE];
	tp_scene_node_set_enabled(root, scene->placement != NULL);
	if (scene->placement) {
		const struct tp_wire_shell_box *box = &scene->placement->usable;
		tp_scene_node_set_position(root, box->x, box->y, NULL, NULL);
	}
	if (ok)
		ok = tp_ns_publish_control(scene);
	if (ok)
		tp_ns_publish_tags(scene);
	if (ok)
		tp_native_publish_capture_cursors(scene);
	return ok;
}

bool tp_ns_surface_visible(struct tp_wire_surface *surface, int *x, int *y) {
	struct surface_tree *tree = surface ? tp_wire_surface_data(surface) : NULL;
	return tree && tp_scene_node_buffer(tree->buffer) &&
		tp_scene_node_coords(tree->buffer, x, y);
}

void tp_ns_sync_membership(struct tp_native_scene *scene, struct surface_tree *tree) {
	struct tp_rect box = {0};
	bool visible = tp_ns_surface_visible(tree->surface, &box.x, &box.y);
	int layer = -1;
	for (struct tp_scene_node *node = tree->outer; node && layer < 0;
			node = tp_scene_node_parent(node))
		layer = tp_scene_node_slot_layer(node);
	visible = visible && layer >= 0 && scene->server->layer_enabled[layer];
	bool idle_visible = false;
	tp_scene_node_wh(tree->buffer, &box.w, &box.h);
	struct surface_tree *owner = tp_wire_surface_data(tree->keyboard_owner);
	bool feedback = tp_wire_surface_has_feedback(tree->surface);
	struct native_output *entry, *best = NULL, *pacing = NULL;
	tp_list_for_each(entry, &scene->outputs, link) {
		struct tp_rect hit;
		bool entered = visible && tp_rect_intersection(&hit, &box, &entry->monitor->area);
		if (!entered && owner && owner->client) {
			struct tp_rect copy;
			entered = tp_presentation_copy_bounds(owner->client, entry->monitor,
				tree->buffer, &copy) && tp_rect_intersection(&hit, &copy, &entry->monitor->area);
		}
		if (scene->cursor_surface == tree->surface)
			entered = tp_cursor_output_box(scene->server->cursor, entry->monitor->output, &hit);
		tp_wire_surface_output(tree->surface, entry->wire, entered);
		if (entered && entry->monitor->output->enabled &&
			scene->cursor_surface != tree->surface) {
			idle_visible = true;
			if (!pacing || entry->monitor->output->refresh >
				pacing->monitor->output->refresh)
				pacing = entry;
			if (feedback)
				tp_monitor_schedule_frame(entry->monitor);
		}
		if (entered && (!best || entry->monitor->output->scale > best->monitor->output->scale))
			best = entry;
	}
	tp_list_remove(&tree->frame_link);
	tp_list_init(&tree->frame_link);
	if (pacing && tp_wire_surface_has_frame(tree->surface)) {
		tp_list_insert(pacing->frame_waiters.prev, &tree->frame_link);
		tp_monitor_schedule_frame(pacing->monitor);
	}
	tp_ns_output_hint(tree->surface, best);
	tp_wire_idle_surface_visible(tree->surface, idle_visible);
}

struct tp_wire_surface *tp_ns_lock_keyboard(struct tp_native_scene *scene) {
	int x, y;
	if (tp_ns_surface_visible(scene->lock_keyboard, &x, &y))
		return scene->lock_keyboard;
	struct native_output *output = tp_ns_find_output(scene, scene->server->selmon);
	if (output && output->monitor->output->enabled &&
		tp_ns_surface_visible(output->lock_surface, &x, &y))
		return output->lock_surface;
	tp_list_for_each(output, &scene->outputs, link)
		if (output->monitor->output->enabled &&
			tp_ns_surface_visible(output->lock_surface, &x, &y))
			return output->lock_surface;
	return NULL;
}
