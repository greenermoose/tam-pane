/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for src/backend/nested.c (P6 0.7.27). */
#include "check.h"
#include "tam-pane/nested.h"
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>

static void test_env_matrix(void) {
	bool use_tam = false;

	unsetenv("TAM_PANE_NESTED");
	CHECK(tp_nested_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "", 1);
	use_tam = true;
	CHECK(tp_nested_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "wlr", 1);
	use_tam = true;
	CHECK(tp_nested_env_valid(&use_tam) && !use_tam);
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "tam", 1);
	use_tam = false;
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "bogus", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "WLR", 1);
	CHECK(!tp_nested_env_valid(&use_tam));

	unsetenv("TAM_PANE_NESTED");
}

static void test_wrappers_null(void) {
	CHECK(!tp_backend_is_tam_nested(NULL));
	CHECK(!tp_backend_is_nested(NULL));
	CHECK(!tp_output_is_tam_nested(NULL));
	CHECK(!tp_output_is_nested(NULL));
	CHECK(!tp_input_device_is_tam_nested(NULL));
	CHECK(!tp_input_device_is_nested(NULL));
	CHECK(tp_nested_backend_get_remote_display(NULL) == NULL);
	CHECK(tp_nested_output_get_surface(NULL) == NULL);
	CHECK(tp_nested_add_output(NULL) == NULL);
}

static void test_create_without_parent(void) {
	unsetenv("WAYLAND_DISPLAY");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("DISPLAY");
	setenv("TAM_PANE_NESTED", "tam", 1);

	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	CHECK(loop != NULL);

	/* Without a parent compositor the create must fail cleanly. */
	CHECK(tp_nested_backend_create(loop) == NULL);

	wl_display_destroy(display);
	unsetenv("TAM_PANE_NESTED");
}

int main(void) {
	test_env_matrix();
	test_wrappers_null();
	test_create_without_parent();
	CHECK_DONE("test_nested_backend");
}
