/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Nested backend wire client (P6 0.7.55): libtam-wire.a client mode.
 * One queue, tam_wire_read/tam_wire_next closures, bounded sync and
 * configure pumps. See arch/nested.md. */
#include "nested_internal.h"

#include <drm/drm_fourcc.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <tam.h>
#include <tam_wire.h>
#include <tam_wire_protocol.h>
#include <tam_wire_xdg_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <tam_wire_fractional_protocol.h>
#include <tam_wire_shortcuts_inhibit_protocol.h>

struct tp_nested_backend *tp_nested_from_wlr(struct tp_hw_backend *wlr) {
	if (!wlr || wlr->impl != &tp_nested_backend_impl)
		return NULL;
	struct tp_nested_backend *backend = tp_container_of(wlr, backend, wlr);
	return backend;
}

int64_t tp_nested_now_msec(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

uint32_t tp_nested_parent_version(struct tp_nested_backend *backend,
	uint32_t parent_id) {
	const struct tam_wire_object *obj =
		tam_wire_object_get(backend->wire, parent_id);
	return obj ? obj->version : 1u;
}

uint32_t tp_nested_wire_new_object(struct tp_nested_backend *backend,
	const struct tam_wire_interface *iface, uint32_t version, void *data) {
	struct tam_wire_error err;
	uint32_t id = tam_wire_object_new(backend->wire, iface, version, data,
		&err);
	if (id == 0u) {
		tam_log_error("tam nested: object_new %s failed: %s",
			iface->name ? iface->name : "?", err.message);
		backend->wire_broken = true;
	}
	return id;
}

void tp_nested_wire_remove_object(struct tp_nested_backend *backend,
	uint32_t id) {
	if (id != 0u)
		tam_wire_object_remove(backend->wire, id);
}

int tp_nested_wire_send(struct tp_nested_backend *backend, uint32_t object_id,
	uint16_t opcode, const union tam_wire_arg *args, size_t nargs) {
	struct tam_wire_error err;
	if (tam_wire_send(backend->wire, object_id, opcode, args, nargs,
			&err) < 0) {
		tam_log_error("tam nested: send object %u opcode %u failed: %s",
			object_id, opcode, err.message);
		backend->wire_broken = true;
		return -1;
	}
	return 0;
}

static void dispatch_remote(int fd, unsigned mask, void *data);

static void dispatch_buffered(void *data) {
	dispatch_remote(-1, 0, data);
}

int tp_nested_wire_flush(struct tp_nested_backend *backend) {
	struct tam_wire_error err;
	int rc = tam_wire_flush(backend->wire, &err);
	if (rc < 0) {
		tam_log_error("tam nested: flush failed: %s", err.message);
		backend->wire_broken = true;
		return -1;
	}
	if (backend->remote_watched) {
		bool want_write = rc == 1 || tam_wire_wants_write(backend->wire);
		if (want_write != backend->wire_write_armed) {
			uint32_t mask = TAM_FD_READ |
				(want_write ? TAM_FD_WRITE : 0u);
			if (tam_loop_watch(backend->loop, tam_wire_fd(backend->wire),
					mask, dispatch_remote, backend) < 0) {
				backend->wire_broken = true;
				return -1;
			}
			backend->wire_write_armed = want_write;
		}
	}
	return rc;
}

bool tp_nested_wire_flush_all(struct tp_nested_backend *backend) {
	return tp_nested_wire_flush(backend) >= 0;
}

static bool iface_is_seat_family(const struct tam_wire_interface *iface) {
	return iface == &tam_wire_seat_interface ||
		iface == &tam_wire_pointer_interface ||
		iface == &tam_wire_keyboard_interface;
}

static void deferred_free_payload(struct tp_nested_deferred *entry) {
	for (uint16_t i = 0; i < TAM_WIRE_MAX_ARGS; i++) {
		free(entry->strings[i]);
		entry->strings[i] = NULL;
		free(entry->arrays[i]);
		entry->arrays[i] = NULL;
		entry->array_lens[i] = 0;
	}
}

static bool deferred_push(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure) {
	size_t slot = backend->deferred_tail % TP_NESTED_DEFERRED_MAX;
	struct tp_nested_deferred *entry = &backend->deferred[slot];
	if (entry->used) {
		tam_log_error("tam nested: deferred event ring full, dropping");
		return false;
	}
	memset(entry, 0, sizeof(*entry));
	entry->object_id = closure->object_id;
	entry->opcode = closure->opcode;
	entry->iface = closure->object ? closure->object->iface : NULL;
	entry->nargs = closure->nargs;
	entry->used = true;
	for (uint16_t i = 0; i < closure->nargs && i < TAM_WIRE_MAX_ARGS; i++) {
		entry->arg_types[i] = closure->arg_types[i];
		entry->args[i] = closure->args[i];
		switch (closure->arg_types[i]) {
		case 's':
			if (closure->args[i].s != NULL) {
				entry->strings[i] = strdup(closure->args[i].s);
				entry->args[i].s = entry->strings[i];
			}
			break;
		case 'a':
			if (closure->args[i].a.data != NULL &&
					closure->args[i].a.len > 0u) {
				entry->arrays[i] =
					malloc(closure->args[i].a.len);
				if (entry->arrays[i] != NULL) {
					memcpy(entry->arrays[i],
						closure->args[i].a.data,
						closure->args[i].a.len);
					entry->args[i].a.data = entry->arrays[i];
					entry->args[i].a.len =
						closure->args[i].a.len;
					entry->array_lens[i] =
						closure->args[i].a.len;
				} else {
					/* Never leave a raw pointer into the wire receive buffer. */
					entry->args[i].a.data = NULL;
					entry->args[i].a.len = 0u;
				}
			}
			break;
		case 'h':
			entry->args[i].h =
				tam_wire_closure_take_fd(closure, i);
			break;
		default:
			break;
		}
	}
	backend->deferred_tail++;
	return true;
}

void tp_nested_wire_replay_deferred(struct tp_nested_backend *backend) {
	while (backend->deferred_head != backend->deferred_tail) {
		size_t slot = backend->deferred_head % TP_NESTED_DEFERRED_MAX;
		struct tp_nested_deferred *entry = &backend->deferred[slot];
		if (!entry->used)
			break;
		struct tam_wire_closure closure;
		memset(&closure, 0, sizeof(closure));
		closure.object_id = entry->object_id;
		closure.opcode = entry->opcode;
		closure.nargs = entry->nargs;
		closure.object = tam_wire_object_get(backend->wire,
			entry->object_id);
		closure.message = NULL;
		memcpy(closure.args, entry->args, sizeof(closure.args));
		memcpy(closure.arg_types, entry->arg_types,
			sizeof(closure.arg_types));
		struct tp_nested_deferred saved = *entry;
		memset(entry, 0, sizeof(*entry));
		backend->deferred_head++;
		if (closure.object != NULL)
			tp_nested_wire_dispatch(backend, &closure);
		tam_wire_closure_release(&closure);
		deferred_free_payload(&saved);
	}
}

void tp_nested_wire_clear_deferred(struct tp_nested_backend *backend) {
	if (!backend)
		return;
	for (size_t i = 0; i < TP_NESTED_DEFERRED_MAX; i++) {
		struct tp_nested_deferred *entry = &backend->deferred[i];
		if (!entry->used)
			continue;
		for (uint16_t a = 0; a < entry->nargs && a < TAM_WIRE_MAX_ARGS; a++) {
			if (entry->arg_types[a] == 'h' && entry->args[a].h >= 0) {
				close(entry->args[a].h);
				entry->args[a].h = -1;
			}
		}
		deferred_free_payload(entry);
		memset(entry, 0, sizeof(*entry));
	}
	backend->deferred_head = 0;
	backend->deferred_tail = 0;
}

void tp_nested_wire_fire_pending_scales(struct tp_nested_backend *backend) {
	struct tp_nested_output *output;
	tp_list_for_each(output, &backend->outputs, link) {
		if (!output->has_pending_scale)
			continue;
		output->has_pending_scale = false;
		float scale = output->pending_host_scale;
		output->host_scale = scale;
		if (output->host_scale_cb != NULL)
			output->host_scale_cb(output->host_scale_data,
				&output->wlr, scale);
	}
}

void tp_nested_release_shortcuts(struct tp_nested_backend *backend,
	struct tp_nested_output *output) {
	if (output->inhibitor_id == 0u)
		return;
	tp_nested_wire_send(backend, output->inhibitor_id, 0u /* destroy */,
		NULL, 0u);
	tp_nested_wire_remove_object(backend, output->inhibitor_id);
	output->inhibitor_id = 0u;
}

/* A parent takes one inhibitor for a surface and seat. A nested desktop
 * has one seat in practice, so the first one is used. */
void tp_nested_inhibit_shortcuts(struct tp_nested_backend *backend) {
	if (backend->inhibit_mgr_id == 0u || tp_list_empty(&backend->seats))
		return;
	struct tp_nested_seat *seat =
		tp_container_of(backend->seats.next, seat, link);
	struct tp_nested_output *output;
	tp_list_for_each(output, &backend->outputs, link) {
		if (output->inhibitor_id != 0u || output->surface_id == 0u)
			continue;
		uint32_t id = tp_nested_wire_new_object(backend,
			&tam_wire_zwp_keyboard_shortcuts_inhibitor_v1_interface,
			1u, NULL);
		if (id == 0u)
			return;
		union tam_wire_arg args[3];
		args[0].n = id;
		args[1].o = output->surface_id;
		args[2].o = seat->wl_seat_id;
		if (tp_nested_wire_send(backend, backend->inhibit_mgr_id,
				1u /* inhibit_shortcuts */, args, 3u) < 0) {
			tp_nested_wire_remove_object(backend, id);
			return;
		}
		output->inhibitor_id = id;
	}
}

static uint32_t bind_clamped(uint32_t global_version, uint32_t cap) {
	return global_version < cap ? global_version : cap;
}

static uint32_t registry_bind(struct tp_nested_backend *backend,
	uint32_t name, const struct tam_wire_interface *iface,
	uint32_t version, void *data) {
	uint32_t id = tp_nested_wire_new_object(backend, iface, version, data);
	if (id == 0u)
		return 0u;
	union tam_wire_arg args[4];
	args[0].u = name;
	args[1].s = iface->name;
	args[2].u = version;
	args[3].n = id;
	if (tp_nested_wire_send(backend, backend->registry_id, 0u, args, 4u) < 0) {
		tam_wire_object_remove(backend->wire, id);
		return 0u;
	}
	return id;
}

static void registry_global(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure) {
	uint32_t name = closure->args[0].u;
	const char *iface = closure->args[1].s;
	uint32_t version = closure->args[2].u;
	if (iface == NULL)
		return;
	if (strcmp(iface, tam_wire_compositor_interface.name) == 0) {
		if (backend->compositor_id == 0u) {
			uint32_t bound = bind_clamped(version, 4u);
			backend->compositor_id = registry_bind(backend, name,
				&tam_wire_compositor_interface, bound, backend);
			if (backend->compositor_id != 0u)
				backend->compositor_version = bound;
		}
	} else if (strcmp(iface, tam_wire_xdg_wm_base_interface.name) == 0) {
		if (backend->xdg_wm_base_id == 0u)
			backend->xdg_wm_base_id = registry_bind(backend, name,
				&tam_wire_xdg_wm_base_interface,
				bind_clamped(version, 2u), backend);
	} else if (strcmp(iface, tam_wire_shm_interface.name) == 0) {
		if (backend->shm_id == 0u)
			backend->shm_id = registry_bind(backend, name,
				&tam_wire_shm_interface,
				bind_clamped(version, 2u), backend);
	} else if (strcmp(iface, tam_wire_wp_viewporter_interface.name) == 0) {
		if (backend->viewporter_id == 0u) {
			backend->viewporter_id = registry_bind(backend, name,
				&tam_wire_wp_viewporter_interface,
				bind_clamped(version, 1u), backend);
			if (backend->viewporter_id != 0u)
				backend->viewporter_global_name = name;
			struct tp_nested_output *output;
			tp_list_for_each(output, &backend->outputs, link)
				tp_nested_setup_host_scale_for_output(output);
		}
	} else if (strcmp(iface,
			tam_wire_wp_fractional_scale_manager_v1_interface.name) == 0) {
		if (backend->fscale_mgr_id == 0u) {
			backend->fscale_mgr_id = registry_bind(backend, name,
				&tam_wire_wp_fractional_scale_manager_v1_interface,
				bind_clamped(version, 1u), backend);
			if (backend->fscale_mgr_id != 0u)
				backend->fscale_mgr_global_name = name;
			struct tp_nested_output *output;
			tp_list_for_each(output, &backend->outputs, link)
				tp_nested_setup_host_scale_for_output(output);
		}
	} else if (strcmp(iface, tam_wire_seat_interface.name) == 0) {
		struct tp_nested_seat *seat = calloc(1, sizeof(*seat));
		if (seat == NULL)
			return;
		seat->backend = backend;
		seat->global_name = name;
		seat->name = strdup("default");
		tp_list_init(&seat->pointers);
		seat->wl_seat_id = registry_bind(backend, name,
			&tam_wire_seat_interface, bind_clamped(version, 8u), seat);
		if (seat->wl_seat_id == 0u) {
			free(seat->name);
			free(seat);
			return;
		}
		tp_list_insert(&backend->seats, &seat->link);
		tp_nested_inhibit_shortcuts(backend);
	} else if (strcmp(iface,
			tam_wire_zwp_keyboard_shortcuts_inhibit_manager_v1_interface.name)
			== 0) {
		if (backend->inhibit_mgr_id == 0u) {
			backend->inhibit_mgr_id = registry_bind(backend, name,
				&tam_wire_zwp_keyboard_shortcuts_inhibit_manager_v1_interface,
				bind_clamped(version, 1u), backend);
			if (backend->inhibit_mgr_id != 0u)
				backend->inhibit_mgr_global_name = name;
			tp_nested_inhibit_shortcuts(backend);
		}
	}
}

static void registry_global_remove(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure) {
	uint32_t name = closure->args[0].u;
	struct tp_nested_seat *seat, *tmp;
	tp_list_for_each_safe(seat, tmp, &backend->seats, link) {
		if (seat->global_name == name) {
			struct tp_nested_output *output;
			tp_list_for_each(output, &backend->outputs, link)
				tp_nested_release_shortcuts(backend, output);
			tp_nested_seat_destroy(seat);
			tp_nested_inhibit_shortcuts(backend);
			break;
		}
	}
	if (backend->inhibit_mgr_id != 0u &&
			backend->inhibit_mgr_global_name == name) {
		tp_nested_wire_remove_object(backend, backend->inhibit_mgr_id);
		backend->inhibit_mgr_id = 0u;
		backend->inhibit_mgr_global_name = 0u;
	}
	if (backend->viewporter_id != 0u &&
			backend->viewporter_global_name == name) {
		tp_nested_wire_remove_object(backend, backend->viewporter_id);
		backend->viewporter_id = 0u;
		backend->viewporter_global_name = 0u;
	}
	if (backend->fscale_mgr_id != 0u &&
			backend->fscale_mgr_global_name == name) {
		tp_nested_wire_remove_object(backend, backend->fscale_mgr_id);
		backend->fscale_mgr_id = 0u;
		backend->fscale_mgr_global_name = 0u;
	}
}

void tp_nested_wire_dispatch(struct tp_nested_backend *backend,
	struct tam_wire_closure *closure) {
	const struct tam_wire_interface *iface =
		closure->object ? closure->object->iface : NULL;
	void *data = closure->object ?
		(void *)closure->object->data : NULL;
	if (iface == NULL)
		return;
	if (backend->pumping && iface_is_seat_family(iface)) {
		deferred_push(backend, closure);
		return;
	}
	if (iface == &tam_wire_display_interface) {
		if (closure->opcode == 0u) { /* error */
			tam_log_error("tam nested: host wl_display.error "
				"object=%u code=%u: %s",
				closure->nargs > 0u ? closure->args[0].o : 0u,
				closure->nargs > 1u ? closure->args[1].u : 0u,
				closure->nargs > 2u && closure->args[2].s != NULL ?
					closure->args[2].s : "?");
			backend->wire_broken = true;
		}
		return;
	}
	if (iface == &tam_wire_registry_interface) {
		if (closure->opcode == 0u)
			registry_global(backend, closure);
		else if (closure->opcode == 1u)
			registry_global_remove(backend, closure);
		return;
	}
	if (iface == &tam_wire_callback_interface) {
		if (closure->object_id == backend->sync_id &&
				backend->sync_id != 0u) {
			backend->sync_done = true;
			tam_wire_object_remove(backend->wire,
				closure->object_id);
		} else if (closure->opcode == 0u && data != NULL) {
			tp_nested_output_frame_done(data);
		}
		return;
	}
	if (iface == &tam_wire_xdg_wm_base_interface) {
		if (closure->opcode == 0u && backend->xdg_wm_base_id != 0u) {
			union tam_wire_arg args[1];
			args[0].u = closure->args[0].u;
			tp_nested_wire_send(backend, backend->xdg_wm_base_id,
				3u /* pong */, args, 1u);
			tp_nested_wire_flush(backend);
		}
		return;
	}
	if (iface == &tam_wire_xdg_surface_interface) {
		if (closure->opcode == 0u && data != NULL)
			tp_nested_output_xdg_configure(data, closure->args[0].u);
		return;
	}
	if (iface == &tam_wire_xdg_toplevel_interface) {
		struct tp_nested_output *output = data;
		if (output == NULL)
			return;
		if (closure->opcode == 0u)
			tp_nested_output_toplevel_configure(output,
				closure->args[0].i, closure->args[1].i);
		else if (closure->opcode == 1u)
			tp_hw_output_destroy(&output->wlr);
		return;
	}
	if (iface == &tam_wire_shm_interface) {
		if (closure->opcode == 0u) {
			uint32_t shm_format = closure->args[0].u;
			uint32_t drm_format = shm_format;
			if (shm_format == (uint32_t)WL_SHM_FORMAT_ARGB8888)
				drm_format = DRM_FORMAT_ARGB8888;
			else if (shm_format == (uint32_t)WL_SHM_FORMAT_XRGB8888)
				drm_format = DRM_FORMAT_XRGB8888;
			tp_hw_drm_format_set_add(&backend->shm_format_set,
				drm_format, DRM_FORMAT_MOD_INVALID);
		}
		return;
	}
	if (iface == &tam_wire_buffer_interface) {
		if (closure->opcode == 0u && data != NULL)
			tp_nested_buffer_release(data);
		return;
	}
	if (iface == &tam_wire_wp_fractional_scale_v1_interface) {
		if (closure->opcode == 0u && data != NULL)
			tp_nested_output_preferred_scale(data,
				closure->args[0].u);
		return;
	}
	if (iface_is_seat_family(iface)) {
		tp_nested_seat_event(backend, closure);
		return;
	}
	/* wl_surface enter/leave and everything else: nothing to do. */
}

typedef bool (*tp_nested_done_fn)(void *ctx);

static bool pump_loop(struct tp_nested_backend *backend,
	tp_nested_done_fn done, void *ctx, int timeout_ms) {
	bool was_pumping = backend->pumping;
	backend->pumping = true;
	int64_t deadline = tp_nested_now_msec() + timeout_ms;
	bool ok = false;
	struct tam_wire_error err;
	while (!done(ctx)) {
		if (backend->wire_broken || tam_wire_failed(backend->wire))
			break;
		int64_t remaining = deadline - tp_nested_now_msec();
		if (remaining <= 0)
			break;
		struct tam_wire_closure closure;
		int nrc = tam_wire_next(backend->wire, &closure, &err);
		if (nrc == 1) {
			tp_nested_wire_dispatch(backend, &closure);
			tam_wire_closure_release(&closure);
			continue;
		}
		if (nrc < 0)
			break;
		struct pollfd pfd;
		pfd.fd = tam_wire_fd(backend->wire);
		pfd.events = POLLIN;
		if (tam_wire_wants_write(backend->wire))
			pfd.events |= POLLOUT;
		pfd.revents = 0;
		int slice = remaining < 50 ? (int)remaining : 50;
		int prc = poll(&pfd, 1, slice);
		if (prc < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (prc > 0 && (pfd.revents & POLLIN)) {
			long r = tam_wire_read(backend->wire, &err);
			if (r == 0)
				break; /* EOF */
			if (r < 0 && r != -2) {
				if (errno == EINTR)
					continue;
				break;
			}
		} else if (prc > 0 && (pfd.revents & (POLLHUP | POLLERR))) {
			/* Drain once more; EOF handling above decides. */
			long r = tam_wire_read(backend->wire, &err);
			if (r <= 0 && r != -2)
				break;
		}
		if (tam_wire_wants_write(backend->wire) &&
				(tp_nested_wire_flush(backend) < 0))
			break;
	}
	ok = done(ctx) && !backend->wire_broken &&
		!tam_wire_failed(backend->wire);
	backend->pumping = was_pumping;
	if (!was_pumping) {
		/* The last read can contain messages after the pump's reply. */
		if (backend->remote_watched &&
				tam_loop_defer(backend->loop, dispatch_buffered, backend) < 0) {
			backend->wire_broken = true;
			ok = false;
		}
		tp_nested_wire_replay_deferred(backend);
		tp_nested_wire_fire_pending_scales(backend);
	}
	return ok;
}

static bool sync_is_done(void *ctx) {
	return *(const bool *)ctx;
}

bool tp_nested_wire_roundtrip(struct tp_nested_backend *backend,
	int timeout_ms) {
	uint32_t cb_id = tp_nested_wire_new_object(backend,
		&tam_wire_callback_interface, 1u, backend);
	if (cb_id == 0u)
		return false;
	backend->sync_id = cb_id;
	backend->sync_done = false;
	union tam_wire_arg args[1];
	args[0].n = cb_id;
	bool ok = false;
	if (tp_nested_wire_send(backend, 1u, 0u /* sync */, args, 1u) == 0 &&
			tp_nested_wire_flush(backend) >= 0) {
		ok = pump_loop(backend, sync_is_done, &backend->sync_done,
			timeout_ms);
	}
	/* If the callback never fired (send/flush error or timeout), remove
	 * cb_id from the wire map so a late wl_callback.done cannot misroute
	 * backend* to tp_nested_output_frame_done(). */
	if (!backend->sync_done && backend->wire)
		tam_wire_object_remove(backend->wire, cb_id);
	backend->sync_id = 0u;
	return ok;
}

static bool output_is_configured(void *ctx) {
	return ((const struct tp_nested_output *)ctx)->configured;
}

bool tp_nested_wire_pump_until_configured(struct tp_nested_backend *backend,
	struct tp_nested_output *output, int timeout_ms) {
	return pump_loop(backend, output_is_configured, output, timeout_ms);
}

static void dispatch_remote(int fd, unsigned mask, void *data) {
	(void)fd;
	struct tp_nested_backend *backend = data;
	struct tam_wire_error err;
	backend->dispatch_depth++;
	tam_loop_defer_cancel(backend->loop, dispatch_buffered, backend);

	/* Drain buffered closures first, including replies left by a pump.
	 * Only read the socket when poll reports it readable. */
	for (;;) {
		struct tam_wire_closure closure;
		int nrc;
		while ((nrc = tam_wire_next(backend->wire, &closure, &err)) == 1) {
			tp_nested_wire_dispatch(backend, &closure);
			tam_wire_closure_release(&closure);
			if (backend->destroying)
				goto out;
		}
		if (nrc < 0 || !(mask & TAM_FD_READ))
			break;
		long r = tam_wire_read(backend->wire, &err);
		if (r == -2)
			break;
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			goto disconnect;
	}
	if ((mask & TAM_FD_ERROR) || backend->wire_broken ||
			tam_wire_failed(backend->wire))
		goto disconnect;
	/* Readable events can queue requests, for example when a host seat
	 * gains a pointer. Flush them even if write readiness wasn't armed. */
	if ((mask & TAM_FD_WRITE) || tam_wire_wants_write(backend->wire)) {
		if (tp_nested_wire_flush(backend) < 0)
			goto disconnect;
	}
	tp_nested_wire_fire_pending_scales(backend);
	goto out;

disconnect:
	tam_log_error("nested: lost remote Wayland display");
	tp_hw_backend_destroy(&backend->wlr);
out:
	backend->dispatch_depth--;
	if (backend->destroying && backend->dispatch_depth == 0)
		free(backend);
}

bool tp_nested_wire_watch(struct tp_nested_backend *backend) {
	int fd = tam_wire_fd(backend->wire);
	if (tam_loop_watch(backend->loop, fd, TAM_FD_READ, dispatch_remote,
			backend) < 0)
		return false;
	if (tam_loop_defer(backend->loop, dispatch_buffered, backend) < 0) {
		tam_loop_unwatch(backend->loop, fd);
		return false;
	}
	backend->remote_watched = true;
	return true;
}

void tp_nested_wire_unwatch(struct tp_nested_backend *backend) {
	if (!backend->remote_watched)
		return;
	tam_loop_defer_cancel(backend->loop, dispatch_buffered, backend);
	tam_loop_unwatch(backend->loop, tam_wire_fd(backend->wire));
	backend->remote_watched = false;
}
