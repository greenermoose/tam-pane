/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "check.h"
#include "tam-pane/scene.h"
#include <stdlib.h>

static void test_env_matrix(void) {
	bool use_tam = true;

	unsetenv("TAM_PANE_SCENE");
	CHECK(tp_scene_env_valid(&use_tam) && use_tam);
	CHECK(tp_scene_env_use_tam());

	setenv("TAM_PANE_SCENE", "", 1);
	use_tam = false;
	CHECK(tp_scene_env_valid(&use_tam) && use_tam);

	setenv("TAM_PANE_SCENE", "tam", 1);
	use_tam = false;
	CHECK(tp_scene_env_valid(&use_tam) && use_tam);
	CHECK(tp_scene_env_use_tam());

	setenv("TAM_PANE_SCENE", "wlr", 1);
	CHECK(!tp_scene_env_valid(&use_tam));
	CHECK(!tp_scene_env_use_tam());

	setenv("TAM_PANE_SCENE", "WLR", 1);
	CHECK(!tp_scene_env_valid(&use_tam));

	setenv("TAM_PANE_SCENE", "bogus", 1);
	CHECK(!tp_scene_env_valid(&use_tam));

	unsetenv("TAM_PANE_SCENE");
}

int main(void) {
	test_env_matrix();
	CHECK_DONE("test_scene_env");
}
