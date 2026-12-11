/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_DESKTOP_INTERNAL_H
#define TP_WIRE_DESKTOP_INTERNAL_H

#include "shell_internal.h"
#include "tam-pane/wire/desktop.h"

struct tp_wire_desktop {
	struct tp_wire_desktop_options options;
	struct tp_wire_foreign *windows;
	struct foreign_manager *foreign;
	struct workspace_manager *workspaces;
	struct workspace_group *groups;
	uint64_t generation, window_id, manager_id;
	bool committing;
};

bool tp_wire_foreign_enable(struct tp_wire_display *, uint32_t globals[2]);
bool tp_wire_workspace_enable(struct tp_wire_display *, uint32_t *global);
void tp_wire_foreign_map(struct tp_wire_window *);
void tp_wire_foreign_publish(struct tp_wire_window *);
void tp_wire_foreign_unmap(struct tp_wire_window *);
void tp_wire_foreign_metadata(struct tp_wire_window *, bool title);
void tp_wire_foreign_parent(struct tp_wire_window *);
void tp_wire_foreign_output_bound(struct tp_wire_output *, struct tp_wire_client *, uint32_t);
void tp_wire_foreign_output_removed(struct tp_wire_output *);
void tp_wire_workspace_output_bound(struct tp_wire_output *, struct tp_wire_client *, uint32_t);
void tp_wire_workspace_output_removed(struct tp_wire_output *);
void tp_wire_workspace_finish(struct tp_wire_display *);
void tp_wire_workspace_lock(struct tp_wire_display *);
bool tp_wire_outputs_for_client(struct tp_wire_output *, struct tp_wire_client *,
	void (*visit)(uint32_t, void *), void *);
const struct tp_wire_output_state *tp_wire_output_current(const struct tp_wire_output *);
struct tp_wire_display *tp_wire_output_display(const struct tp_wire_output *);

static inline void desktop_object(struct tp_wire_client *c, uint32_t id,
	uint16_t opcode, uint32_t object) {
	tp_wire_event(c, id, opcode, &(union tam_wire_arg){.o = object}, 1);
}

static inline void desktop_new_id(struct tp_wire_client *c, uint32_t id,
	uint16_t opcode, uint32_t child) {
	tp_wire_event(c, id, opcode, &(union tam_wire_arg){.n = child}, 1);
}

static inline void desktop_string(struct tp_wire_client *c, uint32_t id,
	uint16_t opcode, const char *value) {
	tp_wire_event(c, id, opcode, &(union tam_wire_arg){.s = value ? value : ""}, 1);
}

static inline void desktop_uint(struct tp_wire_client *c, uint32_t id,
	uint16_t opcode, uint32_t value) {
	tp_wire_event(c, id, opcode, &(union tam_wire_arg){.u = value}, 1);
}

#endif
