/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Production stub: legacy protocol managers stay out of the compositor. */
#include "tam-pane/server.h"

bool tp_fixture_install_protocols(struct tp_server *s) {
	(void)s;
	return false;
}
