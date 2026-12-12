/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdio.h>
/* Nested seat bridge (P6 0.7.55): wl_seat/wl_pointer/wl_keyboard wire
 * events become wlr pointer/keyboard events. Ported from the
 * 0.7.29 libwayland-client handlers; opcodes per libtam generated
 * tables (wayland.xml). */
#include "nested_internal.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <tam.h>
#include <tam_wire.h>
#include <tam_wire_protocol.h>
#ifndef TP_NATIVE_PRODUCTION
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/interfaces/wlr_pointer.h>
#else
#include "tam-pane/platform/native.h"
#endif

const struct tp_hw_pointer_impl tp_nested_pointer_impl = {
	.name = "tp-nested-pointer",
};

const struct tp_hw_keyboard_impl tp_nested_keyboard_impl = {
	.name = "tp-nested-keyboard",
};

struct tp_nested_output *tp_nested_output_from_surface(
	struct tp_nested_backend *backend, uint32_t surface_id) {
	const struct tam_wire_object *obj =
		tam_wire_object_get(backend->wire, surface_id);
	if (obj == NULL || obj->iface != &tam_wire_surface_interface)
		return NULL;
	struct tp_nested_output *output = obj->data;
	if (output == NULL || output->backend != backend ||
			output->surface_id != surface_id)
		return NULL;
	return output;
}

static void pointer_output_destroy(struct tp_listener *listener, void *data) {
	(void)data;
	struct tp_nested_pointer *pointer =
		tp_container_of(listener, pointer, output_destroy);
	tp_nested_pointer_destroy(pointer);
}

void tp_nested_pointer_destroy(struct tp_nested_pointer *pointer) {
	if (!pointer)
		return;
	if (pointer->seat->active_pointer == pointer)
		pointer->seat->active_pointer = NULL;
	if (pointer->output && pointer->output->cursor_pointer == pointer) {
		pointer->output->cursor_pointer = NULL;
		pointer->output->enter_serial = 0;
	}
	tp_list_remove(&pointer->output_destroy.link);
	tp_list_remove(&pointer->link);
	/* wlr_pointer_finish frees output_name. */
	tp_hw_pointer_finish(&pointer->wlr);
	free(pointer);
}

void tp_nested_seat_create_pointer_for_output(struct tp_nested_seat *seat,
	struct tp_nested_output *output) {
	struct tp_nested_pointer *existing;
	tp_list_for_each(existing, &seat->pointers, link) {
		if (existing->output == output)
			return;
	}

	struct tp_nested_pointer *pointer = calloc(1, sizeof(*pointer));
	if (!pointer)
		return;

	char name[64];
	snprintf(name, sizeof(name), "wayland-pointer-%s",
		seat->name ? seat->name : "default");
	tp_hw_pointer_init(&pointer->wlr, &tp_nested_pointer_impl, name);
	pointer->wlr.output_name = strdup(output->wlr.name);
	pointer->seat = seat;
	pointer->output = output;
	pointer->output_destroy.notify = pointer_output_destroy;
	tp_signal_add(&output->wlr.events.destroy, &pointer->output_destroy);
	tp_list_insert(&seat->pointers, &pointer->link);
	tp_signal_emit_mutable(&seat->backend->wlr.events.new_input,
		&pointer->wlr.base);
}

static struct tp_nested_pointer *pointer_for_output(
	struct tp_nested_seat *seat, struct tp_nested_output *output) {
	struct tp_nested_pointer *pointer;
	tp_list_for_each(pointer, &seat->pointers, link) {
		if (pointer->output == output)
			return pointer;
	}
	return NULL;
}

static uint32_t seat_version(struct tp_nested_seat *seat) {
	return tp_nested_parent_version(seat->backend, seat->wl_seat_id);
}

static void finish_seat_pointer(struct tp_nested_seat *seat) {
	if (seat->wl_pointer_id == 0u)
		return;
	if (seat_version(seat) >= 3u)
		tp_nested_wire_send(seat->backend, seat->wl_pointer_id,
			1u /* release */, NULL, 0u);
	tp_nested_wire_remove_object(seat->backend, seat->wl_pointer_id);
	seat->wl_pointer_id = 0u;
	struct tp_nested_pointer *pointer, *tmp;
	tp_list_for_each_safe(pointer, tmp, &seat->pointers, link)
		tp_nested_pointer_destroy(pointer);
}

static void init_seat_pointer(struct tp_nested_seat *seat) {
	struct tp_nested_output *output;
	tp_list_for_each(output, &seat->backend->outputs, link)
		tp_nested_seat_create_pointer_for_output(seat, output);
}

void tp_nested_seat_init_keyboard(struct tp_nested_seat *seat) {
	char name[128];
	snprintf(name, sizeof(name), "wayland-keyboard-%s",
		seat->name ? seat->name : "default");
	tp_hw_keyboard_init(&seat->tp_hw_keyboard, &tp_nested_keyboard_impl, name);
	seat->keyboard_inited = true;
	tp_signal_emit_mutable(&seat->backend->wlr.events.new_input,
		&seat->tp_hw_keyboard.base);
}

void tp_nested_seat_destroy(struct tp_nested_seat *seat) {
	if (seat->wl_pointer_id != 0u)
		finish_seat_pointer(seat);
	if (seat->wl_keyboard_id != 0u) {
		if (seat_version(seat) >= 3u)
			tp_nested_wire_send(seat->backend, seat->wl_keyboard_id,
				0u /* release */, NULL, 0u);
		tp_nested_wire_remove_object(seat->backend, seat->wl_keyboard_id);
		if (seat->keyboard_inited)
			tp_hw_keyboard_finish(&seat->tp_hw_keyboard);
		seat->wl_keyboard_id = 0u;
		seat->keyboard_inited = false;
	}
	if (seat->wl_seat_id != 0u) {
		if (seat_version(seat) >= 5u)
			tp_nested_wire_send(seat->backend, seat->wl_seat_id,
				3u /* release */, NULL, 0u);
		tp_nested_wire_remove_object(seat->backend, seat->wl_seat_id);
		seat->wl_seat_id = 0u;
	}
	tp_list_remove(&seat->link);
	free(seat->name);
	free(seat);
}

static void seat_handle_capabilities(struct tp_nested_seat *seat,
	uint32_t caps) {
	struct tp_nested_backend *backend = seat->backend;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && seat->wl_pointer_id == 0u) {
		seat->wl_pointer_id = tp_nested_wire_new_object(backend,
			&tam_wire_pointer_interface, seat_version(seat), seat);
		if (seat->wl_pointer_id != 0u) {
			union tam_wire_arg args[1];
			args[0].n = seat->wl_pointer_id;
			if (tp_nested_wire_send(backend, seat->wl_seat_id, 0u,
					args, 1u) == 0)
				init_seat_pointer(seat);
			else {
				tp_nested_wire_remove_object(backend,
					seat->wl_pointer_id);
				seat->wl_pointer_id = 0u;
			}
		}
	}
	if (!(caps & WL_SEAT_CAPABILITY_POINTER) && seat->wl_pointer_id != 0u)
		finish_seat_pointer(seat);

	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && seat->wl_keyboard_id == 0u) {
		seat->wl_keyboard_id = tp_nested_wire_new_object(backend,
			&tam_wire_keyboard_interface, seat_version(seat), seat);
		if (seat->wl_keyboard_id != 0u) {
			union tam_wire_arg args[1];
			args[0].n = seat->wl_keyboard_id;
			if (tp_nested_wire_send(backend, seat->wl_seat_id, 1u,
					args, 1u) == 0) {
				if (backend->started && !seat->keyboard_inited)
					tp_nested_seat_init_keyboard(seat);
			} else {
				tp_nested_wire_remove_object(backend,
					seat->wl_keyboard_id);
				seat->wl_keyboard_id = 0u;
			}
		}
	}
	if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && seat->wl_keyboard_id != 0u) {
		if (seat_version(seat) >= 3u)
			tp_nested_wire_send(backend, seat->wl_keyboard_id, 0u,
				NULL, 0u);
		tp_nested_wire_remove_object(backend, seat->wl_keyboard_id);
		if (seat->keyboard_inited) {
			tp_hw_keyboard_finish(&seat->tp_hw_keyboard);
			seat->keyboard_inited = false;
		}
		seat->wl_keyboard_id = 0u;
	}
}

static void pointer_event(struct tp_nested_seat *seat,
	struct tam_wire_closure *closure) {
	struct tp_nested_pointer *pointer;
	switch (closure->opcode) {
	case 0: { /* enter: serial, surface, x, y */
		struct tp_nested_output *output = tp_nested_output_from_surface(
			seat->backend, closure->args[1].o);
		if (output == NULL)
			return;
		pointer = pointer_for_output(seat, output);
		seat->active_pointer = pointer;
		if (output->cursor_pointer && output->cursor_pointer != pointer)
			return;
		output->enter_serial = closure->args[0].u;
		output->cursor_pointer = pointer;
		tp_nested_update_output_cursor(output);
		break;
	}
	case 1: { /* leave: serial, surface */
		struct tp_nested_output *output = tp_nested_output_from_surface(
			seat->backend, closure->args[1].o);
		if (output == NULL)
			return;
		if (seat->active_pointer &&
				seat->active_pointer->output == output)
			seat->active_pointer = NULL;
		if (output->cursor_pointer &&
				output->cursor_pointer->seat == seat) {
			output->enter_serial = 0;
			output->cursor_pointer = NULL;
		}
		break;
	}
	case 2: /* motion: time, x, y */
		pointer = seat->active_pointer;
		if (!pointer)
			return;
		struct tp_hw_output *tp_hw_output = &pointer->output->wlr;
		if (tp_hw_output->width <= 0 || tp_hw_output->height <= 0)
			return;
		struct tp_hw_pointer_motion_absolute_event event = {
			.pointer = &pointer->wlr,
			.time_msec = closure->args[0].u,
			.x = tam_wire_fixed_to_double(closure->args[1].f) /
				(double)tp_hw_output->width,
			.y = tam_wire_fixed_to_double(closure->args[2].f) /
				(double)tp_hw_output->height,
		};
		tp_signal_emit_mutable(&pointer->wlr.events.motion_absolute,
			&event);
		break;
	case 3: /* button: serial, time, button, state */
		pointer = seat->active_pointer;
		if (!pointer)
			return;
		struct tp_hw_pointer_button_event bevent = {
			.pointer = &pointer->wlr,
			.button = closure->args[2].u,
			.state = closure->args[3].u,
			.time_msec = closure->args[1].u,
		};
		tp_hw_pointer_notify_button(&pointer->wlr, &bevent);
		break;
	case 4: /* axis: time, axis, value */
		pointer = seat->active_pointer;
		if (!pointer)
			return;
		struct tp_hw_pointer_axis_event aevent = {
			.pointer = &pointer->wlr,
			.delta = tam_wire_fixed_to_double(closure->args[2].f),
			.delta_discrete = pointer->axis_discrete,
			.orientation = closure->args[1].u,
			.time_msec = closure->args[0].u,
			.source = pointer->axis_source,
			.relative_direction = pointer->axis_relative_direction,
		};
		tp_signal_emit_mutable(&pointer->wlr.events.axis, &aevent);
		pointer->axis_discrete = 0;
		break;
	case 5: /* frame */
		pointer = seat->active_pointer;
		if (!pointer)
			return;
		tp_signal_emit_mutable(&pointer->wlr.events.frame, NULL);
		break;
	case 6: /* axis_source */
		pointer = seat->active_pointer;
		if (pointer)
			pointer->axis_source = closure->args[0].u;
		break;
	case 7: { /* axis_stop: time, axis */
		pointer = seat->active_pointer;
		if (!pointer)
			return;
		struct tp_hw_pointer_axis_event sevent = {
			.pointer = &pointer->wlr,
			.delta = 0,
			.delta_discrete = 0,
			.orientation = closure->args[1].u,
			.time_msec = closure->args[0].u,
			.source = pointer->axis_source,
		};
		tp_signal_emit_mutable(&pointer->wlr.events.axis, &sevent);
		break;
	}
	case 8: /* axis_discrete: axis, discrete */
		pointer = seat->active_pointer;
		if (pointer)
			pointer->axis_discrete =
				closure->args[1].i * TP_HW_POINTER_AXIS_DISCRETE_STEP;
		break;
	case 9: /* axis_value120: axis, value120 */
		pointer = seat->active_pointer;
		if (pointer)
			pointer->axis_discrete = closure->args[1].i;
		break;
	case 10: /* axis_relative_direction: axis, direction */
		pointer = seat->active_pointer;
		if (pointer)
			pointer->axis_relative_direction = closure->args[1].u;
		break;
	default:
		break;
	}
}

static void keyboard_event(struct tp_nested_seat *seat,
	struct tam_wire_closure *closure) {
	struct tp_hw_keyboard *keyboard = &seat->tp_hw_keyboard;
	switch (closure->opcode) {
	case 0: { /* keymap: format, fd, size — host keymap not used */
		int fd = tam_wire_closure_take_fd(closure, 1u);
		if (fd >= 0)
			close(fd);
		break;
	}
	case 1: { /* enter: serial, surface, keys */
		int64_t time_msec = tp_nested_now_msec();
		size_t count = closure->args[2].a.len / sizeof(uint32_t);
		const uint32_t *keys = closure->args[2].a.data;
		for (size_t i = 0; i < count; i++) {
			struct tp_hw_keyboard_key_event event = {
				.keycode = keys[i],
				.state = WL_KEYBOARD_KEY_STATE_PRESSED,
				.time_msec = (uint32_t)time_msec,
				.update_state = false,
			};
			tp_hw_keyboard_notify_key(keyboard, &event);
		}
		break;
	}
	case 2: { /* leave: serial, surface */
		int64_t time_msec = tp_nested_now_msec();
		while (keyboard->num_keycodes > 0) {
			struct tp_hw_keyboard_key_event event = {
				.keycode = keyboard->keycodes[
					keyboard->num_keycodes - 1],
				.state = WL_KEYBOARD_KEY_STATE_RELEASED,
				.time_msec = (uint32_t)time_msec,
				.update_state = false,
			};
			tp_hw_keyboard_notify_key(keyboard, &event);
		}
		break;
	}
	case 3: { /* key: serial, time, key, state */
		struct tp_hw_keyboard_key_event event = {
			.keycode = closure->args[2].u,
			.state = closure->args[3].u,
			.time_msec = closure->args[1].u,
			.update_state = false,
		};
		tp_hw_keyboard_notify_key(keyboard, &event);
		break;
	}
	case 4: /* modifiers: serial, depressed, latched, locked, group */
		tp_hw_keyboard_notify_modifiers(keyboard, closure->args[1].u,
			closure->args[2].u, closure->args[3].u,
			closure->args[4].u);
		break;
	default: /* repeat_info and future events: ignore */
		break;
	}
}

void tp_nested_seat_event(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure) {
	const struct tam_wire_interface *iface =
		closure->object ? closure->object->iface : NULL;
	struct tp_nested_seat *seat = closure->object ?
		closure->object->data : NULL;
	if (seat == NULL || seat->backend != backend)
		return;
	if (iface == &tam_wire_seat_interface) {
		if (closure->opcode == 0u) {
			seat_handle_capabilities(seat, closure->args[0].u);
		} else if (closure->opcode == 1u && closure->args[0].s != NULL) {
			free(seat->name);
			seat->name = strdup(closure->args[0].s);
		}
	} else if (iface == &tam_wire_pointer_interface) {
		pointer_event(seat, closure);
	} else if (iface == &tam_wire_keyboard_interface) {
		if (seat->keyboard_inited)
			keyboard_event(seat, closure);
	}
}
