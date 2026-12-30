/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

struct held_present {
	struct tp_listener listener;
	struct tp_monitor *monitor;
	struct tp_hw_output_event_present event;
	bool ready;
};

struct sampled_buffer {
	struct tp_listener commit;
	struct tp_hw_buffer *buffer;
};

static void sample_output_buffer(struct tp_listener *listener, void *data) {
	struct sampled_buffer *sample = tp_container_of(listener, sample, commit);
	const struct tp_hw_output_event_commit *event = data;
	if (!(event->state->committed & TP_HW_OUTPUT_STATE_BUFFER))
		return;
	tp_hw_buffer_unlock(sample->buffer);
	sample->buffer = tp_hw_buffer_lock(event->state->buffer);
}

static uint32_t *read_scene_pixels(struct tp_hw_renderer *renderer,
	struct tp_hw_buffer *buffer) {
	struct tp_hw_texture *texture = tp_hw_texture_from_buffer(renderer, buffer);
	assert(texture);
	size_t stride = (size_t)buffer->width * sizeof(uint32_t);
	uint32_t *pixels = malloc(stride * buffer->height);
	assert(pixels && tp_hw_texture_read_pixels(texture,
		&(struct tp_hw_texture_read_pixels_options){
			.data = pixels, .format = DRM_FORMAT_XRGB8888, .stride = stride}));
	tp_hw_texture_destroy(texture);
	return pixels;
}

static void check_feedback_frame_pixels(struct tp_monitor *monitor,
	struct tp_hw_buffer *actual) {
	assert(actual);
	struct tp_swapchain reference_chain = {0};
	assert(tp_swapchain_configure_output(&reference_chain, monitor->output,
		monitor->server->allocator, NULL));
	struct tp_hw_buffer *reference = tp_scene_render_to_swapchain(monitor,
		&reference_chain, true);
	assert(reference && reference->width == actual->width &&
		reference->height == actual->height);
	uint32_t *a = read_scene_pixels(monitor->server->renderer, actual);
	uint32_t *b = read_scene_pixels(monitor->server->renderer, reference);
	size_t count = (size_t)actual->width * actual->height;
	bool equal = true;
	for (size_t i = 0; i < count && equal; ++i)
		equal = ((a[i] ^ b[i]) & 0xffffff) == 0;
	CHECK(equal);
	free(a);
	free(b);
	tp_hw_buffer_unlock(reference);
	tp_swapchain_finish(&reference_chain);
}

static void hold_present(struct tp_listener *listener, void *data) {
	struct held_present *held = tp_container_of(listener, held, listener);
	held->event = *(struct tp_hw_output_event_present *)data;
	held->ready = true;
}

static void hold_output(struct held_present *held, struct tp_monitor *monitor) {
	*held = (struct held_present){.monitor = monitor, .listener.notify = hold_present};
	tp_list_remove(&monitor->present.link);
	tp_signal_add(&monitor->output->events.present, &held->listener);
}

static void restore_output(struct held_present *held) {
	tp_list_remove(&held->listener.link);
	tp_signal_add(&held->monitor->output->events.present, &held->monitor->present);
}

void iht_native_connect(struct test_client *client, struct tp_server *server,
	unsigned roles, bool public) {
	(void)public;
	if (!roles) {
		assert(ih_client_connect_native_socket(client, server->socket));
	} else {
		int pair[2];
		assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
		assert(tp_server_adopt_native_peer(server, pair[0], roles));
		assert(ih_client_connect_native_fd(client, pair[1]));
	}
	assert(iht_client_roundtrip(client, server));
}

static void wait_held(struct test_client *client, struct tp_server *server,
	struct held_present *held) {
	for (unsigned i = 0; i < 200 && !held->ready; i++) {
		usleep(1000);
		assert(iht_client_roundtrip(client, server));
	}
	assert(held->ready);
}

void iht_float_window_at_origin(struct tp_server *server,
	struct test_client *client, const char *app_id, int w, int h)
{
	struct tp_client *wc = NULL, *it;
	tp_list_for_each(it, &server->clients, link) {
		struct tp_wire_window *win = it->wire_window;
		const char *title = win ? tp_wire_window_current(win)->title : NULL;
		if (!wc && title && !strcmp(title, app_id))
			wc = it;
	}
	if (!wc)
		tp_list_for_each(it, &server->clients, link) {
			const char *id = tp_client_app_id(it);
			if (!wc && id && !strcmp(id, "tam-pane-test"))
				wc = it;
		}
	if (!wc)
		tp_list_for_each(it, &server->clients, link) {
			if (!wc && it->wire_window)
				wc = it;
		}
	CHECK(wc != NULL);
	if (!wc)
		return;
	wc->float_geom = (struct tp_rect){.x = 0, .y = 0, .w = w, .h = h};
	tp_client_set_floating(wc, true);
	wc->float_geom.x = 0;
	wc->float_geom.y = 0;
	tp_arrange_all(server);
	for (int i = 0; i < 200 && !wc->content_shown; i++)
		assert(iht_client_roundtrip(client, server));
}

int iht_test_native_lock_idle(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client native = {0}, locker = {0}, public = {0};
	struct tp_monitor *primary = server->selmon;
	iht_native_connect(&native, server, 0, false);
	iht_native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	iht_native_connect(&public, server, TP_WIRE_ROLE_LOCKER | TP_WIRE_ROLE_CAPTURE, true);
	CHECK(!native.lock_mgr && locker.lock_mgr && public.lock_mgr);
	assert(native.presentation && native.idle_notifier && native.idle_inhibit_mgr &&
		native.shortcuts_inhibit_mgr);
	struct test_window window;
	configure_window(&native, &window, "Native present");
	struct wl_buffer *red = native_pixels(&native, 64, 64, 256,
		WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	window.buffer = red;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&native, server));
	assert(window.configured && iht_client_roundtrip(&native, server));
	iht_float_window_at_origin(server, &native, "Native present", 64, 64);
	CHECK(iht_native_capture_pixel(server, &public, 4, 4) == 0xff0000);

	/* A feedback-only commit must still be sampled when the window's
	 * top-left is covered and the remaining pixels have not changed. */
	struct tp_scene_node *cover = tp_scene_tree_anchor(server,
		TP_LAYER_OVERLAY, TP_SCENE_ANCHOR_AFTER);
	assert(cover && tp_scene_rect_create(cover, 16, 64, (float[]){0, 0, 1, 1}));
	CHECK(iht_native_capture_pixel(server, &public, 4, 4) == 0x0000ff);
	CHECK(iht_native_capture_pixel(server, &public, 24, 4) == 0xff0000);
	/* Bring every rotating output buffer up to date before measuring
	 * the feedback-only update. */
	struct tp_damage_ring *ring = tp_scene_output_damage_ring(primary);
	assert(ring);
	CHECK(primary->scene_output != NULL);
	CHECK(tp_scene_output_damage_ring(primary) == ring);
	for (unsigned i = 0; i < TP_SWAPCHAIN_CAP + 1; ++i) {
		tp_monitor_schedule_frame(primary);
		tp_hw_output_send_frame(primary->output);
		assert(iht_client_roundtrip(&native, server));
	}
	for (unsigned i = 0; i < 50 && primary->output->frame_pending; ++i) {
		usleep(1000);
		assert(iht_client_roundtrip(&native, server));
	}

	struct held_present first;
	struct native_feedback shown = {0}, dropped = {0};
	struct sampled_buffer sample = {.commit.notify = sample_output_buffer};
	tp_signal_add(&primary->output->events.commit, &sample.commit);
	hold_output(&first, primary);
	ih_client_presentation_feedback(&native, window.surface, &shown);
	ih_client_surface_commit(window.surface);
	wait_held(&native, server, &first);
	tp_list_remove(&sample.commit.link);
	for (size_t i = 0; i < TP_DAMAGE_RING_SLOTS; ++i)
		CHECK(tp_region_empty(&ring->slots[i].damage));
	check_feedback_frame_pixels(primary, sample.buffer);
	tp_hw_buffer_unlock(sample.buffer);
	CHECK(!shown.presented && !shown.discarded);
	struct tp_hw_output_event_present stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	assert(iht_client_roundtrip(&native, server));
	CHECK(!shown.presented && !shown.discarded);
	primary->present.notify(&primary->present, &first.event);
	assert(iht_client_roundtrip(&native, server));
	CHECK(shown.presented == 1 && shown.output == native.output &&
		shown.time.tv_sec == first.event.when.tv_sec &&
		shown.time.tv_nsec == first.event.when.tv_nsec);
	first.ready = false;
	ih_client_presentation_feedback(&native, window.surface, &dropped);
	ih_client_surface_commit(window.surface);
	wait_held(&native, server, &first);
	first.event.presented = false;
	primary->present.notify(&primary->present, &first.event);
	assert(iht_client_roundtrip(&native, server));
	CHECK(!dropped.presented && dropped.discarded == 1);
	restore_output(&first);
	tp_scene_node_destroy(cover);

	void *inhibitor = ih_client_idle_inhibit(&native, window.surface);
	struct test_idle_state normal = {0}, input = {0};
	void *notice = ih_client_idle_notification(&native, 0, false, &normal);
	void *raw = ih_client_idle_notification(&native, 0, true, &input);
	assert(iht_client_roundtrip(&native, server));
	CHECK(server->idle_inhibited && !normal.idled && input.idled);
	assert(tp_cursor_warp(server->cursor, &pointer->base, 8, 8));
	iht_emit_motion(server, pointer, 1, 1, 10);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED, 11);
	iht_emit_button(server, pointer, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED, 12);
	struct test_shortcut_inhibit_state shortcut = {0};
	void *shortcut_object = ih_client_shortcuts_inhibit(&native, window.surface);
	ih_client_shortcuts_inhibit_listen(shortcut_object, &shortcut);
	assert(iht_client_roundtrip(&native, server));
	CHECK(input.resumed && !normal.resumed && shortcut.active &&
		tp_native_shortcuts_inhibited(server));
	const char bind[] = "tp.bind('F9', function() end)";
	assert(tp_lua_exec_string(server->lua, bind, sizeof(bind) - 1, "native-shortcut",
		100000, 100, &server->settings, &server->settings, NULL, 0));
	iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 13);
	CHECK(!iht_key_consumed(server, KEY_F9));
	iht_send_key(keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 14);
	assert(iht_client_roundtrip(&native, server));
	CHECK(native.key_events == 2 && native.keys[0] == KEY_F9);
	native.key_events = 0;

	struct tp_hw_output *extra = tp_headless_add_output(primary->output->backend, 320, 240);
	assert(extra && iht_client_roundtrip(&locker, server));
	struct tp_monitor *other = extra->data;
	struct held_present second;
	hold_output(&first, primary);
	hold_output(&second, other);
	struct test_lock_state state = {0}, denied = {0};
	void *lock = ih_client_session_lock(&locker, &state);
	wait_held(&locker, server, &first);
	wait_held(&locker, server, &second);
	CHECK(server->locked && !state.locked);
	void *rival = ih_client_session_lock(&public, &denied);
	assert(iht_client_roundtrip(&public, server));
	CHECK(denied.finished && !denied.locked);
	ih_client_session_lock_destroy(rival);
	stale = first.event;
	stale.commit_seq--;
	primary->present.notify(&primary->present, &stale);
	other->present.notify(&other->present, &second.event);
	assert(iht_client_roundtrip(&locker, server));
	CHECK(!state.locked);
	primary->present.notify(&primary->present, &first.event);
	assert(iht_client_roundtrip(&locker, server));
	CHECK(state.locked);
	restore_output(&first);
	restore_output(&second);
	CHECK(iht_native_capture_fails(server, &public));
	assert(iht_client_roundtrip(&native, server));
	CHECK(normal.idled && !server->idle_inhibited && !tp_native_shortcuts_inhibited(server));
	CHECK(!native.keyboard_focus && !native.pointer_focus);

	/* Only the acknowledged native locker receives input. */
	struct wl_surface *surface = ih_client_create_surface(&locker);
	struct test_lock_surf_state configured = {.client = &locker, .surface = surface};
	void *role = ih_client_session_lock_surface(lock, surface, locker.output, &configured);
	assert(iht_client_roundtrip(&locker, server));
	assert(iht_client_roundtrip(&locker, server));
	CHECK(configured.configured && tp_native_lock_surface_count(server) == 1);
	CHECK(iht_native_capture_fails(server, &public));
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 20);
	iht_send_key(keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 21);
	assert(iht_client_roundtrip(&locker, server));
	CHECK(locker.keyboard_focus == surface && locker.key_events == 2);
	assert(iht_client_roundtrip(&native, server));
	CHECK(native.key_events == 0 && normal.resumed);

	ih_client_proxy_destroy((void *)role);
	ih_client_proxy_destroy((void *)surface);
	ih_client_proxy_destroy((void *)lock);
	ih_client_disconnect(&locker);
	assert(iht_client_roundtrip(&native, server));
	CHECK(server->locked && !tp_native_lock_has_owner(server));
	CHECK(iht_native_capture_fails(server, &public));

	locker = (struct test_client){0};
	iht_native_connect(&locker, server, TP_WIRE_ROLE_LOCKER, false);
	hold_output(&second, other);
	state = (struct test_lock_state){0};
	lock = ih_client_session_lock(&locker, &state);
	wait_held(&locker, server, &second);
	CHECK(!state.locked);
	CHECK(tp_output_power_set(server, extra, false));
	assert(iht_client_roundtrip(&locker, server));
	second.ready = false;
	CHECK(tp_output_power_set(server, extra, true));
	uint32_t power_commit = extra->commit_seq;
	for (unsigned i = 0; i < 200 &&
			(!second.ready || second.event.commit_seq == power_commit); i++) {
		usleep(1000);
		assert(iht_client_roundtrip(&locker, server));
	}
	CHECK(second.ready && second.event.commit_seq != power_commit &&
		second.event.presented && server->locked);
	restore_output(&second);
	tp_hw_output_destroy(extra);
	for (unsigned i = 0; i < 200 && !state.locked; i++) {
		usleep(1000);
		assert(iht_client_roundtrip(&locker, server));
	}
	CHECK(state.locked);
	ih_client_session_lock_unlock_and_destroy(lock);
	assert(iht_client_roundtrip(&locker, server));
	CHECK(!server->locked && iht_native_capture_pixel(server, &public, 4, 4) == 0xff0000);
	assert(iht_client_roundtrip(&native, server));
	CHECK(server->idle_inhibited);

	ih_client_proxy_destroy(shortcut_object);
	ih_client_proxy_destroy(inhibitor);
	ih_client_proxy_destroy(notice);
	ih_client_proxy_destroy(raw);
	ih_client_buffer_destroy(red);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_disconnect(&native);
	ih_client_disconnect(&locker);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_lock_idle");
}



static void native_data_transfer(struct tp_server *server, struct test_client *source,
	struct test_client *target, struct wl_data_offer *core,
	struct ext_data_control_offer_v1 *control,
	struct zwp_primary_selection_offer_v1 *primary) {
	int fd[2];
	assert(pipe2(fd, O_CLOEXEC | O_NONBLOCK) == 0);
	if (core)
		ih_client_data_offer_receive(core, "text/plain", fd[1]);
	else if (control)
		ih_client_ext_data_offer_receive(control, "text/plain", fd[1]);
	else
		ih_client_primary_offer_receive(primary, "text/plain", fd[1]);
	close(fd[1]);
	assert(iht_client_roundtrip(target, server));
	assert(iht_client_roundtrip(source, server));
	char bytes[7];
	CHECK(read(fd[0], bytes, sizeof(bytes)) == 7 && memcmp(bytes, "clip-ok", 7) == 0);
	close(fd[0]);
}

static void native_data_move(struct tp_server *s, struct tp_hw_pointer *pointer,
	int x, int y) {
	assert(tp_cursor_warp(s->cursor, &pointer->base, x, y));
	iht_emit_motion(s, pointer, 0, 0, (uint32_t)tam_monotonic_ms());
}

static void native_data_button(struct tp_server *s, struct tp_hw_pointer *pointer, bool down) {
	iht_emit_button(s, pointer, BTN_LEFT, down ? WL_POINTER_BUTTON_STATE_PRESSED :
		WL_POINTER_BUTTON_STATE_RELEASED, (uint32_t)tam_monotonic_ms());
}

int iht_test_native_data(struct tp_server *s, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client a = {0}, b = {0}, public = {0};
	struct native_data_client origin = {0}, target = {0};
	iht_native_connect(&a, s, 0, false);
	iht_native_connect(&b, s, 0, false);
	iht_native_connect(&public, s, TP_WIRE_ROLE_CAPTURE, true);
	assert(a.data_device_mgr && b.data_device_mgr && b.primary_selection_mgr &&
		b.ext_data_control_mgr && a.wlr_data_control_mgr);

	struct test_ext_dc_state control = {0};
	void *ext = ih_client_ext_data_device(&b, &control);
	void *wlr = ih_client_wlr_data_device(&a);
	struct zwp_primary_selection_offer_v1 *primary_offer = NULL;
	void *primary_device = ih_client_primary_selection_device(&b, &primary_offer);
	ih_client_data_device_listener(&a, &origin);
	ih_client_data_device_listener(&b, &target);

	a.buffer = native_pixels(&a, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	b.buffer = native_pixels(&b, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xff0000ff, NULL);
	public.buffer = native_pixels(&public, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffffff00, NULL);
	enum { TOP = IH_LAYER_ANCHOR_TOP, LEFT = IH_LAYER_ANCHOR_LEFT,
		RIGHT = IH_LAYER_ANCHOR_RIGHT,
		ON_DEMAND = IH_LAYER_KB_ON_DEMAND };
	struct test_layer left, right, middle;
	create_layer(&a, &left, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | LEFT, 64, 64, 0, ON_DEMAND);
	create_layer(&b, &right, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP | RIGHT, 64, 64, 0, ON_DEMAND);
	create_layer(&public, &middle, ZWLR_LAYER_SHELL_V1_LAYER_TOP, TOP, 64, 64, 0, ON_DEMAND);
	for (int i = 0; i < 3; i++) {
		assert(iht_client_roundtrip(&a, s) && iht_client_roundtrip(&b, s) &&
			iht_client_roundtrip(&public, s));
	}
	assert(left.configured && right.configured && middle.configured);
	struct tp_rect output = s->selmon->area;
	int ax = output.x + 8, bx = output.x + output.w - 48;
	int mx = output.x + output.w / 2, y = output.y + 8;

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(iht_client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface && a.pointer_button_serial);
	struct wl_data_source *rejected = native_source(&a, &origin, false);
	ih_client_data_device_set_selection(&a, rejected, a.pointer_button_serial + 512);
	assert(iht_client_roundtrip(&a, s));
	CHECK(!origin.selection && origin.cancelled == 1);
	ih_client_data_source_destroy(rejected);
	struct wl_data_source *clip = native_source(&a, &origin, false);
	ih_client_data_device_set_selection(&a, clip, a.pointer_button_serial);
	assert(iht_client_roundtrip(&a, s));
	CHECK(origin.selection);
	native_data_button(s, pointer, false);

	void *primary = ih_client_wlr_data_source(&a, "text/plain");
	ih_client_wlr_set_primary_selection(wlr, primary);
	assert(iht_client_roundtrip(&a, s) && iht_client_roundtrip(&b, s));
	CHECK(control.sel_offer && control.prim_offer);
	assert(control.prim_offer);
	native_data_transfer(s, &a, &b, NULL, control.prim_offer, NULL);
	CHECK(!primary_offer);

	native_data_move(s, pointer, bx, y);
	native_data_button(s, pointer, true);
	native_data_button(s, pointer, false);
	assert(iht_client_roundtrip(&a, s) && iht_client_roundtrip(&b, s));
	CHECK(!a.keyboard_focus && target.selection && b.keyboard_focus == right.surface);
	assert(target.selection);
	native_data_transfer(s, &a, &b, target.selection, NULL, NULL);
	assert(primary_offer);
	native_data_transfer(s, &a, &b, NULL, NULL, primary_offer);
	ih_client_ext_set_primary_selection(ext, NULL);
	assert(iht_client_roundtrip(&b, s));
	CHECK(!control.prim_offer && !primary_offer);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(iht_client_roundtrip(&a, s));
	struct wl_data_source *drag = native_source(&a, &origin, true);
	struct wl_surface *icon = ih_client_create_surface(&a);
	struct wl_buffer *green = native_pixels(&a, 16, 16, 64, WL_SHM_FORMAT_XRGB8888,
		0xff00ff00, NULL);
	ih_client_data_device_start_drag(&a, drag, left.surface, icon, a.pointer_button_serial);
	ih_client_surface_offset(icon, 2, 0);
	native_set_buffer(icon, green);
	assert(iht_client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s) && origin.enters == 1);
	CHECK(iht_native_capture_pixel(s, &public, ax + 2, y) == 0x00ff00);
	native_data_move(s, pointer, mx, y);
	assert(iht_client_roundtrip(&a, s) && iht_client_roundtrip(&public, s));
	CHECK(origin.leaves == 1 && !public.pointer_focus);
	CHECK(iht_native_capture_pixel(s, &public, mx + 2, y) == 0x00ff00);
	native_data_move(s, pointer, bx, y);
	native_data_move(s, pointer, bx + 1, y);
	assert(iht_client_roundtrip(&b, s) && iht_client_roundtrip(&b, s));
	CHECK(target.enters == 1 && target.target == right.surface && target.motions == 1);
	CHECK(iht_native_capture_pixel(s, &public, bx + 3, y) == 0x00ff00);
	native_data_button(s, pointer, false);
	assert(iht_client_roundtrip(&b, s));
	CHECK(!tp_native_drag_active(s) && target.drops == 1 && target.leaves == 1);
	CHECK(b.pointer_focus == right.surface);
	CHECK(iht_native_capture_pixel(s, &public, bx + 3, y) == 0x0000ff);
	assert(target.drag);
	native_data_transfer(s, &a, &b, target.drag, NULL, NULL);
	ih_client_data_offer_finish(target.drag);
	assert(iht_client_roundtrip(&b, s) && iht_client_roundtrip(&a, s));
	CHECK(origin.finished == 1);
	ih_client_data_source_destroy(drag);

	native_data_move(s, pointer, ax, y);
	native_data_button(s, pointer, true);
	assert(iht_client_roundtrip(&a, s));
	drag = native_source(&a, &origin, true);
	ih_client_data_device_start_drag(&a, drag, left.surface, icon, a.pointer_button_serial);
	assert(iht_client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	tp_session_lock_set_native(s, true);
	native_data_button(s, pointer, false);
	assert(iht_client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s) && origin.cancelled == 2);
	CHECK(iht_native_capture_fails(s, &public));
	tp_session_lock_set_native(s, false);
	ih_client_data_source_destroy(drag);

	native_data_button(s, pointer, true);
	assert(iht_client_roundtrip(&a, s));
	CHECK(a.keyboard_focus == left.surface);
	drag = native_source(&a, &origin, true);
	ih_client_data_device_start_drag(&a, drag, left.surface, NULL, a.pointer_button_serial);
	assert(iht_client_roundtrip(&a, s));
	CHECK(tp_native_drag_active(s));
	ih_client_data_source_destroy(drag);
	assert(iht_client_roundtrip(&a, s));
	CHECK(!tp_native_drag_active(s));
	native_data_button(s, pointer, false);
	assert(iht_client_roundtrip(&a, s));
	CHECK(a.pointer_focus == left.surface && target.drops == 1);

	ih_client_surface_destroy(icon);
	ih_client_buffer_destroy(green);
	ih_client_data_source_destroy(clip);
	ih_client_wlr_data_source_destroy(primary);
	ih_client_proxy_destroy(wlr);
	if (control.sel_offer)
		ih_client_proxy_destroy(control.sel_offer);
	ih_client_proxy_destroy(ext);
	ih_client_proxy_destroy(primary_device);
	for (unsigned i = 0; i < origin.count; i++)
		ih_client_data_offer_destroy(origin.offers[i]);
	for (unsigned i = 0; i < target.count; i++)
		ih_client_data_offer_destroy(target.offers[i]);
	destroy_layer(&left);
	destroy_layer(&right);
	destroy_layer(&middle);
	ih_client_buffer_destroy(a.buffer);
	ih_client_buffer_destroy(b.buffer);
	ih_client_buffer_destroy(public.buffer);
	ih_client_disconnect(&a);
	ih_client_disconnect(&b);
	ih_client_disconnect(&public);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(s);
	CHECK_DONE("test_native_data");
}
