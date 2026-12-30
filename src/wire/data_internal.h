/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_DATA_INTERNAL_H
#define TP_WIRE_DATA_INTERNAL_H

#include "surface_state.h"
#include "tam-pane/wire/data.h"

enum tp_data_kind { TP_DATA_CORE, TP_DATA_PRIMARY, TP_DATA_WLR, TP_DATA_EXT };
enum tp_selection { TP_CLIPBOARD, TP_PRIMARY, TP_SELECTION_COUNT };
enum tp_dnd_action { TP_DND_COPY = 1, TP_DND_MOVE = 2, TP_DND_ASK = 4,
	TP_DND_ACTIONS = 7 };

struct tp_wire_data_source {
	struct tp_wire_client *client;
	struct tp_wire_data_offer *offers;
	char **mimes;
	size_t count, bytes;
	char *inline_text;
	size_t inline_len;
	uint32_t id, version, actions;
	enum tp_data_kind kind;
	bool used, actions_set, cancelled;
};

struct tp_wire_data_device {
	struct tp_wire_data_device *next, **prev, *control_next, **control_prev;
	struct tp_wire_client *client;
	struct tp_wire_data_offer *selection[TP_SELECTION_COUNT], *drag_offer;
	uint32_t id, version;
	enum tp_data_kind kind;
	bool entered;
};

struct tp_wire_data_offer {
	struct tp_wire_data_offer *next, **prev, *drop_next, **drop_prev;
	struct tp_wire_data_source *source;
	struct tp_wire_data_device *device;
	struct tp_wire_client *client;
	const char *accepted;
	uint32_t id, version, actions, preferred, action;
	enum tp_data_kind kind;
	enum tp_selection selection;
	bool drag, dropped, asking, finished;
};

struct tp_wire_data {
	struct tp_wire_display *display;
	struct tp_wire_data_options options;
	struct tp_wire_data_device *controls;
	struct tp_wire_client *focused;
	struct tp_wire_data_source *selection[TP_SELECTION_COUNT];
	uint32_t serial[TP_SELECTION_COUNT];
	struct tp_wire_surface *origin, *target, *icon;
	struct tp_wire_data_source *drag_source;
	struct tp_wire_data_offer *dropped;
	int32_t x, y, icon_x, icon_y;
	uint32_t button;
	bool locked;
};

void tp_wire_data_focus(struct tp_wire_display *, struct tp_wire_client *);
void tp_wire_data_client_gone(struct tp_wire_client *);
bool tp_wire_seat_has_resource(struct tp_wire_client *, uint32_t);
bool tp_wire_seat_selection_serial(struct tp_wire_client *, uint32_t);
bool tp_wire_seat_drag_begin(struct tp_wire_surface *, uint32_t, uint32_t *,
	int32_t *, int32_t *);
void tp_wire_seat_data_reset(struct tp_wire_display *);
void tp_wire_seat_client_gone(struct tp_wire_client *);
void tp_wire_seat_shell_unmap(struct tp_wire_surface *);
void tp_wire_seat_drag_end(struct tp_wire_display *);
void tp_wire_data_finish(struct tp_wire_display *);
void tp_wire_data_locked(struct tp_wire_display *, bool);
void tp_wire_data_surface_gone(struct tp_wire_surface *, bool tree);
void tp_wire_data_icon_commit(struct tp_wire_surface *);

bool tp_wire_drag_start(struct tp_wire_data_device *, struct tp_wire_data_source *,
	struct tp_wire_surface *origin, struct tp_wire_surface *icon, uint32_t serial);
void tp_wire_drag_target(struct tp_wire_data *, struct tp_wire_surface *, int32_t, int32_t);
void tp_wire_drag_motion(struct tp_wire_data *, uint32_t, int32_t, int32_t);
void tp_wire_drag_release(struct tp_wire_data *, uint32_t button);
void tp_wire_drag_cancel(struct tp_wire_data *);
void tp_wire_drag_device_gone(struct tp_wire_data_device *);
void tp_wire_drag_source_gone(struct tp_wire_data_source *);
void tp_wire_drag_offer_request(struct tp_wire_data_offer *, struct tam_wire_closure *);
void tp_wire_drag_offer_gone(struct tp_wire_data_offer *);

struct tp_wire_data_offer *tp_wire_data_offer_new(struct tp_wire_data_device *,
	struct tp_wire_data_source *, bool, enum tp_selection);
void tp_wire_data_offer_revoke(struct tp_wire_data_offer *);
const char *tp_wire_data_mime(const struct tp_wire_data_source *, const char *);
void tp_wire_data_cancel_source(struct tp_wire_data_source *);
uint32_t tp_wire_data_serial(struct tp_wire_display *);

#endif
