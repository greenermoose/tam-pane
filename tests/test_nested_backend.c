/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Unit tests for src/backend/nested.c (P6 0.7.29). */
#include "check.h"
#include "tam-pane/nested.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server-core.h>

static void test_env_matrix(void) {
	bool use_tam = false;

	unsetenv("TAM_PANE_NESTED");
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "", 1);
	use_tam = false;
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "wlr", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "WLR", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "tam", 1);
	use_tam = false;
	CHECK(tp_nested_env_valid(&use_tam) && use_tam);
	CHECK(tp_nested_env_use_tam());

	setenv("TAM_PANE_NESTED", "bogus", 1);
	CHECK(!tp_nested_env_valid(&use_tam));
	CHECK(!tp_nested_env_use_tam());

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
	char tmpl[] = "/tmp/tam-pane-nested-none.XXXXXX";
	char *empty_runtime = mkdtemp(tmpl);
	CHECK(empty_runtime != NULL);

	char *old_runtime = getenv("XDG_RUNTIME_DIR");
	char old_runtime_copy[256];
	bool had_runtime = old_runtime != NULL;
	if (had_runtime) {
		CHECK(snprintf(old_runtime_copy, sizeof(old_runtime_copy), "%s",
			old_runtime) < (int)sizeof(old_runtime_copy));
	}

	unsetenv("WAYLAND_DISPLAY");
	unsetenv("WAYLAND_SOCKET");
	unsetenv("DISPLAY");
	unsetenv("TAM_PANE_NESTED");
	/* Isolate from the live session socket so wl_display_connect(NULL)
	 * cannot fall back to $XDG_RUNTIME_DIR/wayland-0. */
	setenv("XDG_RUNTIME_DIR", empty_runtime, 1);

	struct wl_display *display = wl_display_create();
	CHECK(display != NULL);
	struct wl_event_loop *loop = wl_display_get_event_loop(display);
	CHECK(loop != NULL);

	/* Without a parent compositor the create must fail cleanly. */
	CHECK(tp_nested_backend_create(loop) == NULL);

	wl_display_destroy(display);
	if (had_runtime)
		setenv("XDG_RUNTIME_DIR", old_runtime_copy, 1);
	else
		unsetenv("XDG_RUNTIME_DIR");
	rmdir(empty_runtime);
}

int main(void) {
	test_env_matrix();
	test_wrappers_null();
	test_create_without_parent();
	CHECK_DONE("test_nested_backend");
}
