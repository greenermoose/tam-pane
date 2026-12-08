/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>

bool tp_scene_env_valid(bool *out_use_tam) {
	if (out_use_tam)
		*out_use_tam = true;
	const char *choice = getenv("TAM_PANE_SCENE");
	if (!choice || !*choice || strcmp(choice, "tam") == 0)
		return true;
	if (strcmp(choice, "wlr") == 0) {
		tam_log_error("TAM_PANE_SCENE=wlr was retired in P6 0.7.23; "
			"tam-pane owns scene present");
		return false;
	}
	tam_log_error("unknown TAM_PANE_SCENE='%s' (expected 'tam')",
		choice);
	return false;
}

bool tp_scene_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_scene_env_valid(&use_tam))
		return false;
	return use_tam;
}
