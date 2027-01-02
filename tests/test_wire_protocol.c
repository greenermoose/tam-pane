/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam_wire.h>
#include <tam_wire_cursor_shape_protocol.h>
#include <tam_wire_panel_hover_protocol.h>
#include <tam_wire_guide_protocol.h>
#include <tam_wire_pointer_warp_protocol.h>
#include <tam_wire_tablet_protocol.h>
#include <tam_wire_primary_selection_protocol.h>
#include <tam_wire_text_input_protocol.h>
#include <tam_wire_layer_shell_protocol.h>
#include <tam_wire_shortcuts_inhibit_protocol.h>
#include <tam_wire_fractional_protocol.h>
#include <tam_wire_viewporter_protocol.h>
#include <tam_wire_xdg_protocol.h>
#include <wayland-util.h>

#define TP_WIRE_PAIR(name) extern const struct wl_interface name##_interface;
#include "interface-pairs.h"
#undef TP_WIRE_PAIR

struct interface_pair {
	const struct wl_interface *reference;
	const struct tam_wire_interface *wire;
};

static const struct interface_pair interfaces[] = {
#define TP_WIRE_PAIR(name) { &name##_interface, &tam_wire_##name##_interface },
#include "interface-pairs.h"
#undef TP_WIRE_PAIR
};

struct counts {
	size_t messages;
	size_t typed_args;
};

static void check_interface(const struct interface_pair *pair)
{
	const struct wl_interface *ref = pair->reference;
	const struct tam_wire_interface *wire = pair->wire;
	if (strcmp(ref->name, wire->name) != 0 ||
			(unsigned)ref->version != wire->version ||
			ref->method_count != wire->method_count ||
			ref->event_count != wire->event_count) {
		fprintf(stderr, "%s: interface name, version or counts differ\n", ref->name);
		exit(EXIT_FAILURE);
	}
}

static void check_messages(const char *iface, const char *direction,
		const struct wl_message *ref, const struct tam_wire_message *wire,
		size_t count, struct counts *counts)
{
	for (size_t opcode = 0; opcode < count; opcode++) {
		if (strcmp(ref[opcode].name, wire[opcode].name) != 0 ||
				strcmp(ref[opcode].signature, wire[opcode].signature) != 0) {
			fprintf(stderr, "%s %s %zu: expected %s (%s), got %s (%s)\n",
				iface, direction, opcode,
				ref[opcode].name, ref[opcode].signature,
				wire[opcode].name, wire[opcode].signature);
			exit(EXIT_FAILURE);
		}

		size_t arg = 0;
		for (const char *sig = ref[opcode].signature; *sig; sig++) {
			if ((*sig >= '0' && *sig <= '9') || *sig == '?')
				continue;
			const struct wl_interface *ref_type =
				ref[opcode].types ? ref[opcode].types[arg] : NULL;
			const struct tam_wire_interface *wire_type =
				wire[opcode].types ? wire[opcode].types[arg] : NULL;
			const char *ref_name = ref_type ? ref_type->name : "(none)";
			const char *wire_name = wire_type ? wire_type->name : "(none)";
			if (strcmp(ref_name, wire_name) != 0) {
				fprintf(stderr, "%s.%s %s %zu arg %zu: expected %s, got %s\n",
					iface, ref[opcode].name, direction, opcode, arg,
					ref_name, wire_name);
				exit(EXIT_FAILURE);
			}
			counts->typed_args += ref_type != NULL;
			arg++;
		}
		counts->messages++;
	}
}

int main(void)
{
	struct counts counts = {0};
	size_t interface_count = sizeof(interfaces) / sizeof(interfaces[0]);
	for (size_t i = 0; i < interface_count; i++) {
		const struct interface_pair *pair = &interfaces[i];
		const struct wl_interface *ref = pair->reference;
		const struct tam_wire_interface *wire = pair->wire;
		check_interface(pair);
		check_messages(ref->name, "request", ref->methods, wire->methods,
			wire->method_count, &counts);
		check_messages(ref->name, "event", ref->events, wire->events,
			wire->event_count, &counts);
	}
	printf("Wire protocol parity: %zu interfaces, %zu messages, %zu typed arguments\n",
		interface_count, counts.messages, counts.typed_args);
	return EXIT_SUCCESS;
}
