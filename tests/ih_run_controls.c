/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_controls(struct input_run *run) {
	/* ---- 0.2.16: lock_state/events, DPMS-while-locked, gamma, freeze, pixel ---- */
	{
		char rep[512];
		/* 1. Native gamma query, dispatch, and gamma.change event */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"gamma\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

		int sub_fd = iht_ipc_test_connect(run->ipc_sock_path);
		CHECK(sub_fd >= 0);
		if (sub_fd >= 0) {
			const char *sub_cmd =
				"subscribe session.lock session.unlock gamma.change\n";
			CHECK(write(sub_fd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			for (unsigned int i = 0; i < 10; i++)
				tp_server_dispatch(&run->server, 5);
			char sbuf[1024] = {0};
			ssize_t sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
			CHECK(sn > 0 && strncmp(sbuf, "OK\n", 3) == 0);

			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"dispatch gamma 4000\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=4000\tenabled=1\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&run->server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=4000\tenabled=1\n") != NULL);

			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"dispatch gamma reset\n", rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"gamma\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "gamma\ttemperature=6500\tenabled=0\n") != NULL);

			memset(sbuf, 0, sizeof(sbuf));
			for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
				tp_server_dispatch(&run->server, 5);
				sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
				if (sn < 0)
					sbuf[0] = '\0';
			}
			CHECK(strstr(sbuf, "event\tgamma.change\ttemperature=6500\tenabled=0\n") != NULL);

			/* 2. Pixel sampling & native screen freeze */
			static const float color_a[4] = {
				51.0f / 255.0f, 102.0f / 255.0f, 153.0f / 255.0f, 1.0f
			};
			static const float color_b[4] = {
				170.0f / 255.0f, 34.0f / 255.0f, 17.0f / 255.0f, 1.0f
			};
			struct tp_scene_node *swatch_root = tp_scene_tree_anchor(&run->server,
				TP_LAYER_TILE, TP_SCENE_ANCHOR_AFTER);
			struct tp_scene_node *swatch = swatch_root
				? tp_scene_rect_create(swatch_root, 100, 100, color_a)
				: NULL;
			CHECK(swatch != NULL);
			if (swatch) {
				tp_scene_node_set_position(swatch, 0, 0, NULL, NULL);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=51\tg=102\tb=153\thex=#336699\n") != NULL);

				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=0\n") != NULL);

				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"freeze\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "freeze\tactive=1\n") != NULL);

				/* Mutate underlying scene while frozen: pixel still reads frozen frame! */
				tp_scene_rect_set_color(swatch, color_b);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "hex=#336699\n") != NULL);

				/* Unfreeze: live scene color #aa2211 is visible again. */
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"dispatch freeze off\n", rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "pixel\tx=20\ty=20\tr=170\tg=34\tb=17\thex=#aa2211\n") != NULL);

				/* Re-freeze to verify locking auto-unfreezes. */
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(run->server.frozen);
			}

			/* 3. lock_state query, session.lock/unlock events, DPMS-while-locked */
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"lock_state\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);

			int lsv[2];
			CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
			CHECK(tp_server_adopt_native_peer(&run->server, lsv[0], TP_WIRE_ROLE_LOCKER));
			struct test_client lc = {.shm_fd = -1};
			CHECK(ih_client_connect_fd(&lc, lsv[1]));
	if (lc.display) {
				for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm); i++) {
					iht_pump(&lc, &run->server);
					iht_pump(&run->client, &run->server);
				}
				CHECK(lc.lock_mgr != NULL);
				struct test_lock_state lst = {0};
				void *lock = ih_client_session_lock(&lc, &lst);
				struct wl_surface *lsurf_wl =
					ih_client_create_surface(&lc);
				struct test_lock_surf_state lss = {
					.client = &lc, .surface = lsurf_wl
				};
				void *lsurf = ih_client_session_lock_surface(lock, lsurf_wl, lc.output, &lss);
				for (unsigned int i = 0;
					 i < 30 && (!lst.locked || !lss.configured ||
								tp_session_lock_mapped_surface_count(&run->server) == 0);
					 i++) {
					iht_pump(&lc, &run->server);
					iht_pump(&run->client, &run->server);
				}
				CHECK(run->server.locked);
				CHECK(!run->server.frozen); /* auto-unfrozen on lock */

				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=1\tactive=1\tlocker_running=1\tsurfaces=1\toutputs=") != NULL);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&run->server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.lock\tlocked=1\n") != NULL);

				/* DPMS is allowed while locked; close/freeze/pixel are refused. */
				struct tp_monitor *m0 =
					tp_container_of(run->server.monitors.next, m0, link);
				char dpms_cmd[128];
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms off %s\n",
						 m0->output->name);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(!m0->output->enabled);
				snprintf(dpms_cmd, sizeof(dpms_cmd), "dispatch dpms on %s\n",
						 m0->output->name);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										dpms_cmd, rep, sizeof(rep)));
				CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
				CHECK(m0->output->enabled);

				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"dispatch close\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"dispatch freeze on\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"pixel 20 20\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "ERR session is locked") != NULL);

				ih_client_session_lock_unlock_and_destroy(lock);
				ih_client_proxy_destroy(lsurf);
				ih_client_surface_destroy(lsurf_wl);
				for (unsigned int i = 0; i < 20 && run->server.locked; i++) {
					iht_pump(&lc, &run->server);
					iht_pump(&run->client, &run->server);
				}
				CHECK(!run->server.locked);

				memset(sbuf, 0, sizeof(sbuf));
				for (unsigned int i = 0; i < 10 && !sbuf[0]; i++) {
					tp_server_dispatch(&run->server, 5);
					sn = read(sub_fd, sbuf, sizeof(sbuf) - 1);
					if (sn < 0)
						sbuf[0] = '\0';
				}
				CHECK(strstr(sbuf, "event\tsession.unlock\tlocked=0\n") != NULL);

				ih_client_display_disconnect(&lc);
				for (unsigned int i = 0; i < 10; i++)
					tp_server_dispatch(&run->server, 5);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"lock_state\n", rep, sizeof(rep)));
				CHECK(strstr(rep, "lock\tlocked=0\tactive=0\tlocker_running=0\tsurfaces=0\toutputs=") != NULL);
			}
			if (swatch_root)
				tp_scene_node_destroy(swatch_root);
			close(sub_fd);
		}
	}

	/* ---- 0.2.17: monitor enable/disable, devices IPC, window targeting/pin,
	 *      and themeable focused/unfocused borders ---- */
	{
		char rep[4096];

		/* 1. devices IPC lists input devices arriving via backend->events.new_input */
		{
			struct tp_hw_pointer tp_dev = {0};
			tp_hw_pointer_init(&tp_dev, &iht_pointer_impl, "SynPS/2 Synaptics TouchPad");
			tp_signal_emit_mutable(&tp_backend_registry_primary_wlr(&run->server.backends)->events.new_input,
								   &tp_dev.base);

			struct tp_hw_input_device touch_dev = {
				.type = TP_HW_INPUT_DEVICE_TOUCH,
				.name = "ELAN Touchscreen",
			};
			tp_signal_init(&touch_dev.events.destroy);
			tp_signal_emit_mutable(&tp_backend_registry_primary_wlr(&run->server.backends)->events.new_input,
								   &touch_dev);

			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "device\ttype=pointer\tname=SynPS/2 Synaptics TouchPad\n") != NULL);
			CHECK(strstr(rep, "device\ttype=touch\tname=ELAN Touchscreen\n") != NULL);

			tp_signal_emit_mutable(&touch_dev.events.destroy, &touch_dev);
			tp_hw_pointer_finish(&tp_dev);

			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"devices\n", rep, sizeof(rep)));
			CHECK(strstr(rep, "SynPS/2 Synaptics TouchPad") == NULL);
			CHECK(strstr(rep, "ELAN Touchscreen") == NULL);
		}

		/* 2. Monitor enable/disable with window displacement & reclamation */
		struct tp_hw_output *out_d =
			tp_headless_add_output(run->headless, 800, 600);
		CHECK(out_d != NULL);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
		struct tp_monitor *md = tp_monitor_by_name(&run->server, out_d->name);
		CHECK(md != NULL && !md->disabled);

		struct tp_monitor *m0 =
			tp_container_of(run->server.monitors.next, m0, link);
		tp_monitor_focus(&run->server, md);
		size_t n_before = tp_list_length(&run->server.clients);
		struct test_window wd = {0};
		wd.client = &run->client;
		configure_window(&run->client, &wd, "win-d");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&run->server.clients) == n_before; i++)
			iht_pump(&run->client, &run->server);
		struct tp_client *cd = tp_focused(&run->server);
		CHECK(cd != NULL && cd->mon == md);

		char cmd[128];
		snprintf(cmd, sizeof(cmd), "dispatch monitor disable %s\n",
				 out_d->name);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(md->disabled && !out_d->enabled);
		CHECK(run->server.selmon == m0);
		CHECK(cd && cd->mon == m0 && cd->home_output &&
			  strcmp(cd->home_output, out_d->name) == 0);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tenabled=0\n") != NULL);
		CHECK(strstr(rep, "\tenabled=1\n") != NULL);

		snprintf(cmd, sizeof(cmd), "dispatch monitor enable %s\n", out_d->name);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(!md->disabled && out_d->enabled);
		CHECK(cd && cd->mon == md && cd->home_output == NULL);

		/* Clean up extra output and its window */
		destroy_window(&wd);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
		tp_hw_output_destroy(out_d);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);

		/* 3. Pin, float, resize_exact, move_exact, center, raise, close by ID */
		tp_monitor_focus(&run->server, m0);
		n_before = tp_list_length(&run->server.clients);
		struct test_window wa = {0};
		wa.client = &run->client;
		configure_window(&run->client, &wa, "win-a");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&run->server.clients) == n_before; i++)
			iht_pump(&run->client, &run->server);
		struct tp_client *ca = tp_focused(&run->server);
		CHECK(ca != NULL);
		uint64_t id_a = ca ? ca->id : 0;

		n_before = tp_list_length(&run->server.clients);
		struct test_window wb = {0};
		wb.client = &run->client;
		configure_window(&run->client, &wb, "win-b");
		for (unsigned int i = 0; i < 40 && (size_t)tp_list_length(&run->server.clients) == n_before; i++)
			iht_pump(&run->client, &run->server);
		struct tp_client *cb = tp_focused(&run->server);
		CHECK(cb != NULL && cb != ca);

		/* Pin non-focused window ca by ID */
		snprintf(cmd, sizeof(cmd), "dispatch pin on 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->floating && ca->pinned);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tpinned=1\t") != NULL);

		/* Switch this output to tag 2. Pinned ca stays visible here. */
		struct tp_monitor *pin_output = run->server.selmon;
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 2\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&run->server);
		CHECK(tp_client_visible(ca));
		CHECK(!tp_client_visible_on(cb, pin_output));

		/* resize_exact, move_exact, center, raise by ID */
		snprintf(cmd, sizeof(cmd), "dispatch resize_exact 420 310 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.w == 420 && ca->float_geom.h == 310);

		snprintf(cmd, sizeof(cmd), "dispatch move_exact 15 25 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + 15 &&
			  ca->float_geom.y == m0->usable.y + 25);

		snprintf(cmd, sizeof(cmd), "dispatch center 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		CHECK(ca->float_geom.x == m0->usable.x + (m0->usable.w - 420) / 2 &&
			  ca->float_geom.y == m0->usable.y + (m0->usable.h - 310) / 2);

		snprintf(cmd, sizeof(cmd), "dispatch raise 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		/* Unpin ca: now hidden on tag 2 */
		snprintf(cmd, sizeof(cmd), "dispatch pin off 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
		tp_arrange_flush(&run->server);
		CHECK(!ca->pinned && !tp_client_visible_on(ca, pin_output));

		/* Back to tag 1 for border & close tests */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 1\n", rep, sizeof(rep)));
		tp_arrange_flush(&run->server);

		/* 4. Themeable focused & unfocused borders with live reload */
		{
			FILE *f = fopen(run->lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#ff0000', "
				  "border_color_unfocused = '#0000ff80' })\n",
				  f);
			fclose(f);
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&run->server);
			struct tp_client *foc = tp_focused(&run->server);
			struct tp_client *unfoc = (foc == ca) ? cb : ca;
			CHECK(foc && unfoc);
			CHECK(tp_client_border_is_enabled(foc, 0));
			{
				float foc_col[4], unfoc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				tp_client_border_color(unfoc, 0, unfoc_col);
				CHECK(foc_col[0] > 0.99f && foc_col[1] == 0.0f &&
					  foc_col[3] == 1.0f);
				CHECK(tp_client_border_is_enabled(unfoc, 0));
				CHECK(unfoc_col[2] > 0.49f && unfoc_col[2] < 0.51f &&
					  unfoc_col[3] > 0.49f && unfoc_col[3] < 0.51f);
			}

			/* Reload with unfocused border disabled ('none') */
			f = fopen(run->lua_cfg, "w");
			CHECK(f != NULL);
			fputs("tp.config({ border_width = 3, "
				  "border_color_focused = '#00ff00', "
				  "border_color_unfocused = 'none' })\n",
				  f);
			fclose(f);
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "reload\n",
									rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);
			tp_arrange_flush(&run->server);
			{
				float foc_col[4];
				tp_client_border_color(foc, 0, foc_col);
				CHECK(tp_client_border_is_enabled(foc, 0) &&
					  foc_col[1] > 0.99f);
			}
			CHECK(!tp_client_border_is_enabled(unfoc, 0));
		}

		/* Unknown window ID returns ERR */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch close 0xdeadbeef\n", rep,
								sizeof(rep)));
		CHECK(strstr(rep, "ERR unknown window") != NULL);

		/* Close non-focused window by ID */
		snprintf(cmd, sizeof(cmd), "dispatch close 0x%llx\n",
				 (unsigned long long)id_a);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, cmd, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "OK\nEND\n", 7) == 0);

		destroy_window(&wa);
		destroy_window(&wb);
		for (unsigned int i = 0; i < 10; i++)
			iht_pump(&run->client, &run->server);
	}

	return true;
}
