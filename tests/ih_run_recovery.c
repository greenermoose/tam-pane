/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_recovery(struct input_run *run) {
	/* ---- 0.3.0: R1-17 keyboard grouping and UTF-8-safe event truncation ---- */
	{
		char rep[4096];
		FILE *f = fopen(run->lua_cfg, "w");
		CHECK(f != NULL);
		fputs("tp.bind('Meta+1', tp.dsp.tag('view', 1))\n"
			  "tp.bind('Meta+2', tp.dsp.tag('view', 2))\n"
			  "tp.on('window.open', function(ev)\n"
			  "  if ev.title and #ev.title == 253 and "
			  "ev.title:sub(-3) == '\xe3\x81\x82' then\n"
			  "    tp.dsp.tag('view', 3)()\n"
			  "  end\n"
			  "end)\n",
			  f);
		fclose(f);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Add a second keyboard and verify modifiers combine across devices. */
		struct tp_hw_keyboard keyboard2;
		tp_hw_keyboard_init(&keyboard2, &iht_keyboard_impl, "test keyboard 2");
		tp_keyboard_add(&run->server, &keyboard2.base);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "keyboards\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "name=test keyboard\t") != NULL);
		CHECK(strstr(rep, "name=test keyboard 2\t") != NULL);

		/* Ensure we start on tag 1 before testing Meta+2 across keyboards. */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(1));

		/* Hold Meta on keyboard 1, press '2' on keyboard 2 -> switches to tag 2. */
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 600);
		iht_send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 601);
		iht_send_key(&keyboard2, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 602);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 603);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(2));

		/* Remove keyboard 2 and verify keyboard 1 still works cleanly. */
		tp_hw_keyboard_finish(&keyboard2);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 604);
		iht_send_key(&run->keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_PRESSED, 605);
		iht_send_key(&run->keyboard, KEY_1, WL_KEYBOARD_KEY_STATE_RELEASED, 606);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 607);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(1));

		/* UTF-8-safe event string truncation: 'a' + 86 * 3-byte 'あ' = 259 bytes.
		 * Truncating to 255 bytes must back up to 253 (complete UTF-8). */
		char long_utf8[300];
		size_t pos = 0;
		long_utf8[pos++] = 'a';
		for (int i = 0; i < 86; i++) {
			long_utf8[pos++] = (char)0xe3;
			long_utf8[pos++] = (char)0x81;
			long_utf8[pos++] = (char)0x82;
		}
		long_utf8[pos] = '\0';
		struct test_window wu = {0};
		wu.client = &run->client;
		configure_window(&run->client, &wu, long_utf8);
		for (unsigned int i = 0; i < 60 &&
			 tp_tagview_current(&run->m1->view) != tp_tag_mask(3); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(3));
		destroy_window(&wu);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
	}

	/* ---- Keyboard shortcuts inhibit (zwp_keyboard_shortcuts_inhibit_manager_v1) ---- */
	{
		char rep[4096];
		CHECK(tp_security_classify_global(
				  "zwp_keyboard_shortcuts_inhibit_manager_v1") ==
			  TP_GLOBAL_PRIVILEGED);
		CHECK(run->client.has_shortcuts_inhibit);
		CHECK(run->client.shortcuts_inhibit_mgr != NULL);

		/* Start on tag 1 with Meta+1 / Meta+2 bound from the previous block. */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(1));

		struct test_window wa = {0}, wb = {0};
		wa.client = &run->client;
		wb.client = &run->client;
		configure_window(&run->client, &wa, "si-a");
		for (unsigned int i = 0; i < 40 && run->client.keyboard_focus != wa.surface;
			 i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(run->client.keyboard_focus == wa.surface);

		/* Creating an inhibitor on the focused toplevel activates immediately. */
		struct test_shortcut_inhibit_state si_a = {0};
		void *inh_a = ih_client_shortcuts_inhibit(&run->client, wa.surface);
		 ih_client_shortcuts_inhibit_listen(inh_a, &si_a);
		for (unsigned int i = 0; i < 30 && !si_a.active; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 1);
		CHECK(tp_native_shortcuts_inhibited(&run->server));

		/* Bound shortcut Meta+2 must NOT switch tags; KEY_2 reaches client. */
		run->client.key_events = 0;
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 700);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 701);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 702);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 703);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(1));
		bool saw_key2 = false;
		for (unsigned int i = 0; i < run->client.key_events && i < 8; i++) {
			if (run->client.keys[i] == KEY_2 &&
				run->client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_key2 = true;
		}
		CHECK(saw_key2);

		/* Hard-wired VT switch (Ctrl+Alt+F1) is never inhibited. */
		iht_last_vt = 0;
		run->server.change_vt = iht_mock_change_vt;
		iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_PRESSED, 704);
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_PRESSED, 705);
		iht_send_key(&run->keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_PRESSED, 706);
		iht_send_key(&run->keyboard, KEY_F1, WL_KEYBOARD_KEY_STATE_RELEASED, 707);
		iht_send_key(&run->keyboard, KEY_LEFTALT, WL_KEYBOARD_KEY_STATE_RELEASED, 708);
		iht_send_key(&run->keyboard, KEY_LEFTCTRL, WL_KEYBOARD_KEY_STATE_RELEASED, 709);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(iht_last_vt == 1);

		/* Focusing a second window deactivates wa's inhibitor and restores binds. */
		configure_window(&run->client, &wb, "si-b");
		for (unsigned int i = 0; i < 40 && run->client.keyboard_focus != wb.surface;
			 i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		for (unsigned int i = 0; i < 20 && si_a.active; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(!si_a.active);
		CHECK(si_a.inactive_count == 1);
		CHECK(!tp_native_shortcuts_inhibited(&run->server));

		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 710);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 711);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 712);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 713);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(2));

		/* Switch back to tag 1, close wb so focus returns to wa -> re-activates. */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		destroy_window(&wb);
		for (unsigned int i = 0; i < 40 && !si_a.active; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(si_a.active);
		CHECK(si_a.active_count == 2);

		/* Session lock deactivates inhibitor; unlock re-activates it.
		 * Use a real locker client: production only recomputes the
		 * inhibitor on actual lock/unlock transitions. */
		{
			int lsv3[2] = {-1, -1};
			CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv3) == 0);
			CHECK(tp_server_adopt_native_peer(&run->server, lsv3[0], TP_WIRE_ROLE_LOCKER));
			struct test_client lc3 = { .shm_fd = -1 };
			CHECK(ih_client_connect_fd(&lc3, lsv3[1]));
			if (lc3.display) {
				for (unsigned int i = 0; i < 20 && (!lc3.lock_mgr || !lc3.compositor || !lc3.output || !lc3.shm); i++) {
					if (!iht_pump(&lc3, &run->server)) break;
					if (!iht_pump(&run->client, &run->server)) return false;
				}
				struct test_lock_state lst3 = {0};
				void *lock3 = ih_client_session_lock(&lc3, &lst3);
				for (unsigned int i = 0; i < 30 && (!lst3.locked || si_a.active); i++) {
					if (!iht_pump(&lc3, &run->server)) break;
					if (!iht_pump(&run->client, &run->server)) return false;
				}
				CHECK(lst3.locked && run->server.locked);
				CHECK(!si_a.active);
				CHECK(!tp_native_shortcuts_inhibited(&run->server));
				ih_client_session_lock_unlock_and_destroy(lock3);
				for (unsigned int i = 0; i < 30 && (run->server.locked || !si_a.active); i++) {
					if (!iht_pump(&lc3, &run->server)) break;
					if (!iht_pump(&run->client, &run->server)) return false;
				}
				CHECK(!run->server.locked);
				CHECK(si_a.active);
				ih_client_display_disconnect(&lc3);
			}
		}

		/* Destroying the inhibitor immediately restores compositor shortcuts. */
		ih_client_shortcuts_inhibit_destroy(inh_a);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(!tp_native_shortcuts_inhibited(&run->server));
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 720);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 721);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 722);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 723);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(2));

		/* OVERLAY + ON_DEMAND layer surface (Explorer.qml pattern). */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		struct test_layer explorer_layer;
		create_layer(&run->client, &explorer_layer,
					 ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
					 IH_LAYER_ANCHOR_TOP |
						 IH_LAYER_ANCHOR_LEFT,
					 400, 300, 0,
					 IH_LAYER_KB_ON_DEMAND);
		for (unsigned int i = 0; i < 40 && !explorer_layer.configured; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(explorer_layer.configured);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		/* Click the overlay surface to focus it, then inhibit shortcuts. */
		tp_cursor_warp(run->server.cursor, &run->pointer.base,
						run->server.selmon->area.x + 1.0,
						run->server.selmon->area.y + 1.0);
		iht_emit_motion(&run->server, &run->pointer, 0, 0, 725);
		iht_emit_button(&run->server, &run->pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_PRESSED, 726);
		iht_emit_button(&run->server, &run->pointer, BTN_LEFT,
					WL_POINTER_BUTTON_STATE_RELEASED, 727);
		for (unsigned int i = 0;
			 i < 30 && run->client.keyboard_focus != explorer_layer.surface; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(run->client.keyboard_focus == explorer_layer.surface);

		struct test_shortcut_inhibit_state si_l = {0};
		void *inh_l = ih_client_shortcuts_inhibit(&run->client, explorer_layer.surface);
		 ih_client_shortcuts_inhibit_listen(inh_l, &si_l);
		for (unsigned int i = 0; i < 30 && !si_l.active; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(si_l.active);
		CHECK(tp_native_shortcuts_inhibited(&run->server));

		/* Meta+2 goes to the Explorer layer surface, not the compositor. */
		run->client.key_events = 0;
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 730);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_PRESSED, 731);
		iht_send_key(&run->keyboard, KEY_2, WL_KEYBOARD_KEY_STATE_RELEASED, 732);
		iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 733);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_tagview_current(&run->m1->view) == tp_tag_mask(1));
		bool saw_layer_key2 = false;
		for (unsigned int i = 0; i < run->client.key_events && i < 8; i++) {
			if (run->client.keys[i] == KEY_2 &&
				run->client.key_states[i] == WL_KEYBOARD_KEY_STATE_PRESSED)
				saw_layer_key2 = true;
		}
		CHECK(saw_layer_key2);

		ih_client_proxy_destroy(inh_l);
		destroy_layer(&explorer_layer);
		destroy_window(&wa);
		for (unsigned int i = 0; i < 15; i++)
			iht_pump(&run->client, &run->server);
		CHECK(!tp_native_shortcuts_inhibited(&run->server));
	}

	/* B12: removing a monitor must not tell a window it entered the
	 * monitor that is going. cw is wider than m0 and hidden there (on a tag
	 * m0 does not show) since before out_r, on m0's right, existed, so
	 * wlroots never sent it wl_surface.enter for out_r. When out_r goes,
	 * focus moves to cw, and with a window.focus hook (the shell subscribes
	 * to focus events) the focus event arranges m0 at once, which shows cw
	 * reaching into out_r's area. Before 0.4.11 out_r's scene output still
	 * existed then, so wlroots sent cw enter for out_r during out_r's
	 * destroy signal. Here wlroots' own cleanup sends the matching leave;
	 * on bosgame the listener that enter added outlived it and
	 * tp_hw_output_finish aborted. The check is that no enter happens. Last
	 * in the run because it replaces the Lua configuration. */
	{
		FILE *cf = fopen(run->lua_cfg, "wb");
		CHECK(cf != NULL);
		if (cf) {
			fputs("tp.on('window.focus', function(ev) end)\n", cf);
			fclose(cf);
		}
		CHECK(tp_lua_load_file(run->server.lua, run->lua_cfg, true, &run->server.settings,
							   &run->server.settings));
		CHECK(tp_lua_has_hooks(run->server.lua, TP_EVENT_WINDOW_FOCUS));

		/* m0 is the monitor that takes out_r's windows: the first
		 * enabled one. out_r is added right of every monitor, and cw is
		 * wide enough to reach past all of them from m0. */
		struct tp_monitor *m0 = NULL, *it;
		int32_t right = 0;
		tp_list_for_each(it, &run->server.monitors, link) {
			if (!m0 && !it->disabled && it->output && it->output->enabled)
				m0 = it;
			if (it->area.x + it->area.w > right)
				right = it->area.x + it->area.w;
		}
		CHECK(m0 != NULL);
		if (!m0) return false;
		tp_monitor_focus(&run->server, m0);
		struct wl_buffer *wide =
			create_sized_buffer(&run->client, right - m0->area.x + 400, 200);
		CHECK(wide != NULL);
		struct test_window ww = {0}, wr = {0};
		int n_before = tp_list_length(&run->server.clients);
		configure_window(&run->client, &ww, "win-wide");
		ww.buffer = wide;
		for (unsigned int i = 0; i < 40 && tp_list_length(&run->server.clients) == n_before; i++)
			iht_pump(&run->client, &run->server);
		struct tp_client *cw = tp_focused(&run->server);
		CHECK(cw != NULL && cw->mon == m0);

		tp_tags_t hidden = tp_tag_mask(7);
		CHECK((tp_tagview_current(&m0->view) & hidden) == 0);
		if (cw)
			cw->tags = hidden;
		tp_arrange(m0);
		tp_arrange_flush(&run->server);
		for (unsigned int i = 0; i < 20; i++)
			iht_pump(&run->client, &run->server);
		CHECK(cw && !tp_client_scene_is_enabled(cw));

		struct tp_hw_output *out_r = tp_headless_add_output(run->headless, 800, 600);
		CHECK(out_r != NULL);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
		struct tp_monitor *mr = out_r ? out_r->data : NULL;
		CHECK(mr != NULL && mr->area.x >= right);
		tp_list_for_each(it, &run->server.monitors, link) {
			if (it != m0 && it != mr)
				CHECK(tp_desktop_select(it, 9, false));
		}
		CHECK(tp_desktop_select(mr, 8, false));
		tp_monitor_focus(&run->server, mr);
		n_before = tp_list_length(&run->server.clients);
		configure_window(&run->client, &wr, "win-r");
		for (unsigned int i = 0; i < 40 && tp_list_length(&run->server.clients) == n_before; i++)
			iht_pump(&run->client, &run->server);
		struct tp_client *cr = tp_focused(&run->server);
		CHECK(cr != NULL && cr != cw && cr->mon == mr);

		if (cw && cr && mr && cr->mon == mr) {
			bool cw_on_r = tp_native_surface_on_output(&run->server,
				tp_client_wire_surface(cw), out_r);
			CHECK(!cw_on_r && run->server.selmon == mr);

			/* m0 shows cw's tag from now on and remembers cw as its focus
			 * there. No pump: cw stays hidden until m0 arranges. */
			tp_tagview_show(&m0->view, hidden);
			m0->focus[tp_tags_slot(hidden)] = cw;

			/* Before 0.4.11 cw entered the output being removed via wlr_scene.
			 * With tam nodes, !cw_on_r above covers the membership check. */
			tp_hw_output_destroy(out_r);
			for (unsigned int i = 0; i < 10; i++)
				iht_pump(&run->client, &run->server);
			CHECK(cr->mon == m0 && run->server.selmon == m0);
			CHECK(tp_focused(&run->server) == cw && tp_client_scene_is_enabled(cw));
		} else if (out_r) {
			tp_hw_output_destroy(out_r);
		}
		destroy_window(&ww);
		destroy_window(&wr);
		for (unsigned int i = 0; i < 20; i++)
			iht_pump(&run->client, &run->server);
		if (wide)
			ih_client_buffer_destroy(wide);
	}

	/* Chrome-first show must not starve a frame-paced client (0.7.40). */
	{
		struct paced_window pw = {.client = &run->client, .hold = true};
		ih_client_create_paced_window(&run->client, &pw);

		struct tp_client *pc = NULL;
		bool superseded = false;
		for (unsigned int i = 0; i < 2000 && !(pc && pc->content_shown); i++) {
			if (!iht_pump(&run->client, &run->server))
				return false;
			if (!pc) {
				struct tp_client *it;
				tp_list_for_each(it, &run->server.clients, link) {
					const char *id = tp_client_app_id(it);
					if (id && strcmp(id, "frame-paced") == 0)
						pc = it;
				}
			}
			/* A later configure while the size one is unacked: the client
			 * acks only the newest serial. */
			if (pc && pc->await_configure && !superseded &&
				pw.configures >= 1) {
				pc->await_configure = UINT32_MAX;
				const struct tp_wire_window_state *ws =
					tp_wire_window_current(pc->wire_window);
				tp_wire_window_configure(pc->wire_window,
					&(struct tp_wire_toplevel_configure){
						.width = ws->configured_width,
						.height = ws->configured_height,
						.bounds_width = ws->configured_width,
						.bounds_height = ws->configured_height,
						.states = ws->states,
						.floating = pc->floating,
					});
				superseded = true;
			}
			if (superseded && pw.hold && pw.configures >= 2)
				pw.hold = false;
		}
		CHECK(pc != NULL);
		CHECK(superseded);
		CHECK(pc && pc->content_shown);
		CHECK(pc && pc->await_configure == 0);
		CHECK(pw.frames >= 1);

		/* Losing the window role discards the content while the surface
		 * lives on, so the client gets its buffer back. */
		struct tp_wire_surface *roleless = pc ?
			tp_wire_window_surface(pc->wire_window) : NULL;
		CHECK(roleless != NULL);
		struct surface_tree *roleless_tree = roleless ?
			tp_wire_surface_data(roleless) : NULL;
		CHECK(roleless_tree && tp_scene_node_buffer(roleless_tree->buffer));
		ih_client_toplevel_destroy(pw.toplevel);
		ih_client_xdg_surface_destroy(pw.xdg_surface);
		for (unsigned int i = 0; i < 20; i++)
			iht_pump(&run->client, &run->server);
		CHECK(roleless_tree && !roleless_tree->window);
		CHECK(roleless_tree && !tp_scene_node_buffer(roleless_tree->buffer));
		/* The window's capture target went with the role. A later commit
		 * must not reach it (SANITIZE=1 reports the read). */
		CHECK(roleless_tree && !roleless_tree->capture);
		ih_client_surface_commit(pw.surface);
		for (unsigned int i = 0; i < 20; i++)
			iht_pump(&run->client, &run->server);
		ih_client_surface_destroy(pw.surface);
		for (unsigned int i = 0; i < 20; i++)
			iht_pump(&run->client, &run->server);
		for (size_t i = 0; i < pw.nbuffers; i++)
			ih_client_buffer_destroy(pw.buffers[i]);
	}

	return true;
}
