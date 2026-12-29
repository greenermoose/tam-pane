/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal shared state for the tam nested backend (P6 0.7.55).
 *
 * The backend is an SHM-only Wayland client: it connects to a parent
 * compositor over libtam-wire.a (client role) and presents each
 * wlr_output as an xdg-toplevel window. Modules:
 *   nested_wire.c  connection, registry binds, dispatch, pumps, sends
 *   nested_seat.c  wl_seat / wl_pointer / wl_keyboard bridge to wlr_input
 *   nested.c       backend/output lifecycle, buffer cache, host scale
 * Decisions in arch/nested.md.
 */
#ifndef TAM_PANE_NESTED_INTERNAL_H
#define TAM_PANE_NESTED_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <tam_loop.h>
#include "tam-pane/platform/native.h"
#include <tam_wire.h>

#define TP_NESTED_DEFAULT_WIDTH 1280
#define TP_NESTED_DEFAULT_HEIGHT 720
#define TP_NESTED_MAX_SHM_FORMATS 16u
#define TP_NESTED_DEFERRED_MAX 32u
#define TP_NESTED_PUMP_TIMEOUT_MS 2000

struct tp_nested_backend;
struct tp_nested_output;
struct tp_nested_seat;
struct tp_nested_pointer;
struct tp_nested_buffer;

struct tp_nested_buffer {
	struct tp_list link;
	struct tp_nested_backend *backend;
	struct tp_hw_buffer *buffer;
	uint32_t wl_buffer_id;
	struct tp_listener buffer_destroy;
	struct tp_hw_addon addon;
	bool has_addon;
	bool released;
};

struct tp_nested_pointer {
	struct tp_hw_pointer wlr;
	struct tp_nested_seat *seat;
	struct tp_nested_output *output;
	struct tp_list link;
	struct tp_listener output_destroy;
	int32_t axis_discrete;
	enum tp_hw_pointer_axis_source axis_source;
	enum tp_hw_pointer_axis_relative_direction axis_relative_direction;
};

struct tp_nested_seat {
	struct tp_nested_backend *backend;
	uint32_t wl_seat_id;
	uint32_t wl_pointer_id;
	uint32_t wl_keyboard_id;
	struct tp_list pointers;
	struct tp_nested_pointer *active_pointer;
	struct tp_hw_keyboard tp_hw_keyboard;
	bool keyboard_inited;
	char *name;
	uint32_t global_name;
	struct tp_list link;
};

struct tp_nested_output {
	struct tp_hw_output wlr;
	struct tp_nested_backend *backend;
	struct tp_list link;
	uint32_t surface_id;
	uint32_t xdg_surface_id;
	uint32_t xdg_toplevel_id;
	uint32_t frame_callback_id;
	const struct tp_region *frame_damage;
	uint32_t cursor_surface_id;
	uint32_t viewport_id;
	uint32_t fscale_id;
	uint32_t inhibitor_id; /* the parent leaves its shortcuts to us */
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
	/* Host fractional scale (nested.c owns the wire objects). */
	float host_scale;
	float pending_host_scale;
	bool has_pending_scale;
	void (*host_scale_cb)(void *data, struct tp_hw_output *output,
		float scale);
	void *host_scale_data;
};

/* A closure deferred while a configure/roundtrip pump runs, so seat
 * events are never applied reentrantly inside output_commit. String
 * and array payloads are deep-copied (they point into the wire
 * receive buffer); fds are taken at defer time. */
struct tp_nested_deferred {
	uint32_t object_id;
	uint16_t opcode;
	const struct tam_wire_interface *iface;
	uint16_t nargs;
	union tam_wire_arg args[TAM_WIRE_MAX_ARGS];
	char arg_types[TAM_WIRE_MAX_ARGS];
	char *strings[TAM_WIRE_MAX_ARGS];
	void *arrays[TAM_WIRE_MAX_ARGS];
	size_t array_lens[TAM_WIRE_MAX_ARGS];
	bool used;
};

struct tp_nested_backend {
	struct tp_hw_backend wlr;
	struct tp_hw_event_loop *event_loop; /* wlroots output ABI */
	tam_loop_t *loop;
	struct tam_wire *wire;
	bool wire_write_armed;
	bool remote_watched;
	struct tp_listener event_loop_destroy;
	uint32_t registry_id;
	uint32_t compositor_id;
	uint32_t compositor_version;
	uint32_t xdg_wm_base_id;
	uint32_t shm_id;
	uint32_t viewporter_id;
	uint32_t viewporter_global_name;
	uint32_t fscale_mgr_id;
	uint32_t fscale_mgr_global_name;
	uint32_t inhibit_mgr_id;
	uint32_t inhibit_mgr_global_name;
	struct tp_list outputs;
	struct tp_list seats;
	struct tp_list buffers;
	/* Still the wlroots type: wlr_output_impl.get_*_formats returns
	 * it until native tp_output lands in 0.7.56. Membership tests
	 * go through tp_nested_shm_format_supported. */
	struct tp_hw_drm_format_set shm_format_set;
	size_t requested_outputs;
	bool started;
	bool destroying;
	int dispatch_depth;
	bool pumping;
	bool sync_done;
	uint32_t sync_id;
	bool wire_broken;
	struct tp_nested_deferred deferred[TP_NESTED_DEFERRED_MAX];
	size_t deferred_head;
	size_t deferred_tail;
};

extern const struct tp_hw_backend_impl tp_nested_backend_impl;
extern const struct tp_hw_output_impl tp_nested_output_impl;
extern const struct tp_hw_pointer_impl tp_nested_pointer_impl;
extern const struct tp_hw_keyboard_impl tp_nested_keyboard_impl;

/* --- nested_wire.c --- */
size_t tp_nested_output_count_env(void);
struct tp_nested_backend *tp_nested_from_wlr(struct tp_hw_backend *wlr);
struct tp_nested_output *tp_nested_output_from_wlr(struct tp_hw_output *wlr);
int64_t tp_nested_now_msec(void);
uint32_t tp_nested_parent_version(struct tp_nested_backend *backend,
	uint32_t parent_id);
int tp_nested_wire_send(struct tp_nested_backend *backend, uint32_t object_id,
	uint16_t opcode, const union tam_wire_arg *args, size_t nargs);
int tp_nested_wire_flush(struct tp_nested_backend *backend);
uint32_t tp_nested_wire_new_object(struct tp_nested_backend *backend,
	const struct tam_wire_interface *iface, uint32_t version, void *data);
void tp_nested_wire_remove_object(struct tp_nested_backend *backend,
	uint32_t id);
void tp_nested_wire_dispatch(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure);
bool tp_nested_wire_roundtrip(struct tp_nested_backend *backend,
	int timeout_ms);
bool tp_nested_wire_pump_until_configured(struct tp_nested_backend *backend,
	struct tp_nested_output *output, int timeout_ms);
void tp_nested_wire_replay_deferred(struct tp_nested_backend *backend);
void tp_nested_wire_clear_deferred(struct tp_nested_backend *backend);
void tp_nested_wire_fire_pending_scales(struct tp_nested_backend *backend);
bool tp_nested_wire_flush_all(struct tp_nested_backend *backend);
/* Ask the parent for the keys and Meta-mouse of every output window. */
void tp_nested_inhibit_shortcuts(struct tp_nested_backend *backend);
void tp_nested_release_shortcuts(struct tp_nested_backend *backend,
	struct tp_nested_output *output);
bool tp_nested_wire_watch(struct tp_nested_backend *backend);
void tp_nested_wire_unwatch(struct tp_nested_backend *backend);

/* --- nested_seat.c --- */
void tp_nested_seat_event(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure);
void tp_nested_seat_destroy(struct tp_nested_seat *seat);
void tp_nested_seat_init_keyboard(struct tp_nested_seat *seat);
void tp_nested_seat_create_pointer_for_output(struct tp_nested_seat *seat,
	struct tp_nested_output *output);
void tp_nested_pointer_destroy(struct tp_nested_pointer *pointer);
struct tp_nested_output *tp_nested_output_from_surface(
	struct tp_nested_backend *backend, uint32_t surface_id);

/* --- nested.c --- */
void tp_nested_output_frame_done(struct tp_nested_output *output);
void tp_nested_output_xdg_configure(struct tp_nested_output *output,
	uint32_t serial);
void tp_nested_output_toplevel_configure(struct tp_nested_output *output,
	int32_t width, int32_t height);
void tp_nested_output_preferred_scale(struct tp_nested_output *output,
	uint32_t scale120);
void tp_nested_buffer_release(struct tp_nested_buffer *buffer);
void tp_nested_setup_host_scale_for_output(struct tp_nested_output *output);
struct tp_nested_buffer *tp_nested_get_or_create_buffer(
	struct tp_nested_backend *backend, struct tp_hw_buffer *tp_hw_buffer);
void tp_nested_destroy_buffer(struct tp_nested_buffer *buffer);
void tp_nested_update_output_cursor(struct tp_nested_output *output);
void tp_nested_clear_present_idle(struct tp_nested_output *output);
bool tp_nested_shm_format_supported(struct tp_nested_backend *backend,
	uint32_t drm_format);

#endif
