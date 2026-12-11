/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_OUTPUT_CONTROL_INTERNAL_H
#define TP_WIRE_OUTPUT_CONTROL_INTERNAL_H

#include "server_internal.h"
#include "tam-pane/wire/output_control.h"

struct tp_wire_output_control {
	struct tp_wire_display *display;
	struct tp_wire_output_control_options options;
	struct tp_wire_control_head *heads;
	struct tp_wire_output_manager *managers;
	struct tp_wire_gamma_reader *reader;
	size_t head_count;
	uint32_t serial;
	uint64_t gamma_token;
	bool stopping;
};

struct tp_wire_control_head {
	struct tp_wire_control_head *next, **prev;
	struct tp_wire_output_control *control;
	struct tp_wire_output_config state;
	struct tp_wire_output_mode modes[TP_WIRE_OUTPUT_MAX_MODES];
	size_t mode_count, index, current_slot;
	struct tp_wire_head_binding *bindings;
	struct tp_wire_power *power;
	struct tp_wire_gamma *gamma;
	uint32_t gamma_size;
	bool powered, power_supported, announced;
	int32_t mm_width, mm_height;
	char description[256], make[256], model[256], serial_number[256];
};

struct tp_wire_control_head *tp_wire_output_control_head(struct tp_wire_output *);
void tp_wire_output_control_set_head(struct tp_wire_output *, struct tp_wire_control_head *);
void tp_wire_output_control_remove(struct tp_wire_output *);
void tp_wire_output_control_finish(struct tp_wire_display *);
bool tp_wire_power_gamma_init(struct tp_wire_output_control *, uint32_t globals[2]);
void tp_wire_power_gamma_update(struct tp_wire_control_head *, bool, bool, uint32_t);
void tp_wire_power_gamma_remove(struct tp_wire_control_head *);
void tp_wire_gamma_reader_finish(struct tp_wire_output_control *);

#endif
