/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

/* The leak checker of a SANITIZE=1 build calls this. The test clients leave
 * objects of libwayland-client behind, some on purpose, as a program that
 * crashes does. The compositor does not use that library, so its own leaks
 * are still reported. */
const char *__lsan_default_suppressions(void);
const char *__lsan_default_suppressions(void) {
	return "leak:libwayland-client\n";
}

const struct tp_hw_keyboard_impl iht_keyboard_impl = {
	.name = "test keyboard",
};

const struct tp_hw_pointer_impl iht_pointer_impl = {
	.name = "test pointer",
};

bool iht_pump(struct test_client *client, struct tp_server *server) {
	if (client && !ih_client_flush(client)) return false;
	if (tp_server_dispatch(server, 0) < 0) return false;
	if (client && !ih_client_poll(client)) return false;
	return true;
}

int iht_ipc_test_connect(const char *path) {
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 &&
		errno != EINPROGRESS) {
		close(fd);
		return -1;
	}
	return fd;
}

static bool ipc_test_exchange_len(struct test_client *tc, struct tp_server *s,
								  const char *path, const char *req, size_t rlen,
								  char *out, size_t out_size) {
	out[0] = '\0';
	int fd = iht_ipc_test_connect(path);
	if (fd < 0)
		return false;
	size_t woff = 0, roff = 0;
	for (unsigned int i = 0; i < 200; i++) {
		while (woff < rlen) {
			ssize_t n = write(fd, req + woff, rlen - woff);
			if (n > 0)
				woff += (size_t)n;
			else
				break;
		}
		if (!iht_pump(tc, s)) {
			close(fd);
			return false;
		}
		for (;;) {
			if (roff + 1 >= out_size)
				break;
			ssize_t n = read(fd, out + roff, out_size - 1 - roff);
			if (n > 0) {
				roff += (size_t)n;
				out[roff] = '\0';
			} else {
				break;
			}
		}
		if (strncmp(out, "ERR ", 4) == 0 && strchr(out, '\n') != NULL) {
			close(fd);
			return true;
		}
		if (strstr(out, "\nEND\n") != NULL || strcmp(out, "OK\nEND\n") == 0) {
			close(fd);
			return true;
		}
	}
	close(fd);
	return roff > 0;
}

bool iht_ipc_test_exchange(struct test_client *tc, struct tp_server *s,
							  const char *path, const char *req, char *out,
							  size_t out_size) {
	return ipc_test_exchange_len(tc, s, path, req, strlen(req), out, out_size);
}

bool iht_ipc_test_insert_text(struct test_client *tc, struct tp_server *s,
								 const char *path, uint64_t wid,
								 const char *text, size_t len,
								 char *out, size_t out_size) {
	char hdr[64];
	int hlen = snprintf(hdr, sizeof(hdr), "insert-text 0x%llx %zu\n",
						(unsigned long long)wid, len);
	assert(hlen > 0 && (size_t)hlen < sizeof(hdr));
	size_t total = (size_t)hlen + len;
	char *buf = malloc(total);
	assert(buf);
	memcpy(buf, hdr, (size_t)hlen);
	if (len > 0)
		memcpy(buf + hlen, text, len);
	bool ok = ipc_test_exchange_len(tc, s, path, buf, total, out, out_size);
	free(buf);
	return ok;
}

void iht_send_key(struct tp_hw_keyboard *keyboard, uint32_t code,
		uint32_t state, uint32_t time) {
	struct tp_hw_keyboard_key_event event = {
		.time_msec = time,
		.keycode = code,
		.update_state = true,
		.state = state,
	};
	tp_hw_keyboard_notify_key(keyboard, &event);
}

/* Send actual modifier/key events through the compositor keyboard path. */
void iht_chord_mod(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl, bool alt) {
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 50);
	if (shift) iht_send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 51);
	if (ctrl) iht_send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 52);
	if (alt) iht_send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 53);
	iht_send_key(kb, code, WL_KEYBOARD_KEY_STATE_PRESSED, 54);
	iht_send_key(kb, code, WL_KEYBOARD_KEY_STATE_RELEASED, 55);
	if (alt) iht_send_key(kb, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 56);
	if (ctrl) iht_send_key(kb, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 57);
	if (shift) iht_send_key(kb, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 58);
	iht_send_key(kb, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 59);
}

void iht_chord(struct tp_hw_keyboard *kb, unsigned int code, bool shift,
		bool ctrl) {
	iht_chord_mod(kb, code, shift, ctrl, false);
}

void iht_tap_key(struct tp_hw_keyboard *kb, unsigned int code) {
	iht_send_key(kb, code, WL_KEYBOARD_KEY_STATE_PRESSED, 56);
	iht_send_key(kb, code, WL_KEYBOARD_KEY_STATE_RELEASED, 57);
}

void iht_emit_motion(struct tp_server *s, struct tp_hw_pointer *pointer,
		double dx, double dy, uint32_t time) {
	struct tp_hw_pointer_motion_event motion = {
		.pointer = pointer,
		.time_msec = time,
		.delta_x = dx,
		.delta_y = dy,
		.unaccel_dx = dx,
		.unaccel_dy = dy,
	};
	tp_signal_emit_mutable(&s->cursor->events.motion, &motion);
}

void iht_emit_button(struct tp_server *s, struct tp_hw_pointer *pointer,
		uint32_t btn, enum tp_hw_pointer_button_state state, uint32_t time) {
	struct tp_hw_pointer_button_event button = {
		.pointer = pointer,
		.time_msec = time,
		.button = btn,
		.state = state,
	};
	tp_signal_emit_mutable(&s->cursor->events.button, &button);
}

char iht_hook_events[32][128];
int iht_hook_event_count;

void iht_record_hook_spawn(const char *cmd) {
	if (iht_hook_event_count < 32)
		snprintf(iht_hook_events[iht_hook_event_count++], sizeof(iht_hook_events[0]), "%s",
				 cmd);
}

bool iht_has_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < iht_hook_event_count; i++) {
		if (strncmp(iht_hook_events[i], prefix, n) == 0)
			return true;
	}
	return false;
}

int iht_find_hook_event(const char *prefix) {
	size_t n = strlen(prefix);
	for (int i = 0; i < iht_hook_event_count; i++) {
		if (strncmp(iht_hook_events[i], prefix, n) == 0)
			return i;
	}
	return -1;
}

unsigned int iht_last_vt;

bool iht_mock_change_vt(struct tp_server *s, unsigned int vt) {
	(void)s;
	iht_last_vt = vt;
	return true;
}

bool iht_key_consumed(struct tp_server *s, uint32_t code) {
	return tp_keyboard_key_consumed(s, code);
}

/* A hook feedback loop used to keep the event loop spinning forever; turn
 * that hang into a test failure. */
void iht_on_hang_alarm(int sig) {
	(void)sig;
	static const char msg[] = "test_input_headless: hung (event loop never "
							  "returned)\n";
	if (write(2, msg, sizeof(msg) - 1) < 0) {
	}
	_exit(1);
}

bool iht_client_roundtrip(struct test_client *client, struct tp_server *host) {
	struct ih_sync_state sync = {0};
	ih_client_sync_begin(client, &sync);
	for (int i = 0; i < 1000 && !sync.done; i++)
		if (!iht_pump(client, host))
			return false;
	return sync.done;
}

int main(int argc, char **argv) {
	if (argc == 4 && !strcmp(argv[1], "--probe-wayland-peer"))
		return ih_probe_launched_wayland_peer(argv[2], argv[3]);
	struct input_run run = { .client.shm_fd = -1, .lua_dir = "/tmp/tam-pane-headless-lua.XXXXXX" };
	tp_settings_defaults(&run.server.settings);
	/* Native public for probes that already run on the public socket.
	 * Other native_* cases still adopt a private peer through the
	 * legacy fixture until their host wiring is public-ready. */
	bool public_probe = argc == 2 && !strcmp(argv[1], "--native-public");
	if (!tp_server_init(&run.server) || !tp_server_start(&run.server)) {
		fprintf(stderr, "headless input: compositor setup failed\n");
		tp_server_finish(&run.server);
		return 1;
	}
	tp_hw_keyboard_init(&run.keyboard, &iht_keyboard_impl, "test keyboard");
	tp_keyboard_add(&run.server, &run.keyboard.base);
	tp_hw_pointer_init(&run.pointer, &iht_pointer_impl, "test pointer");
	tp_pointer_add(&run.server, &run.pointer.base);
	tp_input_update_caps(&run.server);
	if (public_probe)
		return iht_test_native_public(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-lock-idle") == 0)
		return iht_test_native_lock_idle(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-data") == 0)
		return iht_test_native_data(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-desktop") == 0)
		return iht_test_native_desktop(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-output-control") == 0)
		return iht_test_native_output_control(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-capture") == 0)
		return iht_test_native_capture(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-compose") == 0) {
		const char *program = getenv("TAM_TEST_INPUT");
		assert(program && *program);
		return iht_test_native_compose(&run.server, &run.keyboard, &run.pointer, program);
	}
	if (argc == 2 && strcmp(argv[1], "--bar-drag") == 0)
		return iht_test_bar_drag(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--panel-keyboard") == 0)
		return iht_test_panel_keyboard(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--composer") == 0)
		return iht_test_composer(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-ime") == 0)
		return iht_test_native_ime(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--native-scene") == 0)
		return iht_test_native_scene(&run.server, &run.keyboard, &run.pointer);
	if (argc == 2 && strcmp(argv[1], "--desktop-selector") == 0) {
		int status = iht_test_desktop_selector(&run.server, &run.keyboard, &run.pointer);
		tp_hw_pointer_finish(&run.pointer);
		tp_hw_keyboard_finish(&run.keyboard);
		tp_server_finish(&run.server);
		return status;
	}
	if (argc == 2 && (strcmp(argv[1], "--mirror") == 0 ||
			strcmp(argv[1], "--tiled-drop") == 0)) {
		int status = strcmp(argv[1], "--mirror") == 0
			? iht_test_mirror_mode(&run.server, &run.keyboard, &run.pointer)
			: iht_test_tiled_drop(&run.server, &run.keyboard, &run.pointer);
		tp_hw_pointer_finish(&run.pointer);
		tp_hw_keyboard_finish(&run.keyboard);
		tp_server_finish(&run.server);
		return status;
	}
	if ((argc == 4 || argc == 5) && strcmp(argv[1], "--dock") == 0) {
		int status = iht_test_dock_popup(&run.server, &run.pointer, &run.keyboard, argv[2], argv[3],
			argc == 5 ? argv[4] : NULL);
		tp_hw_pointer_finish(&run.pointer);
		tp_hw_keyboard_finish(&run.keyboard);
		tp_server_finish(&run.server);
		return status;
	}
	if (argc == 3 && !strcmp(argv[1], "--nested-keys")) {
		int status = iht_test_nested_keys(&run.server, &run.keyboard, &run.pointer, argv[2]);
		tp_hw_pointer_finish(&run.pointer);
		tp_hw_keyboard_finish(&run.keyboard);
		tp_server_finish(&run.server);
		return status;
	}
	if (argc == 3) {
		int status = iht_test_nested_pointer(&run.server, &run.pointer, argv[1],
			(float)atof(argv[2]));
		tp_hw_pointer_finish(&run.pointer);
		tp_hw_keyboard_finish(&run.keyboard);
		tp_server_finish(&run.server);
		return status;
	}
	if (!ih_run_keys(&run)) goto fail;
	if (!ih_run_drag(&run)) goto fail;
	if (!ih_run_layers(&run)) goto fail;
	if (!ih_run_hooks(&run)) goto fail;
	if (!ih_run_shell(&run)) goto fail;
	if (!ih_run_protocols(&run)) goto fail;
	if (!ih_run_ipc(&run)) goto fail;
	if (!ih_run_controls(&run)) goto fail;
	if (!ih_run_recovery(&run)) goto fail;
	unlink(run.lua_cfg);
	rmdir(run.lua_dir);

	ih_client_display_disconnect(&run.client);
	if (run.client.shm_data && run.client.shm_data != MAP_FAILED)
		munmap(run.client.shm_data, 16);
	if (run.client.shm_fd >= 0) close(run.client.shm_fd);
	tp_hw_pointer_finish(&run.pointer);
	tp_hw_keyboard_finish(&run.keyboard);
	tp_server_finish(&run.server);
	if (run.ipc_sock_path[0])
		CHECK(access(run.ipc_sock_path, F_OK) != 0);
	CHECK_DONE("test_input_headless");

fail:
	if (run.client.display) ih_client_display_disconnect(&run.client);
	if (run.client.shm_data && run.client.shm_data != MAP_FAILED)
		munmap(run.client.shm_data, 16);
	if (run.client.shm_fd >= 0) close(run.client.shm_fd);
	tp_hw_pointer_finish(&run.pointer);
	tp_hw_keyboard_finish(&run.keyboard);
	tp_server_finish(&run.server);
	CHECK(false);
	CHECK_DONE("test_input_headless");
}
