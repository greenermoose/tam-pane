/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/scene.h"
#include <stdlib.h>
#include <string.h>
#include <tam.h>

bool tp_scene_env_valid(bool *out_use_tam) {
	const char *choice = getenv("TAM_PANE_SCENE");
	bool use_tam = !choice || !*choice || strcmp(choice, "tam") == 0;
	if (out_use_tam)
		*out_use_tam = use_tam;
	if (!choice || !*choice || strcmp(choice, "wlr") == 0 ||
		strcmp(choice, "tam") == 0)
		return true;
	tam_log_error("unknown TAM_PANE_SCENE='%s' (expected 'wlr' or 'tam')",
		choice);
	return false;
}

bool tp_scene_env_use_tam(void) {
	bool use_tam = false;
	if (!tp_scene_env_valid(&use_tam))
		return false;
	return use_tam;
}
