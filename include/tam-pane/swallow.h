/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Terminal window swallowing: when a tiled non-terminal GUI window is launched
 * from tam-last, hide tam-last with tag 0 and give the child its exact spot;
 * when the child closes, restore tam-last to the child's current spot, tags,
 * and monitor.
 */
#ifndef TAM_PANE_SWALLOW_H
#define TAM_PANE_SWALLOW_H

#include <stdbool.h>

struct tp_client;
struct tp_rule_result;

/* Attempt to swallow an ancestor tam-last window when `child` maps.
 * Returns true if `child` replaced a tam-last window. */
bool tp_swallow_try(struct tp_client *child, const struct tp_rule_result *rule);

/* Restore the swallowed tam-last window when `child` unmaps. Call before
 * forgetting `child` from monitor layouts so the slot is preserved in-place. */
void tp_swallow_release(struct tp_client *child, bool had_focus);

/* Unlink a swallowed tam-last window that is itself unmapping/exiting. */
void tp_swallow_cancel(struct tp_client *term);

#endif
