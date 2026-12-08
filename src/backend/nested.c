/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own nested Wayland test backend (P6 0.7.28): TAM_PANE_NESTED=wlr|tam (default tam). */
#include "tam-pane/nested.h"

#include <drm_fourcc.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <tam.h>
#include <wayland-client.h>
#include <wlr/backend/interface.h>
#include <wlr/backend/wayland.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/interfaces/wlr_pointer.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_pointer.h>

#include "xdg-shell-client-protocol.h"

#define TP_NESTED_DEFAULT_WIDTH 1280
#define TP_NESTED_DEFAULT_HEIGHT 720

static const uint32_t TP_NESTED_SUPPORTED_STATE =
	WLR_OUTPUT_STATE_BACKEND_OPTIONAL |
	WLR_OUTPUT_STATE_BUFFER |
	WLR_OUTPUT_STATE_ENABLED |
	WLR_OUTPUT_STATE_MODE |
	WLR_OUTPUT_STATE_DAMAGE;

struct tp_nested_backend;
struct tp_nested_output;
struct tp_nested_seat;
struct tp_nested_pointer;
struct tp_nested_buffer;

struct tp_nested_buffer {
	struct wl_list link;
	struct tp_nested_backend *backend;
	struct wlr_buffer *buffer;
	struct wl_buffer *wl_buffer;
	struct wl_listener buffer_destroy;
	bool released;
};

struct tp_nested_pointer {
	struct wlr_pointer wlr;
	struct tp_nested_seat *seat;
	struct tp_nested_output *output;
	struct wl_list link;
	struct wl_listener output_destroy;
	int32_t axis_discrete;
	enum wl_pointer_axis_source axis_source;
	enum wl_pointer_axis_relative_direction axis_relative_direction;
};

struct tp_nested_seat {
	struct tp_nested_backend *backend;
	struct wl_seat *wl_seat;
	struct wl_pointer *wl_pointer;
	struct wl_keyboard *wl_keyboard;
	struct wl_list pointers;
	struct tp_nested_pointer *active_pointer;
	struct wlr_keyboard wlr_keyboard;
	bool keyboard_inited;
	char *name;
	uint32_t global_name;
	struct wl_list link;
};

struct tp_nested_output {
	struct wlr_output wlr;
	struct tp_nested_backend *backend;
	struct wl_list link;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *xdg_toplevel;
	struct wl_callback *frame_callback;
	struct wl_event_source *present_idle;
	struct wl_surface *cursor_surface;
	struct tp_nested_pointer *cursor_pointer;
	uint32_t enter_serial;
	int cursor_hotspot_x;
	int cursor_hotspot_y;
	uint32_t pending_present_seq;
	bool present_pending;
	bool initialized;
	bool configured;
	bool has_configure_serial;
	uint32_t configure_serial;
	int32_t requested_width;
	int32_t requested_height;
	char *title;
	char *app_id;
};

struct tp_nested_backend {
	struct wlr_backend wlr;
	struct wl_event_loop *event_loop;
	struct wl_display *remote_display;
	bool own_remote_display;
	struct wl_event_queue *busy_loop_queue;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct xdg_wm_base *xdg_wm_base;
	struct wl_shm *shm;
	struct wl_event_source *remote_display_src;
	struct wl_listener event_loop_destroy;
	struct wl_list outputs;
	struct wl_list seats;
	struct wl_list buffers;
	struct wlr_drm_format_set shm_formats;
	size_t requested_outputs;
	bool started;
};

static const struct wlr_backend_impl tp_nested_backend_impl;
static const struct wlr_output_impl tp_nested_output_impl;
static const struct wlr_pointer_impl tp_nested_pointer_impl;
static const struct wlr_keyboard_impl tp_nested_keyboard_impl;
static const char *tp_nested_surface_tag = "tp_nested_output";
static size_t tp_nested_last_output_num;

static struct tp_nested_backend *backend_from_wlr(struct wlr_backend *wlr) {
	if (!wlr || wlr->impl != &tp_nested_backend_impl)
		return NULL;
	struct tp_nested_backend *b = wl_container_of(wlr, b, wlr);
	return b;
}

static struct tp_nested_output *output_from_wlr(struct wlr_output *wlr) {
	if (!wlr || wlr->impl != &tp_nested_output_impl)
		return NULL;
	struct tp_nested_output *o = wl_container_of(wlr, o, wlr);
	return o;
}

bool tp_nested_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_NESTED");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		if (out_use_tam)
			*out_use_tam = false;
		return true;
	}
	tam_log_error("unknown TAM_PANE_NESTED='%s' (expected 'wlr' or 'tam')",
		choice);
	return false;
}

bool tp_nested_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_nested_env_valid(&use_tam))
		return false;
	return use_tam;
}

bool tp_backend_is_tam_nested(const struct wlr_backend *backend) {
	return backend && backend->impl == &tp_nested_backend_impl;
}

bool tp_backend_is_nested(const struct wlr_backend *backend) {
	return tp_backend_is_tam_nested(backend) ||
		(backend && wlr_backend_is_wl((struct wlr_backend *)backend));
}

bool tp_output_is_tam_nested(const struct wlr_output *output) {
	return output && output->impl == &tp_nested_output_impl;
}

bool tp_output_is_nested(const struct wlr_output *output) {
	return tp_output_is_tam_nested(output) ||
		(output && wlr_output_is_wl((struct wlr_output *)output));
}

bool tp_input_device_is_tam_nested(const struct wlr_input_device *device) {
	if (!device)
		return false;
	switch (device->type) {
	case WLR_INPUT_DEVICE_POINTER: {
		struct wlr_pointer *pointer = wlr_pointer_from_input_device(
			(struct wlr_input_device *)device);
		return pointer && pointer->impl == &tp_nested_pointer_impl;
	}
	case WLR_INPUT_DEVICE_KEYBOARD: {
		struct wlr_keyboard *keyboard = wlr_keyboard_from_input_device(
			(struct wlr_input_device *)device);
		return keyboard && keyboard->impl == &tp_nested_keyboard_impl;
	}
	default:
		return false;
	}
}

bool tp_input_device_is_nested(const struct wlr_input_device *device) {
	return tp_input_device_is_tam_nested(device) ||
		(device && wlr_input_device_is_wl((struct wlr_input_device *)device));
}

struct wl_display *tp_nested_backend_get_remote_display(
	struct wlr_backend *backend) {
	struct tp_nested_backend *tam = backend_from_wlr(backend);
	if (tam)
		return tam->remote_display;
	if (backend && wlr_backend_is_wl(backend))
		return wlr_wl_backend_get_remote_display(backend);
	return NULL;
}

struct wl_surface *tp_nested_output_get_surface(struct wlr_output *output) {
	struct tp_nested_output *tam = output_from_wlr(output);
	if (tam)
		return tam->surface;
	if (output && wlr_output_is_wl(output))
		return wlr_wl_output_get_surface(output);
	return NULL;
}

static uint32_t drm_to_wl_shm(uint32_t drm) {
	if (drm == DRM_FORMAT_ARGB8888)
		return WL_SHM_FORMAT_ARGB8888;
	if (drm == DRM_FORMAT_XRGB8888)
		return WL_SHM_FORMAT_XRGB8888;
	return drm;
}

static uint32_t wl_shm_to_drm(uint32_t shm) {
	if (shm == WL_SHM_FORMAT_ARGB8888)
		return DRM_FORMAT_ARGB8888;
	if (shm == WL_SHM_FORMAT_XRGB8888)
		return DRM_FORMAT_XRGB8888;
	return shm;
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

static bool output_pending_enabled(struct wlr_output *output,
	const struct wlr_output_state *state) {
	if (state->committed & WLR_OUTPUT_STATE_ENABLED)
		return state->enabled;
	return output->enabled;
}

static void pending_resolution(struct wlr_output *output,
	const struct wlr_output_state *state, int *width, int *height) {
	if (state->committed & WLR_OUTPUT_STATE_MODE) {
		*width = state->custom_mode.width;
		*height = state->custom_mode.height;
		return;
	}
	*width = output->width;
	*height = output->height;
}

static int64_t now_msec(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static struct tp_nested_output *output_from_surface(
	struct tp_nested_backend *backend, struct wl_surface *surface) {
	if (!surface ||
		wl_proxy_get_tag((struct wl_proxy *)surface) != &tp_nested_surface_tag)
		return NULL;
	struct tp_nested_output *output = wl_surface_get_user_data(surface);
	if (!output || output->backend != backend)
		return NULL;
	return output;
}

static void destroy_nested_buffer(struct tp_nested_buffer *buffer) {
	if (!buffer)
		return;
	wl_list_remove(&buffer->buffer_destroy.link);
	wl_list_remove(&buffer->link);
	wl_buffer_destroy(buffer->wl_buffer);
	if (!buffer->released)
		wlr_buffer_unlock(buffer->buffer);
	free(buffer);
}

static void buffer_handle_release(void *data, struct wl_buffer *wl_buffer) {
	(void)wl_buffer;
	struct tp_nested_buffer *buffer = data;
	if (buffer->released)
		return;
	buffer->released = true;
	wlr_buffer_unlock(buffer->buffer);
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_handle_release,
};

static void buffer_handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_nested_buffer *buffer =
		wl_container_of(listener, buffer, buffer_destroy);
	destroy_nested_buffer(buffer);
}

static bool test_shm_buffer(struct tp_nested_backend *backend,
	struct wlr_buffer *wlr_buffer) {
	struct wlr_shm_attributes shm;
	if (!wlr_buffer_get_shm(wlr_buffer, &shm))
		return false;
	return wlr_drm_format_set_has(&backend->shm_formats, shm.format,
		DRM_FORMAT_MOD_INVALID);
}

static struct wl_buffer *import_shm(struct tp_nested_backend *backend,
	struct wlr_shm_attributes *shm) {
	uint32_t size = (uint32_t)shm->stride * (uint32_t)shm->height;
	struct wl_shm_pool *pool = wl_shm_create_pool(backend->shm, shm->fd,
		(int32_t)(shm->offset + size));
	if (!pool)
		return NULL;
	struct wl_buffer *wl_buffer = wl_shm_pool_create_buffer(pool,
		(int32_t)shm->offset, shm->width, shm->height, shm->stride,
		drm_to_wl_shm(shm->format));
	wl_shm_pool_destroy(pool);
	return wl_buffer;
}

static struct tp_nested_buffer *get_or_create_buffer(
	struct tp_nested_backend *backend, struct wlr_buffer *wlr_buffer) {
	struct tp_nested_buffer *buffer;
	wl_list_for_each(buffer, &backend->buffers, link) {
		if (buffer->buffer == wlr_buffer && buffer->released) {
			buffer->released = false;
			wlr_buffer_lock(wlr_buffer);
			return buffer;
		}
	}

	if (!test_shm_buffer(backend, wlr_buffer))
		return NULL;

	struct wlr_shm_attributes shm;
	if (!wlr_buffer_get_shm(wlr_buffer, &shm))
		return NULL;
	struct wl_buffer *wl_buffer = import_shm(backend, &shm);
	if (!wl_buffer)
		return NULL;

	buffer = calloc(1, sizeof(*buffer));
	if (!buffer) {
		wl_buffer_destroy(wl_buffer);
		return NULL;
	}
	buffer->backend = backend;
	buffer->wl_buffer = wl_buffer;
	buffer->buffer = wlr_buffer_lock(wlr_buffer);
	wl_list_insert(&backend->buffers, &buffer->link);
	wl_buffer_add_listener(wl_buffer, &buffer_listener, buffer);
	buffer->buffer_destroy.notify = buffer_handle_destroy;
	wl_signal_add(&wlr_buffer->events.destroy, &buffer->buffer_destroy);
	return buffer;
}

static void clear_present_idle(struct tp_nested_output *output) {
	if (output->present_idle) {
		wl_event_source_remove(output->present_idle);
		output->present_idle = NULL;
	}
	output->present_pending = false;
}

static void on_present_idle(void *data) {
	struct tp_nested_output *output = data;
	output->present_idle = NULL;
	if (!output->present_pending)
		return;
	output->present_pending = false;
	struct wlr_output_event_present event = {
		.commit_seq = output->pending_present_seq,
		.presented = true,
	};
	wlr_output_send_present(&output->wlr, &event);
}

static void defer_present(struct tp_nested_output *output, uint32_t commit_seq) {
	output->pending_present_seq = commit_seq;
	output->present_pending = true;
	if (output->present_idle)
		return;
	output->present_idle = wl_event_loop_add_idle(output->backend->event_loop,
		on_present_idle, output);
}

static void damage_surface(struct wl_surface *surface,
	const pixman_region32_t *damage) {
	if (!damage) {
		wl_surface_damage_buffer(surface, 0, 0, INT32_MAX, INT32_MAX);
		return;
	}
	int rects_len = 0;
	const pixman_box32_t *rects = pixman_region32_rectangles(damage, &rects_len);
	for (int i = 0; i < rects_len; i++) {
		const pixman_box32_t *r = &rects[i];
		wl_surface_damage_buffer(surface, r->x1, r->y1,
			r->x2 - r->x1, r->y2 - r->y1);
	}
}

static void update_output_cursor(struct tp_nested_output *output) {
	struct tp_nested_pointer *pointer = output->cursor_pointer;
	if (!pointer || !output->enter_serial)
		return;
	wl_pointer_set_cursor(pointer->seat->wl_pointer, output->enter_serial,
		output->cursor_surface, output->cursor_hotspot_x,
		output->cursor_hotspot_y);
}

static void frame_callback_done(void *data, struct wl_callback *cb,
	uint32_t time) {
	(void)time;
	struct tp_nested_output *output = data;
	if (cb == NULL)
		return;
	if (output->frame_callback == cb) {
		wl_callback_destroy(cb);
		output->frame_callback = NULL;
	}
	wlr_output_send_frame(&output->wlr);
}

static const struct wl_callback_listener frame_listener = {
	.done = frame_callback_done,
};

static bool output_test(struct wlr_output *wlr_output,
	const struct wlr_output_state *state) {
	struct tp_nested_output *output = output_from_wlr(wlr_output);
	if (!output)
		return false;

	uint32_t unsupported = state->committed & ~TP_NESTED_SUPPORTED_STATE;
	if (unsupported != 0)
		return false;

	if (state->committed & WLR_OUTPUT_STATE_MODE) {
		if (state->mode_type != WLR_OUTPUT_STATE_MODE_CUSTOM)
			return false;
		if (state->custom_mode.refresh != 0)
			return false;
	}

	if (state->committed & WLR_OUTPUT_STATE_BUFFER) {
		int pending_width = 0, pending_height = 0;
		pending_resolution(wlr_output, state, &pending_width, &pending_height);
		if (state->buffer->width != pending_width ||
				state->buffer->height != pending_height)
			return false;
		if (!test_shm_buffer(output->backend, state->buffer))
			return false;
	}

	return true;
}

static bool output_commit(struct wlr_output *wlr_output,
	const struct wlr_output_state *state) {
	struct tp_nested_output *output = output_from_wlr(wlr_output);
	if (!output || !output_test(wlr_output, state))
		return false;

	struct tp_nested_backend *backend = output->backend;
	bool pending_enabled = output_pending_enabled(wlr_output, state);

	if (wlr_output->enabled && !pending_enabled) {
		wl_surface_attach(output->surface, NULL, 0, 0);
		wl_surface_commit(output->surface);
		output->initialized = false;
		output->configured = false;
		output->has_configure_serial = false;
		output->requested_width = output->requested_height = 0;
	} else if (pending_enabled && !output->initialized) {
		xdg_toplevel_set_title(output->xdg_toplevel,
			output->title ? output->title : "tam-pane");
		xdg_toplevel_set_app_id(output->xdg_toplevel,
			output->app_id ? output->app_id : "tam-pane");
		wl_surface_commit(output->surface);
		output->initialized = true;

		struct wl_event_queue *display_queue =
			wl_proxy_get_queue((struct wl_proxy *)backend->remote_display);
		wl_proxy_set_queue((struct wl_proxy *)output->xdg_surface,
			backend->busy_loop_queue);
		wl_proxy_set_queue((struct wl_proxy *)output->xdg_toplevel,
			backend->busy_loop_queue);
		wl_display_flush(backend->remote_display);
		while (!output->configured) {
			if (wl_display_dispatch_queue(backend->remote_display,
					backend->busy_loop_queue) < 0)
				break;
		}
		wl_proxy_set_queue((struct wl_proxy *)output->xdg_surface,
			display_queue);
		wl_proxy_set_queue((struct wl_proxy *)output->xdg_toplevel,
			display_queue);
		if (!output->configured)
			return false;
	}

	if (state->committed & WLR_OUTPUT_STATE_BUFFER) {
		struct tp_nested_buffer *buffer =
			get_or_create_buffer(backend, state->buffer);
		if (!buffer)
			return false;
		const pixman_region32_t *damage = NULL;
		if (state->committed & WLR_OUTPUT_STATE_DAMAGE)
			damage = &state->damage;
		wl_surface_attach(output->surface, buffer->wl_buffer, 0, 0);
		damage_surface(output->surface, damage);
	}

	if (pending_enabled) {
		if (output->frame_callback)
			wl_callback_destroy(output->frame_callback);
		output->frame_callback = wl_surface_frame(output->surface);
		wl_callback_add_listener(output->frame_callback, &frame_listener,
			output);

		if (output->has_configure_serial) {
			xdg_surface_ack_configure(output->xdg_surface,
				output->configure_serial);
			output->has_configure_serial = false;
		}

		wl_surface_commit(output->surface);
		defer_present(output, wlr_output->commit_seq + 1);
	}

	wl_display_flush(backend->remote_display);
	return true;
}

static bool output_set_cursor(struct wlr_output *wlr_output,
	struct wlr_buffer *wlr_buffer, int hotspot_x, int hotspot_y) {
	struct tp_nested_output *output = output_from_wlr(wlr_output);
	if (!output)
		return false;

	output->cursor_hotspot_x = hotspot_x;
	output->cursor_hotspot_y = hotspot_y;
	if (!output->cursor_surface) {
		output->cursor_surface =
			wl_compositor_create_surface(output->backend->compositor);
		if (!output->cursor_surface)
			return false;
	}

	if (wlr_buffer) {
		struct tp_nested_buffer *buffer =
			get_or_create_buffer(output->backend, wlr_buffer);
		if (!buffer)
			return false;
		wl_surface_attach(output->cursor_surface, buffer->wl_buffer, 0, 0);
		wl_surface_damage_buffer(output->cursor_surface, 0, 0,
			INT32_MAX, INT32_MAX);
		wl_surface_commit(output->cursor_surface);
	} else {
		wl_surface_attach(output->cursor_surface, NULL, 0, 0);
		wl_surface_commit(output->cursor_surface);
	}

	update_output_cursor(output);
	wl_display_flush(output->backend->remote_display);
	return true;
}

static bool output_move_cursor(struct wlr_output *wlr_output, int x, int y) {
	(void)wlr_output;
	(void)x;
	(void)y;
	return true;
}

static const struct wlr_drm_format_set *output_get_formats(
	struct wlr_output *wlr_output, uint32_t buffer_caps) {
	struct tp_nested_output *output = output_from_wlr(wlr_output);
	if (!output)
		return NULL;
	if (buffer_caps & WLR_BUFFER_CAP_SHM)
		return &output->backend->shm_formats;
	return NULL;
}

static void destroy_pointer(struct tp_nested_pointer *pointer);

static void output_destroy(struct wlr_output *wlr_output) {
	struct tp_nested_output *output = output_from_wlr(wlr_output);
	if (!output)
		return;

	clear_present_idle(output);
	wlr_output_finish(wlr_output);
	wl_list_remove(&output->link);

	if (output->cursor_surface)
		wl_surface_destroy(output->cursor_surface);
	if (output->frame_callback)
		wl_callback_destroy(output->frame_callback);
	if (output->xdg_toplevel)
		xdg_toplevel_destroy(output->xdg_toplevel);
	if (output->xdg_surface)
		xdg_surface_destroy(output->xdg_surface);
	if (output->surface)
		wl_surface_destroy(output->surface);
	wl_display_flush(output->backend->remote_display);

	free(output->title);
	free(output->app_id);
	free(output);
}

static const struct wlr_output_impl tp_nested_output_impl = {
	.destroy = output_destroy,
	.test = output_test,
	.commit = output_commit,
	.set_cursor = output_set_cursor,
	.move_cursor = output_move_cursor,
	.get_cursor_formats = output_get_formats,
	.get_primary_formats = output_get_formats,
};

static void xdg_surface_handle_configure(void *data,
	struct xdg_surface *xdg_surface, uint32_t serial) {
	struct tp_nested_output *output = data;
	(void)xdg_surface;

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

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_custom_mode(&state, req_width, req_height, 0);
	wlr_output_send_request_state(&output->wlr, &state);
	wlr_output_state_finish(&state);
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_handle_configure,
};

static void xdg_toplevel_handle_configure(void *data,
	struct xdg_toplevel *xdg_toplevel, int32_t width, int32_t height,
	struct wl_array *states) {
	(void)xdg_toplevel;
	(void)states;
	struct tp_nested_output *output = data;
	if (width > 0)
		output->requested_width = width;
	if (height > 0)
		output->requested_height = height;
}

static void xdg_toplevel_handle_close(void *data,
	struct xdg_toplevel *xdg_toplevel) {
	(void)xdg_toplevel;
	struct tp_nested_output *output = data;
	wlr_output_destroy(&output->wlr);
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
	.configure = xdg_toplevel_handle_configure,
	.close = xdg_toplevel_handle_close,
};

static void create_pointer_for_output(struct tp_nested_seat *seat,
	struct tp_nested_output *output);

static struct tp_nested_output *add_output(struct tp_nested_backend *backend) {
	if (!backend->compositor || !backend->xdg_wm_base)
		return NULL;

	struct wl_surface *surface = wl_compositor_create_surface(backend->compositor);
	if (!surface)
		return NULL;

	struct tp_nested_output *output = calloc(1, sizeof(*output));
	if (!output) {
		wl_surface_destroy(surface);
		return NULL;
	}
	output->backend = backend;
	output->surface = surface;
	output->title = strdup("tam-pane");
	output->app_id = strdup("tam-pane");
	if (!output->title || !output->app_id) {
		free(output->title);
		free(output->app_id);
		free(output);
		wl_surface_destroy(surface);
		return NULL;
	}

	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_custom_mode(&state, TP_NESTED_DEFAULT_WIDTH,
		TP_NESTED_DEFAULT_HEIGHT, 0);
	wlr_output_init(&output->wlr, &backend->wlr, &tp_nested_output_impl,
		backend->event_loop, &state);
	wlr_output_state_finish(&state);
	output->wlr.adaptive_sync_status = WLR_OUTPUT_ADAPTIVE_SYNC_ENABLED;

	size_t output_num = ++tp_nested_last_output_num;
	char name[64];
	snprintf(name, sizeof(name), "WL-%zu", output_num);
	wlr_output_set_name(&output->wlr, name);
	char description[128];
	snprintf(description, sizeof(description), "Wayland output %zu", output_num);
	wlr_output_set_description(&output->wlr, description);

	wl_proxy_set_tag((struct wl_proxy *)output->surface, &tp_nested_surface_tag);
	wl_surface_set_user_data(output->surface, output);

	output->xdg_surface =
		xdg_wm_base_get_xdg_surface(backend->xdg_wm_base, output->surface);
	if (!output->xdg_surface)
		goto error;
	output->xdg_toplevel = xdg_surface_get_toplevel(output->xdg_surface);
	if (!output->xdg_toplevel)
		goto error;
	xdg_surface_add_listener(output->xdg_surface, &xdg_surface_listener, output);
	xdg_toplevel_add_listener(output->xdg_toplevel, &xdg_toplevel_listener,
		output);

	wl_list_insert(&backend->outputs, &output->link);
	wl_display_flush(backend->remote_display);

	if (backend->started) {
		wl_signal_emit_mutable(&backend->wlr.events.new_output, &output->wlr);
		struct tp_nested_seat *seat;
		wl_list_for_each(seat, &backend->seats, link) {
			if (seat->wl_pointer)
				create_pointer_for_output(seat, output);
		}
	}

	return output;

error:
	wlr_output_destroy(&output->wlr);
	return NULL;
}

struct wlr_output *tp_nested_add_output(struct wlr_backend *backend) {
	if (!backend)
		return NULL;
	struct tp_nested_backend *tam = backend_from_wlr(backend);
	if (tam) {
		if (!tam->started) {
			tam->requested_outputs++;
			return NULL;
		}
		struct tp_nested_output *output = add_output(tam);
		return output ? &output->wlr : NULL;
	}
	if (wlr_backend_is_wl(backend))
		return wlr_wl_output_create(backend);
	tam_log_error("tp_nested_add_output: backend is not nested");
	return NULL;
}

static void pointer_output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_nested_pointer *pointer =
		wl_container_of(listener, pointer, output_destroy);
	destroy_pointer(pointer);
}

static void destroy_pointer(struct tp_nested_pointer *pointer) {
	if (!pointer)
		return;
	if (pointer->seat->active_pointer == pointer)
		pointer->seat->active_pointer = NULL;
	if (pointer->output && pointer->output->cursor_pointer == pointer) {
		pointer->output->cursor_pointer = NULL;
		pointer->output->enter_serial = 0;
	}
	wl_list_remove(&pointer->output_destroy.link);
	wl_list_remove(&pointer->link);
	/* wlr_pointer_finish frees output_name. */
	wlr_pointer_finish(&pointer->wlr);
	free(pointer);
}

static void create_pointer_for_output(struct tp_nested_seat *seat,
	struct tp_nested_output *output) {
	struct tp_nested_pointer *existing;
	wl_list_for_each(existing, &seat->pointers, link) {
		if (existing->output == output)
			return;
	}

	struct tp_nested_pointer *pointer = calloc(1, sizeof(*pointer));
	if (!pointer)
		return;

	char name[64];
	snprintf(name, sizeof(name), "wayland-pointer-%s",
		seat->name ? seat->name : "default");
	wlr_pointer_init(&pointer->wlr, &tp_nested_pointer_impl, name);
	pointer->wlr.output_name = strdup(output->wlr.name);
	pointer->seat = seat;
	pointer->output = output;
	pointer->output_destroy.notify = pointer_output_destroy;
	wl_signal_add(&output->wlr.events.destroy, &pointer->output_destroy);
	wl_list_insert(&seat->pointers, &pointer->link);
	wl_signal_emit_mutable(&seat->backend->wlr.events.new_input,
		&pointer->wlr.base);
}

static struct tp_nested_pointer *pointer_for_output(
	struct tp_nested_seat *seat, struct tp_nested_output *output) {
	struct tp_nested_pointer *pointer;
	wl_list_for_each(pointer, &seat->pointers, link) {
		if (pointer->output == output)
			return pointer;
	}
	return NULL;
}

static void pointer_handle_enter(void *data, struct wl_pointer *wl_pointer,
	uint32_t serial, struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)wl_pointer;
	(void)sx;
	(void)sy;
	struct tp_nested_seat *seat = data;
	if (!surface)
		return;
	struct tp_nested_output *output =
		output_from_surface(seat->backend, surface);
	if (!output)
		return;
	struct tp_nested_pointer *pointer = pointer_for_output(seat, output);
	seat->active_pointer = pointer;
	if (output->cursor_pointer && output->cursor_pointer != pointer)
		return;
	output->enter_serial = serial;
	output->cursor_pointer = pointer;
	update_output_cursor(output);
}

static void pointer_handle_leave(void *data, struct wl_pointer *wl_pointer,
	uint32_t serial, struct wl_surface *surface) {
	(void)wl_pointer;
	(void)serial;
	struct tp_nested_seat *seat = data;
	if (!surface)
		return;
	struct tp_nested_output *output =
		output_from_surface(seat->backend, surface);
	if (!output)
		return;
	if (seat->active_pointer && seat->active_pointer->output == output)
		seat->active_pointer = NULL;
	if (output->cursor_pointer && output->cursor_pointer->seat == seat) {
		output->enter_serial = 0;
		output->cursor_pointer = NULL;
	}
}

static void pointer_handle_motion(void *data, struct wl_pointer *wl_pointer,
	uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
	(void)wl_pointer;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	struct wlr_output *wlr_output = &pointer->output->wlr;
	struct wlr_pointer_motion_absolute_event event = {
		.pointer = &pointer->wlr,
		.time_msec = time,
		.x = wl_fixed_to_double(sx) / (double)wlr_output->width,
		.y = wl_fixed_to_double(sy) / (double)wlr_output->height,
	};
	wl_signal_emit_mutable(&pointer->wlr.events.motion_absolute, &event);
}

static void pointer_handle_button(void *data, struct wl_pointer *wl_pointer,
	uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	(void)wl_pointer;
	(void)serial;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	struct wlr_pointer_button_event event = {
		.pointer = &pointer->wlr,
		.button = button,
		.state = state,
		.time_msec = time,
	};
	wlr_pointer_notify_button(&pointer->wlr, &event);
}

static void pointer_handle_axis(void *data, struct wl_pointer *wl_pointer,
	uint32_t time, uint32_t axis, wl_fixed_t value) {
	(void)wl_pointer;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	struct wlr_pointer_axis_event event = {
		.pointer = &pointer->wlr,
		.delta = wl_fixed_to_double(value),
		.delta_discrete = pointer->axis_discrete,
		.orientation = axis,
		.time_msec = time,
		.source = pointer->axis_source,
		.relative_direction = pointer->axis_relative_direction,
	};
	wl_signal_emit_mutable(&pointer->wlr.events.axis, &event);
	pointer->axis_discrete = 0;
}

static void pointer_handle_frame(void *data, struct wl_pointer *wl_pointer) {
	(void)wl_pointer;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	wl_signal_emit_mutable(&pointer->wlr.events.frame, NULL);
}

static void pointer_handle_axis_source(void *data, struct wl_pointer *wl_pointer,
	uint32_t axis_source) {
	(void)wl_pointer;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	pointer->axis_source = axis_source;
}

static void pointer_handle_axis_stop(void *data, struct wl_pointer *wl_pointer,
	uint32_t time, uint32_t axis) {
	(void)wl_pointer;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	struct wlr_pointer_axis_event event = {
		.pointer = &pointer->wlr,
		.delta = 0,
		.delta_discrete = 0,
		.orientation = axis,
		.time_msec = time,
		.source = pointer->axis_source,
	};
	wl_signal_emit_mutable(&pointer->wlr.events.axis, &event);
}

static void pointer_handle_axis_discrete(void *data,
	struct wl_pointer *wl_pointer, uint32_t axis, int32_t discrete) {
	(void)wl_pointer;
	(void)axis;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	pointer->axis_discrete = discrete * WLR_POINTER_AXIS_DISCRETE_STEP;
}

static void pointer_handle_axis_value120(void *data,
	struct wl_pointer *wl_pointer, uint32_t axis, int32_t value120) {
	(void)wl_pointer;
	(void)axis;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	pointer->axis_discrete = value120;
}

static void pointer_handle_axis_relative_direction(void *data,
	struct wl_pointer *wl_pointer, uint32_t axis, uint32_t direction) {
	(void)wl_pointer;
	(void)axis;
	struct tp_nested_seat *seat = data;
	struct tp_nested_pointer *pointer = seat->active_pointer;
	if (!pointer)
		return;
	pointer->axis_relative_direction = direction;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_handle_enter,
	.leave = pointer_handle_leave,
	.motion = pointer_handle_motion,
	.button = pointer_handle_button,
	.axis = pointer_handle_axis,
	.frame = pointer_handle_frame,
	.axis_source = pointer_handle_axis_source,
	.axis_stop = pointer_handle_axis_stop,
	.axis_discrete = pointer_handle_axis_discrete,
	.axis_value120 = pointer_handle_axis_value120,
	.axis_relative_direction = pointer_handle_axis_relative_direction,
};

static const struct wlr_pointer_impl tp_nested_pointer_impl = {
	.name = "tp-nested-pointer",
};

static void finish_seat_pointer(struct tp_nested_seat *seat) {
	if (!seat->wl_pointer)
		return;
	wl_pointer_release(seat->wl_pointer);
	seat->wl_pointer = NULL;
	struct tp_nested_pointer *pointer, *tmp;
	wl_list_for_each_safe(pointer, tmp, &seat->pointers, link)
		destroy_pointer(pointer);
}

static void init_seat_pointer(struct tp_nested_seat *seat) {
	wl_list_init(&seat->pointers);
	struct tp_nested_output *output;
	wl_list_for_each(output, &seat->backend->outputs, link)
		create_pointer_for_output(seat, output);
	wl_pointer_add_listener(seat->wl_pointer, &pointer_listener, seat);
}

static void keyboard_handle_keymap(void *data, struct wl_keyboard *wl_keyboard,
	uint32_t format, int32_t fd, uint32_t size) {
	(void)data;
	(void)wl_keyboard;
	(void)format;
	(void)size;
	close(fd);
}

static void keyboard_handle_enter(void *data, struct wl_keyboard *wl_keyboard,
	uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
	(void)wl_keyboard;
	(void)serial;
	(void)surface;
	struct wlr_keyboard *keyboard = data;
	int64_t time_msec = now_msec();
	uint32_t *keycode_ptr;
	wl_array_for_each(keycode_ptr, keys) {
		struct wlr_keyboard_key_event event = {
			.keycode = *keycode_ptr,
			.state = WL_KEYBOARD_KEY_STATE_PRESSED,
			.time_msec = (uint32_t)time_msec,
			.update_state = false,
		};
		wlr_keyboard_notify_key(keyboard, &event);
	}
}

static void keyboard_handle_leave(void *data, struct wl_keyboard *wl_keyboard,
	uint32_t serial, struct wl_surface *surface) {
	(void)wl_keyboard;
	(void)serial;
	(void)surface;
	struct wlr_keyboard *keyboard = data;
	int64_t time_msec = now_msec();
	while (keyboard->num_keycodes > 0) {
		struct wlr_keyboard_key_event event = {
			.keycode = keyboard->keycodes[keyboard->num_keycodes - 1],
			.state = WL_KEYBOARD_KEY_STATE_RELEASED,
			.time_msec = (uint32_t)time_msec,
			.update_state = false,
		};
		wlr_keyboard_notify_key(keyboard, &event);
	}
}

static void keyboard_handle_key(void *data, struct wl_keyboard *wl_keyboard,
	uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)wl_keyboard;
	(void)serial;
	struct wlr_keyboard *keyboard = data;
	struct wlr_keyboard_key_event event = {
		.keycode = key,
		.state = state,
		.time_msec = time,
		.update_state = false,
	};
	wlr_keyboard_notify_key(keyboard, &event);
}

static void keyboard_handle_modifiers(void *data, struct wl_keyboard *wl_keyboard,
	uint32_t serial, uint32_t mods_depressed, uint32_t mods_latched,
	uint32_t mods_locked, uint32_t group) {
	(void)wl_keyboard;
	(void)serial;
	struct wlr_keyboard *keyboard = data;
	wlr_keyboard_notify_modifiers(keyboard, mods_depressed, mods_latched,
		mods_locked, group);
}

static void keyboard_handle_repeat_info(void *data,
	struct wl_keyboard *wl_keyboard, int32_t rate, int32_t delay) {
	(void)data;
	(void)wl_keyboard;
	(void)rate;
	(void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_handle_keymap,
	.enter = keyboard_handle_enter,
	.leave = keyboard_handle_leave,
	.key = keyboard_handle_key,
	.modifiers = keyboard_handle_modifiers,
	.repeat_info = keyboard_handle_repeat_info,
};

static const struct wlr_keyboard_impl tp_nested_keyboard_impl = {
	.name = "tp-nested-keyboard",
};

static void init_seat_keyboard(struct tp_nested_seat *seat) {
	char name[128];
	snprintf(name, sizeof(name), "wayland-keyboard-%s",
		seat->name ? seat->name : "default");
	wlr_keyboard_init(&seat->wlr_keyboard, &tp_nested_keyboard_impl, name);
	wl_keyboard_add_listener(seat->wl_keyboard, &keyboard_listener,
		&seat->wlr_keyboard);
	seat->keyboard_inited = true;
	wl_signal_emit_mutable(&seat->backend->wlr.events.new_input,
		&seat->wlr_keyboard.base);
}

static void destroy_seat(struct tp_nested_seat *seat) {
	if (seat->wl_pointer)
		finish_seat_pointer(seat);
	if (seat->wl_keyboard) {
		wl_keyboard_release(seat->wl_keyboard);
		if (seat->keyboard_inited)
			wlr_keyboard_finish(&seat->wlr_keyboard);
		seat->wl_keyboard = NULL;
	}
	if (seat->wl_seat)
		wl_seat_destroy(seat->wl_seat);
	wl_list_remove(&seat->link);
	free(seat->name);
	free(seat);
}

static void seat_handle_capabilities(void *data, struct wl_seat *wl_seat,
	uint32_t caps) {
	struct tp_nested_seat *seat = data;

	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !seat->wl_pointer) {
		seat->wl_pointer = wl_seat_get_pointer(wl_seat);
		init_seat_pointer(seat);
	}
	if (!(caps & WL_SEAT_CAPABILITY_POINTER) && seat->wl_pointer)
		finish_seat_pointer(seat);

	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !seat->wl_keyboard) {
		seat->wl_keyboard = wl_seat_get_keyboard(wl_seat);
		if (seat->backend->started)
			init_seat_keyboard(seat);
	}
	if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && seat->wl_keyboard) {
		wl_keyboard_release(seat->wl_keyboard);
		if (seat->keyboard_inited) {
			wlr_keyboard_finish(&seat->wlr_keyboard);
			seat->keyboard_inited = false;
		}
		seat->wl_keyboard = NULL;
	}
}

static void seat_handle_name(void *data, struct wl_seat *wl_seat,
	const char *name) {
	(void)wl_seat;
	struct tp_nested_seat *seat = data;
	free(seat->name);
	seat->name = strdup(name);
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_handle_capabilities,
	.name = seat_handle_name,
};

static void xdg_wm_base_ping(void *data, struct xdg_wm_base *xdg_wm_base,
	uint32_t serial) {
	(void)data;
	xdg_wm_base_pong(xdg_wm_base, serial);
}

static const struct xdg_wm_base_listener xdg_wm_base_listener = {
	.ping = xdg_wm_base_ping,
};

static void shm_handle_format(void *data, struct wl_shm *shm, uint32_t format) {
	(void)shm;
	struct tp_nested_backend *backend = data;
	wlr_drm_format_set_add(&backend->shm_formats, wl_shm_to_drm(format),
		DRM_FORMAT_MOD_INVALID);
}

static const struct wl_shm_listener shm_listener = {
	.format = shm_handle_format,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *iface, uint32_t version) {
	struct tp_nested_backend *backend = data;
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		uint32_t ver = version < 4 ? version : 4;
		backend->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, ver);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		uint32_t ver = version < 2 ? version : 2;
		backend->xdg_wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, ver);
		xdg_wm_base_add_listener(backend->xdg_wm_base, &xdg_wm_base_listener,
			backend);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		uint32_t ver = version < 2 ? version : 2;
		backend->shm = wl_registry_bind(registry, name, &wl_shm_interface, ver);
		wl_shm_add_listener(backend->shm, &shm_listener, backend);
	} else if (strcmp(iface, wl_seat_interface.name) == 0) {
		uint32_t ver = version < 8 ? version : 8;
		struct wl_seat *wl_seat = wl_registry_bind(registry, name,
			&wl_seat_interface, ver);
		struct tp_nested_seat *seat = calloc(1, sizeof(*seat));
		if (!seat) {
			wl_seat_destroy(wl_seat);
			return;
		}
		seat->backend = backend;
		seat->wl_seat = wl_seat;
		seat->global_name = name;
		seat->name = strdup("default");
		wl_list_init(&seat->pointers);
		wl_list_insert(&backend->seats, &seat->link);
		wl_seat_add_listener(wl_seat, &seat_listener, seat);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
	uint32_t name) {
	(void)registry;
	struct tp_nested_backend *backend = data;
	struct tp_nested_seat *seat, *tmp;
	wl_list_for_each_safe(seat, tmp, &backend->seats, link) {
		if (seat->global_name == name) {
			destroy_seat(seat);
			break;
		}
	}
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static int dispatch_remote(int fd, uint32_t mask, void *data) {
	(void)fd;
	struct tp_nested_backend *backend = data;
	int count = 0;
	if (mask & WL_EVENT_READABLE)
		count = wl_display_dispatch(backend->remote_display);
	if (mask & WL_EVENT_WRITABLE)
		wl_display_flush(backend->remote_display);
	if (mask == 0) {
		count = wl_display_dispatch_pending(backend->remote_display);
		wl_display_flush(backend->remote_display);
	}
	if (!(mask & WL_EVENT_READABLE) &&
			(mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))) {
		tam_log_error("nested: disconnected from remote Wayland display");
		wlr_backend_destroy(&backend->wlr);
		return 0;
	}
	if (count < 0) {
		tam_log_error("nested: failed to dispatch remote Wayland display");
		wlr_backend_destroy(&backend->wlr);
		return 0;
	}
	return count;
}

static bool backend_start(struct wlr_backend *wlr) {
	struct tp_nested_backend *backend = backend_from_wlr(wlr);
	if (!backend)
		return false;

	tam_log_info("Starting nested Wayland backend");
	backend->started = true;

	struct tp_nested_seat *seat;
	wl_list_for_each(seat, &backend->seats, link) {
		if (seat->wl_keyboard && !seat->keyboard_inited)
			init_seat_keyboard(seat);
	}

	for (size_t i = 0; i < backend->requested_outputs; ++i) {
		if (!add_output(backend))
			return false;
	}
	return true;
}

static void backend_destroy(struct wlr_backend *wlr) {
	struct tp_nested_backend *backend = backend_from_wlr(wlr);
	if (!backend)
		return;

	struct tp_nested_output *output, *tmp_output;
	wl_list_for_each_safe(output, tmp_output, &backend->outputs, link)
		wlr_output_destroy(&output->wlr);

	while (!wl_list_empty(&backend->buffers)) {
		struct tp_nested_buffer *buffer =
			wl_container_of(backend->buffers.next, buffer, link);
		destroy_nested_buffer(buffer);
	}

	wlr_backend_finish(wlr);

	if (backend->event_loop_destroy.link.prev) {
		wl_list_remove(&backend->event_loop_destroy.link);
		backend->event_loop_destroy.link.prev = NULL;
	}
	if (backend->remote_display_src) {
		wl_event_source_remove(backend->remote_display_src);
		backend->remote_display_src = NULL;
	}

	wlr_drm_format_set_finish(&backend->shm_formats);

	struct tp_nested_seat *seat, *tmp_seat;
	wl_list_for_each_safe(seat, tmp_seat, &backend->seats, link)
		destroy_seat(seat);

	if (backend->shm)
		wl_shm_destroy(backend->shm);
	if (backend->xdg_wm_base)
		xdg_wm_base_destroy(backend->xdg_wm_base);
	if (backend->compositor)
		wl_compositor_destroy(backend->compositor);
	if (backend->registry)
		wl_registry_destroy(backend->registry);
	if (backend->remote_display)
		wl_display_flush(backend->remote_display);
	if (backend->busy_loop_queue)
		wl_event_queue_destroy(backend->busy_loop_queue);
	if (backend->own_remote_display && backend->remote_display)
		wl_display_disconnect(backend->remote_display);
	free(backend);
}

static const struct wlr_backend_impl tp_nested_backend_impl = {
	.start = backend_start,
	.destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct tp_nested_backend *backend =
		wl_container_of(listener, backend, event_loop_destroy);
	backend_destroy(&backend->wlr);
}

struct wlr_backend *tp_nested_backend_create(struct wl_event_loop *loop) {
	if (!loop)
		return NULL;

	struct tp_nested_backend *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		tam_log_error("tam nested: failed to allocate backend");
		return NULL;
	}

	wlr_backend_init(&backend->wlr, &tp_nested_backend_impl);
	backend->event_loop = loop;
	wl_list_init(&backend->outputs);
	wl_list_init(&backend->seats);
	wl_list_init(&backend->buffers);
	backend->requested_outputs = parse_wl_outputs_env();

	backend->remote_display = wl_display_connect(NULL);
	if (!backend->remote_display) {
		tam_log_error("tam nested: could not connect to remote display");
		free(backend);
		return NULL;
	}
	backend->own_remote_display = true;

	backend->busy_loop_queue = wl_display_create_queue(backend->remote_display);
	if (!backend->busy_loop_queue) {
		tam_log_error("tam nested: could not create event queue");
		goto error_display;
	}

	backend->registry = wl_display_get_registry(backend->remote_display);
	if (!backend->registry) {
		tam_log_error("tam nested: could not get remote registry");
		goto error_queue;
	}
	wl_registry_add_listener(backend->registry, &registry_listener, backend);
	wl_display_roundtrip(backend->remote_display);

	if (!backend->compositor || !backend->xdg_wm_base || !backend->shm) {
		tam_log_error("tam nested: parent missing compositor/xdg_wm_base/shm");
		goto error_registry;
	}
	wl_display_roundtrip(backend->remote_display);
	backend->wlr.buffer_caps = WLR_BUFFER_CAP_SHM;

	int fd = wl_display_get_fd(backend->remote_display);
	backend->remote_display_src = wl_event_loop_add_fd(loop, fd,
		WL_EVENT_READABLE, dispatch_remote, backend);
	if (!backend->remote_display_src) {
		tam_log_error("tam nested: failed to add remote display fd");
		goto error_registry;
	}
	wl_event_source_check(backend->remote_display_src);

	backend->event_loop_destroy.notify = handle_event_loop_destroy;
	wl_event_loop_add_destroy_listener(loop, &backend->event_loop_destroy);

	tam_log_info("nested: tam (SHM, %zu outputs pending)",
		backend->requested_outputs);
	return &backend->wlr;

error_registry:
	if (backend->shm)
		wl_shm_destroy(backend->shm);
	if (backend->xdg_wm_base)
		xdg_wm_base_destroy(backend->xdg_wm_base);
	if (backend->compositor)
		wl_compositor_destroy(backend->compositor);
	struct tp_nested_seat *seat, *tmp;
	wl_list_for_each_safe(seat, tmp, &backend->seats, link)
		destroy_seat(seat);
	wl_registry_destroy(backend->registry);
error_queue:
	wl_event_queue_destroy(backend->busy_loop_queue);
error_display:
	wl_display_disconnect(backend->remote_display);
	wlr_backend_finish(&backend->wlr);
	free(backend);
	return NULL;
}
