/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_DESKTOP_H
#define TP_WIRE_DESKTOP_H

#include "tam-pane/wire/shell.h"

enum tp_wire_desktop_action {
	TP_WIRE_DESKTOP_ACTIVATE,
	TP_WIRE_DESKTOP_FULLSCREEN,
	TP_WIRE_DESKTOP_CLOSE,
};

struct tp_wire_workspace_request {
	struct tp_wire_output *output;
	unsigned tag;
	bool activate;
};

struct tp_wire_desktop_options {
	void *data;
	void (*window_request)(struct tp_wire_window *, enum tp_wire_desktop_action,
		struct tp_wire_output *, bool enabled, void *);
	void (*workspace_commit)(const struct tp_wire_workspace_request *, size_t, void *);
};

/* Enable after shell and before listening or adopting clients. Callbacks
 * may publish state. Defer dispatch and destructive host operations until
 * the callback returns. */
bool tp_wire_desktop_enable(struct tp_wire_display *, const struct tp_wire_desktop_options *);
bool tp_wire_desktop_window_state(struct tp_wire_window *, struct tp_wire_output *,
	bool activated, bool fullscreen);
/* First publication creates this output's group. Low nine bits name tags
 * 1 through 9. Output removal retires the group. */
bool tp_wire_desktop_tags(struct tp_wire_output *, uint32_t active);

#endif
