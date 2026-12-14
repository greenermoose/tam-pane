/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own nested Wayland test backend (P6 0.7.29; libtam-wire in 0.7.55):
 * sole nested path (TAM_PANE_NESTED=wlr retired). SHM-only; each
 * wlr_output is an xdg-toplevel window on the parent compositor,
 * spoken to over libtam-wire.a client mode (arch/nested.md). */
#include "tam-pane/buffer.h"
#include "tam-pane/nested.h"
#include "nested_internal.h"

#include <drm/drm_fourcc.h>
#include <limits.h>
#include "tam-pane/region.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <tam.h>
#include <tam_wire.h>
#include <tam_wire_protocol.h>
#include <tam_wire_xdg_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <tam_wire_fractional_protocol.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/backend/interface.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#else
#include "tam-pane/platform/native.h"
#endif

static const uint32_t TP_NESTED_SUPPORTED_STATE =
	TP_HW_OUTPUT_STATE_BACKEND_OPTIONAL |
	TP_HW_OUTPUT_STATE_BUFFER |
	TP_HW_OUTPUT_STATE_ENABLED |
	TP_HW_OUTPUT_STATE_MODE;

static size_t tp_nested_last_output_num;

struct tp_nested_output *tp_nested_output_from_wlr(struct tp_hw_output *wlr) {
	if (!wlr || wlr->impl != &tp_nested_output_impl)
		return NULL;
	struct tp_nested_output *output = tp_container_of(wlr, output, wlr);
	return output;
}

bool tp_nested_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_NESTED");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_NESTED=wlr was retired in P6 0.7.29; "
			"tam-pane owns the nested Wayland test backend");
		return false;
	}
	tam_log_error("unknown TAM_PANE_NESTED='%s' (expected 'tam')",
		choice);
	return false;
}

bool tp_nested_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_nested_env_valid(&use_tam))
		return false;
	return use_tam;
}

bool tp_backend_is_tam_nested(const struct tp_hw_backend *backend) {
	return backend && backend->impl == &tp_nested_backend_impl;
}

bool tp_backend_is_nested(const struct tp_hw_backend *backend) {
	return tp_backend_is_tam_nested(backend);
}

bool tp_output_is_tam_nested(const struct tp_hw_output *output) {
	return output && output->impl == &tp_nested_output_impl;
}

bool tp_output_is_nested(const struct tp_hw_output *output) {
	return tp_output_is_tam_nested(output);
}

bool tp_input_device_is_tam_nested(const struct tp_hw_input_device *device) {
	if (!device)
		return false;
	switch (device->type) {
	case TP_HW_INPUT_DEVICE_POINTER: {
		struct tp_hw_pointer *pointer = tp_hw_pointer_from_input_device(
			(struct tp_hw_input_device *)device);
		return pointer && pointer->impl == &tp_nested_pointer_impl;
	}
	case TP_HW_INPUT_DEVICE_KEYBOARD: {
		struct tp_hw_keyboard *keyboard = tp_hw_keyboard_from_input_device(
			(struct tp_hw_input_device *)device);
		return keyboard && keyboard->impl == &tp_nested_keyboard_impl;
	}
	default:
		return false;
	}
}

bool tp_input_device_is_nested(const struct tp_hw_input_device *device) {
	return tp_input_device_is_tam_nested(device);
}

static uint32_t drm_to_wl_shm(uint32_t drm) {
	if (drm == DRM_FORMAT_ARGB8888)
		return (uint32_t)WL_SHM_FORMAT_ARGB8888;
	if (drm == DRM_FORMAT_XRGB8888)
		return (uint32_t)WL_SHM_FORMAT_XRGB8888;
	return drm;
}

bool tp_nested_shm_format_supported(struct tp_nested_backend *backend,
	uint32_t drm_format) {
	return tp_hw_drm_format_set_has(&backend->shm_format_set, drm_format,
		DRM_FORMAT_MOD_INVALID);
}

static size_t parse_wl_outputs_env(void) {
	const char *outputs_str = getenv("WLR_WL_OUTPUTS");
	if (!outputs_str)
		return 1;
	char *end = NULL;
	long outputs = strtol(outputs_str, &end, 10);
	if (end == outputs_str || *end || outputs < 0) {
		tam_log_error("WLR_WL_OUTPUTS specified with invalid integer, ignoring");
		return 1;
	}
	return (size_t)outputs;
}

/* --- buffer cache (SHM import through the parent wl_shm) --- */

static void nested_buf_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_nested_buffer *buffer = tp_container_of(addon, buffer, addon);
	tp_hw_addon_finish(&buffer->addon);
	buffer->has_addon = false;
}

static const struct tp_hw_addon_interface nested_buf_addon_impl = {
	.name = "tp_nested_buffer",
	.destroy = nested_buf_addon_destroy,
};

void tp_nested_destroy_buffer(struct tp_nested_buffer *buffer) {
	if (!buffer)
		return;
	if (buffer->has_addon) {
		tp_hw_addon_finish(&buffer->addon);
		buffer->has_addon = false;
	}
	tp_list_remove(&buffer->buffer_destroy.link);
	tp_list_remove(&buffer->link);
	if (buffer->backend && buffer->backend->wire &&
			buffer->wl_buffer_id != 0u) {
		tp_nested_wire_send(buffer->backend, buffer->wl_buffer_id, 0u,
			NULL, 0u);
		tp_nested_wire_remove_object(buffer->backend,
			buffer->wl_buffer_id);
	}
	if (!buffer->released)
		tp_hw_buffer_unlock(buffer->buffer);
	free(buffer);
}

void tp_nested_buffer_release(struct tp_nested_buffer *buffer) {
	if (buffer->released)
		return;
	buffer->released = true;
	tp_hw_buffer_unlock(buffer->buffer);
}

static void buffer_handle_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_nested_buffer *buffer =
		tp_container_of(listener, buffer, buffer_destroy);
	tp_nested_destroy_buffer(buffer);
}

static bool test_shm_buffer(struct tp_nested_backend *backend,
	struct tp_hw_buffer *tp_hw_buffer) {
	struct tp_buffer view;
	if (!tp_buffer_resolve(tp_hw_buffer, &view) || !view.has_shm)
		return false;
	return tp_nested_shm_format_supported(backend, view.shm.format);
}

struct tp_nested_buffer *tp_nested_get_or_create_buffer(
	struct tp_nested_backend *backend, struct tp_hw_buffer *tp_hw_buffer) {
	/* O(1) addon fast path (0.7.59). */
	struct tp_hw_addon *addon = tp_hw_addon_find(&tp_hw_buffer->addons, backend,
		&nested_buf_addon_impl);
	if (addon) {
		struct tp_nested_buffer *hit = tp_container_of(addon, hit, addon);
		if (hit->released) {
			hit->released = false;
			tp_hw_buffer_lock(tp_hw_buffer);
			return hit;
		}
	}
	struct tp_nested_buffer *buffer;
	tp_list_for_each(buffer, &backend->buffers, link) {
		if (buffer->buffer == tp_hw_buffer && buffer->released) {
			buffer->released = false;
			tp_hw_buffer_lock(tp_hw_buffer);
			return buffer;
		}
	}

	/* Single tp_buffer_resolve() on cache miss (0.7.59). */
	struct tp_buffer view;
	if (!tp_buffer_resolve(tp_hw_buffer, &view) || !view.has_shm ||
			!tp_nested_shm_format_supported(backend, view.shm.format))
		return NULL;
	struct tp_hw_shm_attributes shm = view.shm;
	if (shm.fd < 0 || shm.width <= 0 || shm.height <= 0 ||
			shm.stride <= 0 || shm.offset < 0)
		return NULL;
	uint64_t pixels = (uint64_t)shm.stride * (uint64_t)shm.height;
	uint64_t total = (uint64_t)shm.offset + pixels;
	if (pixels == 0u || total > (uint64_t)INT32_MAX)
		return NULL;

	buffer = calloc(1, sizeof(*buffer));
	if (!buffer)
		return NULL;
	buffer->backend = backend;
	uint32_t shm_version = tp_nested_parent_version(backend,
		backend->shm_id);
	/* Allocate pool_id before wl_buffer_id so new_id values arrive at the
	 * host in strictly matching wire order (create_pool then create_buffer). */
	uint32_t pool_id = tp_nested_wire_new_object(backend,
		&tam_wire_shm_pool_interface, shm_version, NULL);
	buffer->wl_buffer_id = tp_nested_wire_new_object(backend,
		&tam_wire_buffer_interface, shm_version, buffer);
	bool ok = buffer->wl_buffer_id != 0u && pool_id != 0u;
	if (ok) {
		union tam_wire_arg pargs[3];
		pargs[0].n = pool_id;
		pargs[1].h = shm.fd; /* wire layer dups; caller keeps its fd */
		pargs[2].i = (int32_t)total;
		ok = tp_nested_wire_send(backend, backend->shm_id, 0u,
			pargs, 3u) == 0;
	}
	if (ok) {
		union tam_wire_arg bargs[6];
		bargs[0].n = buffer->wl_buffer_id;
		bargs[1].i = shm.offset;
		bargs[2].i = (int32_t)shm.width;
		bargs[3].i = (int32_t)shm.height;
		bargs[4].i = (int32_t)shm.stride;
		bargs[5].u = drm_to_wl_shm(shm.format);
		ok = tp_nested_wire_send(backend, pool_id, 0u, bargs, 6u) == 0;
	}
	if (ok)
		ok = tp_nested_wire_send(backend, pool_id, 1u /* destroy */,
			NULL, 0u) == 0;
	if (pool_id != 0u)
		tp_nested_wire_remove_object(backend, pool_id);
	if (!ok) {
		if (buffer->wl_buffer_id != 0u)
			tp_nested_wire_remove_object(backend,
				buffer->wl_buffer_id);
		free(buffer);
		return NULL;
	}

	buffer->buffer = tp_hw_buffer_lock(tp_hw_buffer);
	tp_list_insert(&backend->buffers, &buffer->link);
	buffer->buffer_destroy.notify = buffer_handle_destroy;
	tp_signal_add(&tp_hw_buffer->events.destroy, &buffer->buffer_destroy);
	if (!tp_hw_addon_find(&tp_hw_buffer->addons, backend, &nested_buf_addon_impl)) {
		tp_hw_addon_init(&buffer->addon, &tp_hw_buffer->addons, backend,
			&nested_buf_addon_impl);
		buffer->has_addon = true;
	}
	return buffer;
}

/* --- output helpers --- */

static bool output_pending_enabled(struct tp_hw_output *output,
	const struct tp_hw_output_state *state) {
	if (state->committed & TP_HW_OUTPUT_STATE_ENABLED)
		return state->enabled;
	return output->enabled;
}

static void pending_resolution(struct tp_hw_output *output,
	const struct tp_hw_output_state *state, int *width, int *height) {
	if (state->committed & TP_HW_OUTPUT_STATE_MODE) {
		*width = state->custom_mode.width;
		*height = state->custom_mode.height;
		return;
	}
	*width = output->width;
	*height = output->height;
}

static void on_present_idle(void *data);

void tp_nested_clear_present_idle(struct tp_nested_output *output) {
	tam_loop_defer_cancel(output->backend->loop, on_present_idle, output);
	output->present_pending = false;
}

static void on_present_idle(void *data) {
	struct tp_nested_output *output = data;
	if (!output->present_pending)
		return;
	output->present_pending = false;
	struct tp_hw_output_event_present event = {
		.commit_seq = output->pending_present_seq,
		.presented = true,
	};
	tp_hw_output_send_present(&output->wlr, &event);
}

static void defer_present(struct tp_nested_output *output,
	uint32_t commit_seq) {
	output->pending_present_seq = commit_seq;
	output->present_pending = true;
	if (tam_loop_defer(output->backend->loop, on_present_idle, output) < 0) {
		output->present_pending = false;
		tam_log_error("cannot queue output presentation");
	}
}

static void surface_attach(struct tp_nested_backend *backend,
	uint32_t surface_id, uint32_t buffer_id) {
	union tam_wire_arg args[3];
	args[0].o = buffer_id;
	args[1].i = 0;
	args[2].i = 0;
	tp_nested_wire_send(backend, surface_id, 1u /* attach */, args, 3u);
}

static void surface_commit(struct tp_nested_backend *backend,
	uint32_t surface_id) {
	tp_nested_wire_send(backend, surface_id, 6u /* commit */, NULL, 0u);
}

static void surface_damage_buffer(struct tp_nested_backend *backend,
	uint32_t surface_id, int32_t x, int32_t y, int32_t w, int32_t h) {
	union tam_wire_arg args[4];
	args[0].i = x;
	args[1].i = y;
	args[2].i = w;
	args[3].i = h;
	uint16_t opcode = backend->compositor_version >= 4u ?
		9u /* damage_buffer */ : 2u /* damage */;
	tp_nested_wire_send(backend, surface_id, opcode, args, 4u);
}

static void damage_surface(struct tp_nested_backend *backend,
	uint32_t surface_id, const struct tp_region *damage) {
	if (!damage || tp_region_empty(damage)) {
		surface_damage_buffer(backend, surface_id, 0, 0,
			INT32_MAX, INT32_MAX);
		return;
	}
	size_t count;
	const struct tp_box32 *boxes = tp_region_rectangles(damage, &count);
	for (size_t i = 0; i < count; i++) {
		struct tp_box32 r = boxes[i];
		surface_damage_buffer(backend, surface_id, r.x1, r.y1,
			r.x2 - r.x1, r.y2 - r.y1);
	}
}

static void wire_destroy_object(struct tp_nested_backend *backend,
	uint32_t *id_slot) {
	if (*id_slot == 0u)
		return;
	tp_nested_wire_send(backend, *id_slot, 0u /* destroy */, NULL, 0u);
	tp_nested_wire_remove_object(backend, *id_slot);
	*id_slot = 0u;
}

static void wire_drop_object(struct tp_nested_backend *backend,
	uint32_t *id_slot) {
	if (*id_slot == 0u)
		return;
	tp_nested_wire_remove_object(backend, *id_slot);
	*id_slot = 0u;
}

void tp_nested_update_output_cursor(struct tp_nested_output *output) {
	struct tp_nested_pointer *pointer = output->cursor_pointer;
	if (!pointer || !output->enter_serial ||
			pointer->seat->wl_pointer_id == 0u)
		return;
	union tam_wire_arg args[4];
	args[0].u = output->enter_serial;
	args[1].o = output->cursor_surface_id;
	args[2].i = output->cursor_hotspot_x;
	args[3].i = output->cursor_hotspot_y;
	tp_nested_wire_send(output->backend, pointer->seat->wl_pointer_id,
		0u /* set_cursor */, args, 4u);
}

void tp_nested_output_frame_done(struct tp_nested_output *output) {
	wire_drop_object(output->backend, &output->frame_callback_id);
	tp_hw_output_send_frame(&output->wlr);
}

static bool output_test(struct tp_hw_output *tp_hw_output,
	const struct tp_hw_output_state *state) {
	struct tp_nested_output *output = tp_nested_output_from_wlr(tp_hw_output);
	if (!output)
		return false;

	uint32_t unsupported = state->committed & ~TP_NESTED_SUPPORTED_STATE;
	if (unsupported != 0)
		return false;

	if (state->committed & TP_HW_OUTPUT_STATE_MODE) {
		if (state->mode_type != TP_HW_OUTPUT_STATE_MODE_CUSTOM)
			return false;
		if (state->custom_mode.refresh != 0)
			return false;
	}

	if (state->committed & TP_HW_OUTPUT_STATE_BUFFER) {
		if (!state->buffer)
			return false;
		int pending_width = 0, pending_height = 0;
		pending_resolution(tp_hw_output, state, &pending_width,
			&pending_height);
		if (state->buffer->width != pending_width ||
				state->buffer->height != pending_height)
			return false;
		if (!test_shm_buffer(output->backend, state->buffer))
			return false;
	}

	return true;
}

bool tp_output_commit_with_damage(struct tp_hw_output *output,
		const struct tp_hw_output_state *state, const struct tp_region *damage) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	if (!nested)
		return tp_hw_output_commit_state(output, state);
	const struct tp_region *prev = nested->frame_damage;
	nested->frame_damage = damage;
	bool ok = tp_hw_output_commit_state(output, state);
	nested->frame_damage = prev;
	return ok;
}

static bool output_commit(struct tp_hw_output *tp_hw_output,
	const struct tp_hw_output_state *state) {
	struct tp_nested_output *output = tp_nested_output_from_wlr(tp_hw_output);
	if (!output || !output_test(tp_hw_output, state))
		return false;

	struct tp_nested_backend *backend = output->backend;
	bool pending_enabled = output_pending_enabled(tp_hw_output, state);

	if (tp_hw_output->enabled && !pending_enabled) {
		wire_drop_object(backend, &output->frame_callback_id);
		tp_nested_clear_present_idle(output);
		surface_attach(backend, output->surface_id, 0u);
		surface_commit(backend, output->surface_id);
		output->initialized = false;
		output->configured = false;
		output->has_configure_serial = false;
		output->requested_width = output->requested_height = 0;
	} else if (pending_enabled && !output->initialized) {
		union tam_wire_arg targs[1];
		targs[0].s = output->title ? output->title : "tam-pane";
		tp_nested_wire_send(backend, output->xdg_toplevel_id,
			2u /* set_title */, targs, 1u);
		targs[0].s = output->app_id ? output->app_id : "tam-pane";
		tp_nested_wire_send(backend, output->xdg_toplevel_id,
			3u /* set_app_id */, targs, 1u);
		surface_commit(backend, output->surface_id);
		output->initialized = true;
		tp_nested_wire_flush(backend);
		tp_nested_wire_pump_until_configured(backend, output,
			TP_NESTED_PUMP_TIMEOUT_MS);
		if (!output->configured) {
			output->initialized = false;
			tam_log_error("tam nested: output %s configure timed out",
				tp_hw_output->name);
			return false;
		}
	}

	if (state->committed & TP_HW_OUTPUT_STATE_BUFFER) {
		struct tp_nested_buffer *buffer =
			tp_nested_get_or_create_buffer(backend, state->buffer);
		if (!buffer)
			return false;
		surface_attach(backend, output->surface_id,
			buffer->wl_buffer_id);
		damage_surface(backend, output->surface_id, output->frame_damage);
	}

	if (pending_enabled) {
		wire_drop_object(backend, &output->frame_callback_id);
		output->frame_callback_id = tp_nested_wire_new_object(backend,
			&tam_wire_callback_interface, 1u, output);
		if (output->frame_callback_id == 0u)
			return false;
		union tam_wire_arg fargs[1];
		fargs[0].n = output->frame_callback_id;
		if (tp_nested_wire_send(backend, output->surface_id,
				3u /* frame */, fargs, 1u) < 0) {
			wire_drop_object(backend, &output->frame_callback_id);
			return false;
		}

		if (output->has_configure_serial) {
			union tam_wire_arg aargs[1];
			aargs[0].u = output->configure_serial;
			tp_nested_wire_send(backend, output->xdg_surface_id,
				4u /* ack_configure */, aargs, 1u);
			output->has_configure_serial = false;
		}

		surface_commit(backend, output->surface_id);
		defer_present(output, tp_hw_output->commit_seq + 1);
	}

	tp_nested_wire_flush(backend);
	return !backend->wire_broken;
}

static bool output_set_cursor(struct tp_hw_output *tp_hw_output,
	struct tp_hw_buffer *tp_hw_buffer, int hotspot_x, int hotspot_y) {
	struct tp_nested_output *output = tp_nested_output_from_wlr(tp_hw_output);
	if (!output)
		return false;

	struct tp_nested_backend *backend = output->backend;
	output->cursor_hotspot_x = hotspot_x;
	output->cursor_hotspot_y = hotspot_y;
	if (output->cursor_surface_id == 0u) {
		output->cursor_surface_id = tp_nested_wire_new_object(backend,
			&tam_wire_surface_interface,
			tp_nested_parent_version(backend,
				backend->compositor_id), NULL);
		if (output->cursor_surface_id == 0u)
			return false;
		union tam_wire_arg args[1];
		args[0].n = output->cursor_surface_id;
		if (tp_nested_wire_send(backend, backend->compositor_id, 0u,
				args, 1u) < 0) {
			wire_drop_object(backend, &output->cursor_surface_id);
			return false;
		}
	}

	if (tp_hw_buffer) {
		struct tp_nested_buffer *buffer =
			tp_nested_get_or_create_buffer(backend, tp_hw_buffer);
		if (!buffer)
			return false;
		surface_attach(backend, output->cursor_surface_id,
			buffer->wl_buffer_id);
		surface_damage_buffer(backend, output->cursor_surface_id, 0, 0,
			INT32_MAX, INT32_MAX);
		surface_commit(backend, output->cursor_surface_id);
	} else {
		surface_attach(backend, output->cursor_surface_id, 0u);
		surface_commit(backend, output->cursor_surface_id);
	}

	tp_nested_update_output_cursor(output);
	tp_nested_wire_flush(backend);
	return true;
}

static bool output_move_cursor(struct tp_hw_output *tp_hw_output, int x, int y) {
	(void)tp_hw_output;
	(void)x;
	(void)y;
	return true;
}

static const struct tp_hw_drm_format_set *output_get_formats(
	struct tp_hw_output *tp_hw_output, uint32_t buffer_caps) {
	struct tp_nested_output *output = tp_nested_output_from_wlr(tp_hw_output);
	if (!output)
		return NULL;
	if (buffer_caps & TP_HW_BUFFER_CAP_SHM)
		return &output->backend->shm_format_set;
	return NULL;
}

static void output_destroy(struct tp_hw_output *tp_hw_output) {
	struct tp_nested_output *output = tp_nested_output_from_wlr(tp_hw_output);
	if (!output)
		return;
	struct tp_nested_backend *backend = output->backend;

	tp_nested_clear_present_idle(output);
	tp_hw_output_finish(tp_hw_output);
	tp_list_remove(&output->link);

	/* Host-scale callbacks must not fire into a freed monitor. */
	output->host_scale_cb = NULL;
	output->host_scale_data = NULL;
	wire_destroy_object(backend, &output->fscale_id);
	wire_destroy_object(backend, &output->viewport_id);
	wire_destroy_object(backend, &output->cursor_surface_id);
	wire_drop_object(backend, &output->frame_callback_id);
	wire_destroy_object(backend, &output->xdg_toplevel_id);
	wire_destroy_object(backend, &output->xdg_surface_id);
	wire_destroy_object(backend, &output->surface_id);
	if (backend->wire)
		tp_nested_wire_flush(backend);

	free(output->title);
	free(output->app_id);
	free(output);
}

const struct tp_hw_output_impl tp_nested_output_impl = {
	.destroy = output_destroy,
	.test = output_test,
	.commit = output_commit,
	.set_cursor = output_set_cursor,
	.move_cursor = output_move_cursor,
	.get_cursor_formats = output_get_formats,
	.get_primary_formats = output_get_formats,
};

void tp_nested_output_xdg_configure(struct tp_nested_output *output,
	uint32_t serial) {
	int32_t req_width = output->wlr.width;
	int32_t req_height = output->wlr.height;
	if (output->requested_width > 0) {
		req_width = output->requested_width;
		output->requested_width = 0;
	}
	if (output->requested_height > 0) {
		req_height = output->requested_height;
		output->requested_height = 0;
	}

	output->configured = true;
	output->has_configure_serial = true;
	output->configure_serial = serial;

	if (!output->wlr.enabled)
		return;

	struct tp_hw_output_state state;
	tp_hw_output_state_init(&state);
	tp_hw_output_state_set_custom_mode(&state, req_width, req_height, 0);
	tp_hw_output_send_request_state(&output->wlr, &state);
	tp_hw_output_state_finish(&state);
}

void tp_nested_output_toplevel_configure(struct tp_nested_output *output,
	int32_t width, int32_t height) {
	if (width > 0)
		output->requested_width = width;
	if (height > 0)
		output->requested_height = height;
}

void tp_nested_output_preferred_scale(struct tp_nested_output *output,
	uint32_t scale120) {
	float scale = (float)scale120 / 120.0f;
	if (!(scale >= 0.5f && scale <= 8.0f))
		return;
	if (output->backend->pumping) {
		output->pending_host_scale = scale;
		output->has_pending_scale = true;
		return;
	}
	output->host_scale = scale;
	if (output->host_scale_cb != NULL)
		output->host_scale_cb(output->host_scale_data, &output->wlr,
			scale);
}

void tp_nested_setup_host_scale_for_output(struct tp_nested_output *output) {
	struct tp_nested_backend *backend = output->backend;
	if (output->viewport_id != 0u || output->fscale_id != 0u)
		return;
	if (backend->viewporter_id == 0u || backend->fscale_mgr_id == 0u ||
			output->surface_id == 0u)
		return;
	output->viewport_id = tp_nested_wire_new_object(backend,
		&tam_wire_wp_viewport_interface, 1u, output);
	output->fscale_id = tp_nested_wire_new_object(backend,
		&tam_wire_wp_fractional_scale_v1_interface, 1u, output);
	bool ok = output->viewport_id != 0u && output->fscale_id != 0u;
	if (ok) {
		union tam_wire_arg args[2];
		args[0].n = output->viewport_id;
		args[1].o = output->surface_id;
		ok = tp_nested_wire_send(backend, backend->viewporter_id, 1u,
			args, 2u) == 0;
	}
	if (ok) {
		union tam_wire_arg args[2];
		args[0].n = output->fscale_id;
		args[1].o = output->surface_id;
		ok = tp_nested_wire_send(backend, backend->fscale_mgr_id, 1u,
			args, 2u) == 0;
	}
	if (!ok) {
		wire_drop_object(backend, &output->viewport_id);
		wire_drop_object(backend, &output->fscale_id);
		return;
	}
	tp_nested_wire_flush(backend);
}

float tp_nested_output_host_scale(struct tp_hw_output *output) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	return nested ? nested->host_scale : 0.0f;
}

bool tp_nested_output_has_host_viewport(struct tp_hw_output *output) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	return nested && nested->viewport_id != 0u;
}

void tp_nested_output_set_host_scale_cb(struct tp_hw_output *output,
	void (*cb)(void *data, struct tp_hw_output *output, float scale),
	void *data) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	if (!nested)
		return;
	nested->host_scale_cb = cb;
	nested->host_scale_data = data;
	/* Adopt a scale learned before the callback existed; fired on
	 * the next dispatch/pump tail, never inline here. */
	if (cb != NULL && nested->host_scale > 0.0f) {
		nested->pending_host_scale = nested->host_scale;
		nested->has_pending_scale = true;
	}
}

void tp_nested_setup_host_scale(struct tp_hw_output *output) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	if (nested)
		tp_nested_setup_host_scale_for_output(nested);
}

bool tp_nested_output_set_viewport_destination(struct tp_hw_output *output,
	int32_t width, int32_t height) {
	struct tp_nested_output *nested = tp_nested_output_from_wlr(output);
	if (!nested || nested->viewport_id == 0u)
		return false;
	union tam_wire_arg args[2];
	args[0].i = width;
	args[1].i = height;
	if (tp_nested_wire_send(nested->backend, nested->viewport_id,
			2u /* set_destination */, args, 2u) < 0)
		return false;
	tp_nested_wire_flush(nested->backend);
	return true;
}

static struct tp_nested_output *add_output(
	struct tp_nested_backend *backend) {
	if (backend->compositor_id == 0u || backend->xdg_wm_base_id == 0u)
		return NULL;

	struct tp_nested_output *output = calloc(1, sizeof(*output));
	if (!output)
		return NULL;
	output->backend = backend;
	tp_list_init(&output->link);
	output->title = strdup("tam-pane");
	output->app_id = strdup("tam-pane");
	if (!output->title || !output->app_id) {
		free(output->title);
		free(output->app_id);
		free(output);
		return NULL;
	}

	output->surface_id = tp_nested_wire_new_object(backend,
		&tam_wire_surface_interface,
		tp_nested_parent_version(backend, backend->compositor_id),
		output);
	if (output->surface_id != 0u) {
		union tam_wire_arg args[1];
		args[0].n = output->surface_id;
		if (tp_nested_wire_send(backend, backend->compositor_id, 0u,
				args, 1u) < 0)
			wire_drop_object(backend, &output->surface_id);
	}
	if (output->surface_id == 0u)
		goto error_no_wlr;

	output->xdg_surface_id = tp_nested_wire_new_object(backend,
		&tam_wire_xdg_surface_interface,
		tp_nested_parent_version(backend, backend->xdg_wm_base_id),
		output);
	if (output->xdg_surface_id != 0u) {
		union tam_wire_arg args[2];
		args[0].n = output->xdg_surface_id;
		args[1].o = output->surface_id;
		if (tp_nested_wire_send(backend, backend->xdg_wm_base_id, 2u,
				args, 2u) < 0)
			wire_drop_object(backend, &output->xdg_surface_id);
	}
	if (output->xdg_surface_id == 0u)
		goto error_no_wlr;

	output->xdg_toplevel_id = tp_nested_wire_new_object(backend,
		&tam_wire_xdg_toplevel_interface,
		tp_nested_parent_version(backend, output->xdg_surface_id),
		output);
	if (output->xdg_toplevel_id != 0u) {
		union tam_wire_arg args[1];
		args[0].n = output->xdg_toplevel_id;
		if (tp_nested_wire_send(backend, output->xdg_surface_id, 1u,
				args, 1u) < 0)
			wire_drop_object(backend, &output->xdg_toplevel_id);
	}
	if (output->xdg_toplevel_id == 0u)
		goto error_no_wlr;

	{
		struct tp_hw_output_state state;
		tp_hw_output_state_init(&state);
		tp_hw_output_state_set_custom_mode(&state,
			TP_NESTED_DEFAULT_WIDTH, TP_NESTED_DEFAULT_HEIGHT, 0);
#ifndef TP_NATIVE_PRODUCTION
		tp_hw_output_init(&output->wlr, &backend->wlr,
			&tp_nested_output_impl, backend->event_loop, &state);
#else
		tp_hw_output_init(&output->wlr, &backend->wlr, &tp_nested_output_impl, &state);
#endif
		tp_hw_output_state_finish(&state);
	}
	output->wlr.adaptive_sync_status = TP_HW_OUTPUT_ADAPTIVE_SYNC_ENABLED;

	size_t output_num = ++tp_nested_last_output_num;
	char name[64];
	snprintf(name, sizeof(name), "WL-%zu", output_num);
	tp_hw_output_set_name(&output->wlr, name);
	char description[128];
	snprintf(description, sizeof(description), "Wayland output %zu",
		output_num);
	tp_hw_output_set_description(&output->wlr, description);

	tp_list_insert(&backend->outputs, &output->link);
	tp_nested_wire_flush(backend);
	tp_nested_setup_host_scale_for_output(output);

	if (backend->started) {
		tp_signal_emit_mutable(&backend->wlr.events.new_output,
			&output->wlr);
		struct tp_nested_seat *seat;
		tp_list_for_each(seat, &backend->seats, link) {
			if (seat->wl_pointer_id != 0u)
				tp_nested_seat_create_pointer_for_output(seat,
					output);
		}
	}

	return output;

error_no_wlr:
	/* No wlr_output yet: destroy wire objects directly. */
	output->host_scale_cb = NULL;
	wire_destroy_object(backend, &output->fscale_id);
	wire_destroy_object(backend, &output->viewport_id);
	wire_destroy_object(backend, &output->cursor_surface_id);
	wire_drop_object(backend, &output->frame_callback_id);
	wire_destroy_object(backend, &output->xdg_toplevel_id);
	wire_destroy_object(backend, &output->xdg_surface_id);
	wire_destroy_object(backend, &output->surface_id);
	free(output->title);
	free(output->app_id);
	free(output);
	return NULL;
}

struct tp_hw_output *tp_nested_add_output(struct tp_hw_backend *backend) {
	if (!backend)
		return NULL;
	struct tp_nested_backend *tam = tp_nested_from_wlr(backend);
	if (tam) {
		if (!tam->started) {
			tam->requested_outputs++;
			return NULL;
		}
		struct tp_nested_output *output = add_output(tam);
		return output ? &output->wlr : NULL;
	}
	tam_log_error("tp_nested_add_output: backend is not nested");
	return NULL;
}

static bool backend_start(struct tp_hw_backend *wlr) {
	struct tp_nested_backend *backend = tp_nested_from_wlr(wlr);
	if (!backend)
		return false;

	tam_log_info("Starting nested Wayland backend");
	backend->started = true;

	struct tp_nested_seat *seat;
	tp_list_for_each(seat, &backend->seats, link) {
		if (seat->wl_keyboard_id != 0u && !seat->keyboard_inited)
			tp_nested_seat_init_keyboard(seat);
	}

	for (size_t i = 0; i < backend->requested_outputs; ++i) {
		if (!add_output(backend))
			return false;
	}
	return true;
}

static void backend_destroy(struct tp_hw_backend *wlr) {
	struct tp_nested_backend *backend = tp_nested_from_wlr(wlr);
	if (!backend || backend->destroying)
		return;
	backend->destroying = true;

	struct tp_nested_output *output, *tmp_output;
	tp_list_for_each_safe(output, tmp_output, &backend->outputs, link)
		tp_hw_output_destroy(&output->wlr);

	while (!tp_list_empty(&backend->buffers)) {
		struct tp_nested_buffer *buffer =
			tp_container_of(backend->buffers.next, buffer, link);
		tp_nested_destroy_buffer(buffer);
	}

	struct tp_nested_seat *seat, *tmp_seat;
	tp_list_for_each_safe(seat, tmp_seat, &backend->seats, link)
		tp_nested_seat_destroy(seat);

	if (backend->event_loop_destroy.link.prev) {
		tp_list_remove(&backend->event_loop_destroy.link);
		backend->event_loop_destroy.link.prev = NULL;
	}
	tp_nested_wire_unwatch(backend);

	tp_hw_backend_finish(wlr);
	tp_hw_drm_format_set_finish(&backend->shm_format_set);
	tp_nested_wire_clear_deferred(backend);

	if (backend->wire) {
		tp_nested_wire_flush(backend);
		tam_wire_destroy(backend->wire);
		backend->wire = NULL;
	}
	if (backend->dispatch_depth == 0)
		free(backend);
}

const struct tp_hw_backend_impl tp_nested_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct tp_listener *listener,
	void *data) {
	(void)data;
	struct tp_nested_backend *backend =
		tp_container_of(listener, backend, event_loop_destroy);
	backend_destroy(&backend->wlr);
}

struct tp_hw_backend *tp_nested_backend_create(tam_loop_t *loop,
	struct tp_hw_event_loop *output_loop) {
#ifndef TP_NATIVE_PRODUCTION
	if (!loop || !output_loop)
#else
	if (!loop)
#endif
		return NULL;

	struct tp_nested_backend *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		tam_log_error("tam nested: failed to allocate backend");
		return NULL;
	}

	tp_hw_backend_init(&backend->wlr, &tp_nested_backend_impl);
	backend->event_loop = output_loop;
	backend->loop = loop;
	tp_list_init(&backend->outputs);
	tp_list_init(&backend->seats);
	tp_list_init(&backend->buffers);
	backend->requested_outputs = parse_wl_outputs_env();

	struct tam_wire_error err;
	int fd = tam_wire_connect(&err);
	if (fd < 0) {
		tam_log_error("tam nested: could not connect to remote "
			"display: %s", err.message);
		tp_hw_backend_finish(&backend->wlr);
		free(backend);
		return NULL;
	}
	backend->wire = tam_wire_create(fd, TAM_WIRE_CLIENT, &err);
	if (backend->wire == NULL) {
		tam_log_error("tam nested: tam_wire_create failed: %s",
			err.message);
		close(fd);
		tp_hw_backend_finish(&backend->wlr);
		free(backend);
		return NULL;
	}

	backend->registry_id = tp_nested_wire_new_object(backend,
		&tam_wire_registry_interface, 1u, backend);
	if (backend->registry_id == 0u)
		goto error_wire;
	{
		union tam_wire_arg args[1];
		args[0].n = backend->registry_id;
		if (tp_nested_wire_send(backend, 1u, 1u /* get_registry */,
				args, 1u) < 0)
			goto error_wire;
	}
	if (tp_nested_wire_flush(backend) < 0)
		goto error_wire;
	if (!tp_nested_wire_roundtrip(backend, TP_NESTED_PUMP_TIMEOUT_MS))
		goto error_wire;

	if (backend->compositor_id == 0u || backend->xdg_wm_base_id == 0u ||
			backend->shm_id == 0u) {
		tam_log_error("tam nested: parent missing "
			"compositor/xdg_wm_base/shm");
		goto error_wire;
	}
	if (!tp_nested_wire_roundtrip(backend, TP_NESTED_PUMP_TIMEOUT_MS))
		goto error_wire;
	backend->wlr.buffer_caps = TP_HW_BUFFER_CAP_SHM;

	if (!tp_nested_wire_watch(backend)) {
		tam_log_error("tam nested: failed to add remote display fd");
		goto error_wire;
	}

#ifndef TP_NATIVE_PRODUCTION
	backend->event_loop_destroy.notify = handle_event_loop_destroy;
	wl_event_loop_add_destroy_listener(output_loop, &backend->event_loop_destroy);
#endif

	tam_log_info("nested: tam (SHM, %zu outputs pending)",
		backend->requested_outputs);
	return &backend->wlr;

error_wire: {
	struct tp_nested_seat *seat, *tmp;
	tp_list_for_each_safe(seat, tmp, &backend->seats, link)
		tp_nested_seat_destroy(seat);
	tp_hw_drm_format_set_finish(&backend->shm_format_set);
	tam_wire_destroy(backend->wire);
	backend->wire = NULL;
	tp_hw_backend_finish(&backend->wlr);
	free(backend);
	return NULL;
}
}
