/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_shell(struct input_run *run) {
	/* ---- 0.1.18: privileged-protocol filter (R1 finding 9) ---- */
	/* Every global advertised by tam-pane must be explicitly classified. */
	CHECK(run->client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwlr_layer_shell_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("tam_panel_hover_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("tam_pointer_warp_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("wp_security_context_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_output_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_foreign_toplevel_image_capture_source_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("ext_data_control_manager_v1") == TP_GLOBAL_PRIVILEGED);
	CHECK(tp_security_classify_global("xdg_wm_base") == TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("unclassified_future_global_v1") == TP_GLOBAL_UNKNOWN);

	/* Cross-UID and security-context policy decisions. */
	CHECK(tp_security_allow_privileged(false, 1000, 1000) == true);
	CHECK(tp_security_allow_privileged(true, 1000, 1000) == false);
	CHECK(tp_security_allow_privileged(false, 1001, 1000) == false);
	CHECK(tp_security_allow_privileged(true, 1001, 1000) == false);

	/* Direct same-UID client sees both layer-shell and security-context-v1. */
	CHECK(run->client.layer_shell != NULL && run->client.layer_shell_name != 0);
	CHECK(run->client.security_context_mgr != NULL);

	/* Sandboxed client via wp_security_context_v1: unprivileged globals are
	 * offered, privileged globals are hidden, and binding a privileged global
	 * by its numeric name is rejected with a protocol error. */
	if (run->client.security_context_mgr) {
		char sb_dir[] = "/tmp/tam-pane-sec-XXXXXX";
		CHECK(mkdtemp(sb_dir) != NULL);
		char sb_sock[108];
		snprintf(sb_sock, sizeof(sb_sock), "%s/sandbox.sock", sb_dir);

		int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		CHECK(listen_fd >= 0);
		struct sockaddr_un addr = { .sun_family = AF_UNIX };
		snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sb_sock);
		CHECK(bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
		CHECK(listen(listen_fd, 4) == 0);

		int close_pipe[2] = { -1, -1 };
		CHECK(pipe2(close_pipe, O_CLOEXEC) == 0);

		ih_client_security_context_listener(&run->client, listen_fd, close_pipe[0]);
		close(listen_fd);
		close(close_pipe[0]);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		struct test_client sb = { .shm_fd = -1 };
		CHECK(ih_client_connect(&sb, sb_sock));
		if (sb.display) {
			for (unsigned int i = 0; i < 20; i++) {
				if (!iht_pump(&sb, &run->server)) break;
			}
			CHECK(sb.compositor != NULL);
			CHECK(sb.shm != NULL);
			CHECK(sb.wm_base != NULL);
			CHECK(sb.seat != NULL);
			CHECK(sb.has_idle_inhibit);
			CHECK(sb.has_cursor_shape);
			CHECK(sb.has_xdg_output);
			CHECK(sb.has_text_input);
			CHECK(sb.has_xdg_activation);
			CHECK(sb.has_primary_selection);
			CHECK(sb.has_xdg_decoration);
			CHECK(sb.layer_shell == NULL);
			CHECK(sb.security_context_mgr == NULL);
			CHECK(!sb.has_wlr_foreign_toplevel);
			CHECK(!sb.has_ext_foreign_toplevel);
			CHECK(!sb.has_ext_workspace);
			CHECK(!sb.has_ext_session_lock);
			CHECK(!sb.has_idle_notify);
			CHECK(!sb.has_output_power);
			CHECK(!sb.has_output_mgmt);
			CHECK(!sb.has_gamma_control);
			CHECK(!sb.has_screencopy);
			CHECK(!sb.has_image_copy);
			CHECK(!sb.has_output_capture_src);
			CHECK(!sb.has_toplevel_capture_src);
			CHECK(!sb.has_input_method);
			CHECK(!sb.has_shortcuts_inhibit);
			CHECK(!sb.has_wlr_data_control);
			CHECK(!sb.has_ext_data_control);

			/* Defense-in-depth: sandboxed clients are also denied exclusive
			 * OVERLAY focus directly at the focus predicate. */

			/* Active bind rejection: attempting to bind the hidden
			 * zwlr_layer_shell_v1 global by its numeric name must fail
			 * with a Wayland protocol error (EPROTO). */
			void *bad_bind = ih_client_bind_layer_shell(&sb, run->client.layer_shell_name);
			(void)bad_bind;
			for (unsigned int i = 0; i < 10; i++) {
				if (!iht_pump(&sb, &run->server)) break;
			}
					CHECK(ih_client_display_error(&sb) != 0);
			ih_client_display_disconnect(&sb);
		}
		close(close_pipe[1]);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		unlink(sb_sock);
		rmdir(sb_dir);
	}

	/* ---- 0.1.19: explicit focused window (R1 finding 16) ---- */
	/* Restore default bindings via reload (emergency-quit test cleared them). */
	FILE *lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("-- default bindings\n", lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&run->server.lua, run->lua_cfg, &run->server.settings, NULL, 0));

	struct test_window fw1 = {0}, fw2 = {0};
	configure_window_app(&run->client, &fw1, "fw1", "focus-win-1");
	for (unsigned int i = 0; i < 200 && !fw1.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *fc1 = tp_focused(&run->server);
	CHECK(fc1 != NULL);

	configure_window_app(&run->client, &fw2, "fw2", "focus-win-2");
	for (unsigned int i = 0; i < 200 && !fw2.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 15; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_client *fc2 = tp_focused(&run->server);
	CHECK(fc2 != NULL && fc2 != fc1);

	/* Focus fw1 explicitly so fpop belongs to the focused window. */
	tp_focus(&run->server, fc1);
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(tp_focused(&run->server) == fc1);

	/* Open an xdg popup on fw1 and give the seat's keyboard focus to the
	 * popup surface, simulating a popup grab. The positioner anchor
	 * stays inside the small test parent surface: the production
	 * positioner validation rejects anchors outside it. */
	struct test_popup fpop = { .client = &run->client };
	ih_client_create_popup_ex(&run->client, &fpop, fw1.xdg_surface, NULL,
		80, 60, 0, 0, 2, 2, IH_POS_ANCHOR_BOTTOM_LEFT,
		IH_POS_GRAVITY_BOTTOM_RIGHT, 0);
	for (unsigned int i = 0; i < 200 && !fpop.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(fpop.configured);
	struct tp_wire_surface *wpop = NULL;
	for (unsigned int i = 0; i < 200 && !wpop; i++) {
		if (!iht_pump(&run->client, &run->server)) return false;
		wpop = iht_dock_find_popup_of(fc1);
	}
	CHECK(wpop != NULL);
	if (wpop) {
		tp_native_focus_surface(&run->server, wpop);
		for (unsigned int i = 0; i < 5; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		/* Explicit focus must still report fc1, and Meta+V must still float it. */
		CHECK(tp_focused(&run->server) == fc1);
		bool was_floating = fc1->floating;
		iht_chord(&run->keyboard, KEY_V, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(fc1->floating == !was_floating);

		/* Unmapping fc1 while the popup holds seat keyboard focus must still
		 * recognize had_focus and restore focus to fc2. */
		native_popup_destroy(&fpop);
		destroy_window(&fw1);
		for (unsigned int i = 0; i < 20; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_focused(&run->server) == fc2);
	} else {
		native_popup_destroy(&fpop);
		destroy_window(&fw1);
	}
	destroy_window(&fw2);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;

	/* ---- 0.2.0: P3 shell protocols and binding gate ---- */
	CHECK(run->client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("zwp_idle_inhibit_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(run->client.has_wlr_foreign_toplevel);
	CHECK(run->client.has_ext_foreign_toplevel);
	CHECK(run->client.has_ext_workspace);
	CHECK(!run->client.has_ext_session_lock); /* hidden from non-locker */
	CHECK(run->client.has_idle_notify);
	CHECK(run->client.has_idle_inhibit);
	CHECK(run->client.has_output_power);

	/* 1) Foreign toplevel (zwlr_foreign_toplevel_manager_v1 + ext_foreign_toplevel_list_v1). */
	tp_monitor_focus(&run->server, run->mon_primary);
	CHECK(tp_desktop_select(run->mon_primary, 1, false));
	for (unsigned int i = 0; i < 10; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	struct tp_monitor *ft_output;
	tp_list_for_each(ft_output, &run->server.monitors, link) {
		if (ft_output != run->mon_primary)
			CHECK(tp_desktop_select(ft_output, 9, false));
	}
	run->client.ft_wlr_count = 0;
	run->client.ft_ext_count = 0;
	struct test_window ft1 = {0};
	configure_window_app(&run->client, &ft1, "ft-app", "ft-title-1");
	for (unsigned int i = 0; i < 200 && !ft1.configured; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	CHECK(run->client.ft_wlr_count == 1 && run->client.ft_ext_count == 1);
	if (run->client.ft_wlr_count == 1 && run->client.ft_ext_count == 1) {
		struct test_ft_wlr *fw = &run->client.ft_wlr[0];
		struct test_ft_ext *fe = &run->client.ft_ext[0];
		CHECK(strcmp(fw->app_id, "ft-app") == 0);
		CHECK(strcmp(fw->title, "ft-title-1") == 0);
		CHECK(fw->output_entered);
		CHECK(fw->activated);
		CHECK(!fw->fullscreen);
		CHECK(strcmp(fe->app_id, "ft-app") == 0);
		CHECK(strcmp(fe->title, "ft-title-1") == 0);

		/* Live title and app_id updates propagate to both protocols. */
		ih_client_toplevel_set_title(ft1.toplevel, "ft-title-2");
		ih_client_toplevel_set_app_id(ft1.toplevel, "ft-app-2");
		ih_client_surface_commit(ft1.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(strcmp(fw->title, "ft-title-2") == 0);
		CHECK(strcmp(fw->app_id, "ft-app-2") == 0);
		CHECK(strcmp(fe->title, "ft-title-2") == 0);
		CHECK(strcmp(fe->app_id, "ft-app-2") == 0);

		/* Fullscreen request via zwlr foreign toplevel. */
		struct tp_client *c_ft = tp_focused(&run->server);
		CHECK(c_ft != NULL && !c_ft->fullscreen);
		ih_client_ft_wlr_set_fullscreen(fw->handle, NULL);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(c_ft && c_ft->fullscreen && fw->fullscreen);
		ih_client_ft_wlr_unset_fullscreen(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(c_ft && !c_ft->fullscreen && !fw->fullscreen);

		/* Switch to tag 2, then activate ft1 via foreign toplevel: must switch
		 * back to tag 1 and focus ft1. */
		iht_chord(&run->keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->mon_primary->view) == tp_tag_mask(2));
		ih_client_ft_wlr_activate(&run->client, fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->mon_primary->view) == tp_tag_mask(1));
		CHECK(tp_focused(&run->server) == c_ft);

		/* Close request via foreign toplevel. */
		ih_client_ft_wlr_close(fw->handle);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(ft1.closed);
	}
	destroy_window(&ft1);
	for (unsigned int i = 0; i < 20; i++)
		if (!iht_pump(&run->client, &run->server)) return false;
	if (run->client.ft_wlr_count == 1 && run->client.ft_ext_count == 1) {
		CHECK(run->client.ft_wlr[0].closed);
		CHECK(run->client.ft_ext[0].closed);
	}

	/* 2) ext-workspace: 9 tags per monitor, activate and deactivate. */
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	unsigned int live_ws = 0;
	char mon_ws1[96], mon_ws2[96];
	snprintf(mon_ws1, sizeof(mon_ws1), "%s:1", run->mon_primary->output->name);
	snprintf(mon_ws2, sizeof(mon_ws2), "%s:2", run->mon_primary->output->name);
	for (size_t i = 0; i < run->client.ws_count; i++) {
		if (run->client.ws_items[i].removed)
			continue;
		live_ws++;
		if (strcmp(run->client.ws_items[i].id, mon_ws1) == 0)
			ws1 = &run->client.ws_items[i];
		else if (strcmp(run->client.ws_items[i].id, mon_ws2) == 0)
			ws2 = &run->client.ws_items[i];
	}
	unsigned int mon_count = (unsigned int)tp_list_length(&run->server.monitors);
	CHECK(run->client.ws_group_count >= mon_count);
	CHECK(live_ws == mon_count * TP_TAG_COUNT);
	CHECK(ws1 != NULL && ws2 != NULL);
	if (ws1 && ws2) {
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

		ih_client_ws_activate(ws2->handle);
		ih_client_ws_commit(&run->client);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->mon_primary->view) == tp_tag_mask(2));
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) == 0);

		/* Combined view 1+2, then deactivate 2 -> returns to tag 1. */
		iht_chord(&run->keyboard, KEY_1, false, true);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);

		ih_client_ws_deactivate(ws2->handle);
		ih_client_ws_commit(&run->client);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
		CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

		/* Deactivating the last active tag is refused. */
		ih_client_ws_deactivate(ws1->handle);
		ih_client_ws_commit(&run->client);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->mon_primary->view) == tp_tag_mask(1));
		CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
	}

	/* 3) Session lock, per-role grant, binding gate, and fail-locked crash. */
	lf = fopen(run->lua_cfg, "wb");
	CHECK(lf != NULL);
	if (lf) {
		fputs("tp.bind('Meta+n', function() tp.spawn('unlocked-only') end)\n"
			  "tp.bind('Meta+k', function() tp.spawn('locked-ok') end, { locked = true })\n",
			  lf);
		fclose(lf);
	}
	CHECK(tp_lua_reload_file(&run->server.lua, run->lua_cfg, &run->server.settings, NULL, 0));

	/* Create an authorized locker client via socketpair + wl_client_create. */
	int lsv[2] = {-1, -1};
	CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
	CHECK(tp_server_adopt_native_peer(&run->server, lsv[0], TP_WIRE_ROLE_LOCKER));

	struct test_client lk1 = { .shm_fd = -1 };
	CHECK(ih_client_connect_fd(&lk1, lsv[1]));
	if (lk1.display) {
		for (unsigned int i = 0; i < 20; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(lk1.has_ext_session_lock && lk1.lock_mgr != NULL);
		CHECK(lk1.lock_mgr_name != 0 && lk1.output != NULL);
		CHECK(create_shm_buffer(&lk1) == 0);

		/* Direct same-UID non-locker client attempting to bind
		 * ext_session_lock_manager_v1 by numeric name gets EPROTO. */
		struct test_client rogue = { .shm_fd = -1 };
		CHECK(ih_client_connect(&rogue, run->server.socket));
		if (rogue.display) {
			for (unsigned int i = 0; i < 15; i++)
				if (!iht_pump(&rogue, &run->server)) break;
			CHECK(!rogue.has_ext_session_lock);
			void *bad_lock = ih_client_bind_lock_manager(&rogue, lk1.lock_mgr_name);
			(void)bad_lock;
			for (unsigned int i = 0; i < 10; i++)
				if (!iht_pump(&rogue, &run->server)) break;
			int rogue_err = ih_client_display_error(&rogue);
			CHECK(rogue_err == EPROTO || rogue_err == EINVAL);
			ih_client_display_disconnect(&rogue);
		}

		const char pending_lock[] =
			"tp.bind('F9', function() tp.spawn('held-across-lock') end,"
			" { release = true, locked = true })";
		CHECK(tp_lua_exec_string(run->server.lua, pending_lock, sizeof(pending_lock) - 1,
								 "pending-lock", 100000, 100, &run->server.settings,
								 &run->server.settings, NULL, 0));
		iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 390);
		CHECK(iht_key_consumed(&run->server, KEY_F9));

		/* Lock the session and map a lock surface. */
		struct test_lock_state ls1 = {0};
		void *lock1 = ih_client_session_lock(&lk1, &ls1);
		for (unsigned int i = 0; i < 20 && !ls1.locked; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(ls1.locked && !ls1.finished);
		CHECK(run->server.locked);
		CHECK(!run->server.layer_enabled[TP_LAYER_TILE]);

		struct wl_surface *ls_wl = ih_client_create_surface(&lk1);
		struct test_lock_surf_state lss = { .client = &lk1, .surface = ls_wl };
		void *lsurf = ih_client_session_lock_surface(lock1, ls_wl, lk1.output, &lss);
		for (unsigned int i = 0; i < 30 && !lss.configured; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(lss.configured && lss.width > 0 && lss.height > 0);
		CHECK(lk1.keyboard_focus == ls_wl);

		iht_hook_event_count = 0;
		lk1.key_events = 0;
		iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 391);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(iht_hook_event_count == 0 && lk1.key_events == 0);
		CHECK(!iht_key_consumed(&run->server, KEY_F9));

		/* While locked: normal Meta+n is gated and passes to locker;
		 * Meta+k ({ locked = true }) runs; emergency quit is gated;
		 * VT switch still works. */
		iht_hook_event_count = 0;
		lk1.key_events = 0;
		iht_chord(&run->keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(!iht_has_hook_event("unlocked-only"));
		CHECK(lk1.key_events > 0);

		iht_hook_event_count = 0;
		iht_chord(&run->keyboard, KEY_K, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(iht_has_hook_event("locked-ok"));

		run->server.quit_requested = false;
		iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 401);
		iht_send_key(&run->keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_PRESSED, 402);
		iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_PRESSED, 403);
		CHECK(!run->server.quit_requested);
		iht_send_key(&run->keyboard, KEY_BACKSPACE, WL_KEYBOARD_KEY_STATE_RELEASED, 404);
		iht_send_key(&run->keyboard, KEY_LEFTSHIFT, WL_KEYBOARD_KEY_STATE_RELEASED, 405);
		iht_last_vt = 0;
		run->server.change_vt = iht_mock_change_vt;
		iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_PRESSED, 406);
		CHECK(iht_last_vt == 2);
		iht_send_key(&run->keyboard, KEY_F2, WL_KEYBOARD_KEY_STATE_RELEASED, 407);
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 408);
		iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 409);

		iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
		CHECK(iht_key_consumed(&run->server, KEY_F9));
		/* Unlock restores layers and normal bindings. */
		ih_client_session_lock_unlock_and_destroy(lock1);
		ih_client_proxy_destroy(lsurf);
		ih_client_surface_destroy(ls_wl);
		for (unsigned int i = 0; i < 20; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(!run->server.locked);
		CHECK(run->server.layer_enabled[TP_LAYER_TILE]);

		iht_hook_event_count = 0;
		iht_send_key(&run->keyboard, KEY_F9, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
		CHECK(iht_hook_event_count == 0 && !iht_key_consumed(&run->server, KEY_F9));

		iht_hook_event_count = 0;
		iht_chord(&run->keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(iht_has_hook_event("unlocked-only"));

		/* Fail-locked on locker crash: lock again, then disconnect without
		 * unlock_and_destroy. Session must stay locked until a new locker
		 * takes over and unlocks. */
		struct test_lock_state ls2 = {0};
		ih_client_session_lock(&lk1, &ls2);
		for (unsigned int i = 0; i < 20 && !ls2.locked; i++)
			if (!iht_pump(&lk1, &run->server)) break;
		CHECK(ls2.locked && run->server.locked);

		if (lk1.shm_data && lk1.shm_data != MAP_FAILED)
			munmap(lk1.shm_data, 16);
		if (lk1.shm_fd >= 0) close(lk1.shm_fd);
		ih_client_display_disconnect(&lk1);
		for (unsigned int i = 0; i < 20; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(run->server.locked);
		CHECK(tp_native_lock_surface_count(&run->server) == 0);
		CHECK(!run->server.layer_enabled[TP_LAYER_TILE]);

		/* Normal binding is still gated while in crash-locked state. */
		iht_hook_event_count = 0;
		iht_chord(&run->keyboard, KEY_N, false, false);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(!iht_has_hook_event("unlocked-only"));

		/* Recovery locker connects, locks, and unlocks cleanly. */
		int lsv2[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv2) == 0);
		CHECK(tp_server_adopt_native_peer(&run->server, lsv2[0], TP_WIRE_ROLE_LOCKER));
		struct test_client lk2 = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&lk2, lsv2[1]));
	if (lk2.display) {
			for (unsigned int i = 0; i < 20; i++)
				if (!iht_pump(&lk2, &run->server)) break;
			CHECK(lk2.lock_mgr != NULL);
			struct test_lock_state ls3 = {0};
			void *lock3 = ih_client_session_lock(&lk2, &ls3);
			for (unsigned int i = 0; i < 20 && !ls3.locked; i++)
				if (!iht_pump(&lk2, &run->server)) break;
			CHECK(ls3.locked && run->server.locked);
			ih_client_session_lock_unlock_and_destroy(lock3);
			for (unsigned int i = 0; i < 20; i++)
				if (!iht_pump(&lk2, &run->server)) break;
			CHECK(!run->server.locked);
			CHECK(run->server.layer_enabled[TP_LAYER_TILE]);
			ih_client_display_disconnect(&lk2);
		}
	}

	/* 4) Idle notify & visibility-gated idle inhibit. */
	if (run->client.idle_notifier && run->client.idle_inhibit_mgr && run->client.seat) {
		struct test_idle_state idst = {0};
		void *notif = ih_client_idle_notification(&run->client, 40, false, &idst);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!iht_pump(&run->client, &run->server)) return false;
		}
		CHECK(idst.idled);

		/* Keyboard activity resumes idle. */
		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 450);
		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 451);
		for (unsigned int i = 0; i < 15 && !idst.resumed; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(idst.resumed);

		struct tp_monitor *idle_output = run->server.selmon;
		struct tp_monitor *idle_peer;
		tp_list_for_each(idle_peer, &run->server.monitors, link)
			CHECK(tp_desktop_select(idle_peer, idle_peer == idle_output ? 1 : 9, false));
		/* Visible window with idle inhibitor prevents idled. */
		struct test_window iw = {0};
		configure_window_app(&run->client, &iw, "idle-app", "IdleApp");
		for (unsigned int i = 0; i < 200 && !iw.configured; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		void *inh = ih_client_idle_inhibit(&run->client, iw.surface);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		iht_send_key(&run->keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 452);
		iht_send_key(&run->keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 453);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		idst.idled = false;
		CHECK(run->server.idle_inhibited);
		run->server.settings.idle_blank_after = 1;
		tp_idle_reconfigure(&run->server);
		CHECK(run->server.idle_blank_timer == 0);
		for (unsigned int i = 0; i < 10; i++) {
			usleep(10000);
			if (!iht_pump(&run->client, &run->server)) return false;
		}
		CHECK(!idst.idled && !run->server.idle_blanked);

		/* Switching to tag 2 hides iw, so idle inhibition lifts and idled fires. */
		iht_chord(&run->keyboard, KEY_2, false, false);
		for (unsigned int i = 0; i < 40 && !idst.idled; i++) {
			usleep(10000);
			if (!iht_pump(&run->client, &run->server)) return false;
		}
		CHECK(idst.idled && !run->server.idle_inhibited);
		run->server.settings.idle_blank_after = 0;
		tp_idle_reconfigure(&run->server);

		ih_client_proxy_destroy(inh);
		ih_client_proxy_destroy(notif);
		destroy_window(&iw);
		iht_chord(&run->keyboard, KEY_1, false, false);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	/* 5) Output power management (DPMS off/on). */
	if (run->client.output_power_mgr && run->client.output) {
		struct test_power_state pst = {0};
		void *op = ih_client_output_power(&run->client, run->client.output, &pst);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(pst.got_mode && pst.mode == IH_POWER_ON);

		ih_client_output_power_set_mode(op, IH_POWER_OFF);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(pst.mode == IH_POWER_OFF);
		struct tp_monitor *pm;
		bool any_disabled = false;
		tp_list_for_each(pm, &run->server.monitors, link) {
			if (!pm->output->enabled)
				any_disabled = true;
		}
		CHECK(any_disabled);

		ih_client_output_power_set_mode(op, IH_POWER_ON);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(pst.mode == IH_POWER_ON);
		bool all_enabled = true;
		tp_list_for_each(pm, &run->server.monitors, link) {
			if (!pm->output->enabled)
				all_enabled = false;
		}
		CHECK(all_enabled);

		ih_client_output_power_destroy(op);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	/* Native idle power uses seat input, DPMS, and a single sleep request.
	 * Give the headless compositor a fake active seat and an inert helper. */
	{
		char command[] = "/tmp/tam-pane-idle-XXXXXX";
		int fd = mkstemp(command);
		CHECK(fd >= 0);
		if (fd < 0)
			return false;
		const char helper[] = "#!/bin/sh\nprintf x >> \"$0.count\"\n";
		CHECK(write(fd, helper, sizeof(helper) - 1) == sizeof(helper) - 1);
		CHECK(fchmod(fd, 0700) == 0);
		close(fd);
		char count[sizeof(command) + sizeof(".count")];
		snprintf(count, sizeof(count), "%s.count", command);

		struct tp_hw_output *dark = tp_headless_add_output(run->headless, 320, 240);
		CHECK(dark && tp_output_power_set(&run->server, dark, false));
		run->server.settings.idle_blank_after = 1;
		run->server.settings.idle_suspend_after = 2;
		snprintf(run->server.settings.idle_suspend_command,
				 sizeof(run->server.settings.idle_suspend_command), "%s", command);
		struct tp_session fake = {.active = true};
		run->server.session = &fake;
		tp_idle_reconfigure(&run->server);
		for (int i = 0; i < 150 && !run->server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&run->server, 0) >= 0);
		}
		CHECK(run->server.idle_blanked && !run->m1->output->enabled);
		CHECK(!dark->enabled);
		struct tp_hw_output *added = tp_headless_add_output(run->headless, 320, 240);
		CHECK(added && !added->enabled);
		CHECK(tp_output_power_set(&run->server, run->m1->output, false));

		for (int i = 0; i < 150 && !run->server.idle_suspend_requested; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&run->server, 0) >= 0);
		}
		CHECK(run->server.idle_suspend_requested);
		CHECK(run->server.idle_suspend_timer == 0);
		struct stat st = {0};
		for (int i = 0; i < 100 && stat(count, &st) != 0; i++)
			usleep(10000);
		CHECK(st.st_size == 1);
		run->server.session = NULL;

		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 454);
		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 455);
		CHECK(added->enabled && !dark->enabled && !run->m1->output->enabled);
		CHECK(!run->server.idle_suspend_requested && !run->server.idle_blanked);
		CHECK(tp_output_power_set(&run->server, run->m1->output, true));
		for (int i = 0; i < 150 && !run->server.idle_blanked; i++) {
			usleep(10000);
			CHECK(tp_server_dispatch(&run->server, 0) >= 0);
		}
		CHECK(!run->m1->output->enabled);
		run->server.settings.idle_blank_after = 0;
		run->server.settings.idle_suspend_after = 0;
		run->server.settings.idle_suspend_command[0] = '\0';
		tp_idle_reconfigure(&run->server);
		CHECK(run->m1->output->enabled && !dark->enabled);
		tp_hw_output_destroy(added);
		tp_hw_output_destroy(dark);
		unlink(count);
		unlink(command);
	}

	return true;
}
