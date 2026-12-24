/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_IME_INTERNAL_H
#define TP_WIRE_IME_INTERNAL_H

#include "surface_state.h"
#include "tam-pane/wire/ime.h"

struct tp_wire_ime {
	struct tp_wire_ime_options options;
	struct tp_wire_surface *focus;
	struct tp_wire_text_input *enabled;
	struct tp_wire_client *method, *grab_client;
	struct tp_wire_ime_grab *grab;
	struct tp_wire_ime_popup *popups;
	uint32_t method_id, grab_id;
	uint64_t done, activation;
	char *preedit, *insert;
	int32_t begin, end;
	uint32_t before, after;
	struct tp_wire_shell_box cursor, bounds;
	int32_t x, y;
	bool cursor_set, have_bounds, stopping, preedit_active;
};

void tp_wire_ime_focus(struct tp_wire_display *, struct tp_wire_surface *, bool);
void tp_wire_ime_lock(struct tp_wire_display *);
void tp_wire_ime_popup_create(struct tp_wire_ime *, struct tp_wire_client *,
	uint32_t method, uint32_t id, uint32_t surface);
void tp_wire_ime_popup_update(struct tp_wire_ime *);
void tp_wire_ime_popup_detach_all(struct tp_wire_ime *);
void tp_wire_ime_popup_committed(struct tp_wire_surface *);
void tp_wire_ime_popup_gone(struct tp_wire_surface *);
void tp_wire_return_key(struct tp_wire_client *, const struct tam_wire_closure *);
void tp_wire_ime_sync_grab(struct tp_wire_display *);
void tp_wire_seat_ime_changed(struct tp_wire_display *, bool);
#endif
