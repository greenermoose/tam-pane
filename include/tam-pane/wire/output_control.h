/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef TP_WIRE_OUTPUT_CONTROL_H
#define TP_WIRE_OUTPUT_CONTROL_H

#include "tam-pane/wire/output.h"

#define TP_WIRE_OUTPUT_MAX_MODES 64u
#define TP_WIRE_OUTPUT_MAX_GAMMA 65536u

/* A nonzero mode key identifies an advertised backend mode on this head.
 * Zero identifies its custom mode. Refresh is in mHz, scale is 24.8 fixed. */
struct tp_wire_output_mode {
	uint32_t key;
	int32_t width, height, refresh_mhz;
	bool preferred;
};

struct tp_wire_output_config {
	struct tp_wire_output *output;
	struct tp_wire_output_mode mode;
	int32_t x, y, transform, scale;
	bool enabled, adaptive_sync;
};

struct tp_wire_output_head {
	struct tp_wire_output_config config;
	const struct tp_wire_output_mode *modes;
	size_t mode_count;
	const char *serial_number;
	bool power_supported, powered;
	uint32_t gamma_size;
};

struct tp_wire_output_control_options {
	/* Runs on the display thread with a complete validated configuration.
	 * Test is observational. Apply commits exactly the requested state or
	 * rolls back before returning false. Report core geometry and physical
	 * power through the independent host APIs after successful commits.
	 * Callbacks must defer dispatch, inventory changes and teardown. */
	bool (*configure)(const struct tp_wire_output_config *, size_t, bool test, void *);
	bool (*set_power)(struct tp_wire_output *, bool enabled, void *);
	/* The table is borrowed for this call. Copy or convert it once on
	 * acceptance. NULL restores the host baseline and must succeed. */
	bool (*set_gamma)(struct tp_wire_output *, const uint16_t *, uint32_t, void *);
	void *data;
};

bool tp_wire_output_control_init(struct tp_wire_display *,
	const struct tp_wire_output_control_options *);
/* Publish a batch of new or changed heads. Omitted heads are untouched.
 * Create the core output first. Removing it withdraws its head as well.
 * Metadata sent once per head is captured on first publication. */
bool tp_wire_output_control_publish(struct tp_wire_display *,
	const struct tp_wire_output_head *, size_t);
void tp_wire_output_power_changed(struct tp_wire_output *, bool powered);

#endif
