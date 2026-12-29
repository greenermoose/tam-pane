/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_ipc(struct input_run *run) {
	/* ---- 0.2.3: IPC socket, queries, dispatch, lock gate, reload, subscribe ---- */
	{
		const char *env_ipc = getenv("TAM_PANE_SOCKET");
		CHECK(env_ipc && *env_ipc);
		CHECK(tp_ipc_socket_path(run->ipc_sock_path, sizeof(run->ipc_sock_path),
								 getenv("XDG_RUNTIME_DIR"), run->server.socket));
		CHECK(env_ipc && strcmp(env_ipc, run->ipc_sock_path) == 0);

		struct stat st;
		CHECK(stat(run->ipc_sock_path, &st) == 0);
		CHECK(S_ISSOCK(st.st_mode));
		CHECK((st.st_mode & 0777) == 0600);

		char rep[8192];
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, test_version_reply) !=
			  NULL);
		CHECK(strstr(rep, "\nEND\n") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
			"version\nversion\n", rep, sizeof(rep)));
		char *end = strstr(rep, "\nEND\n");
		CHECK(end && strstr(end + 5, test_version_reply));
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "monitors\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "monitor\tname=HEADLESS-1\t") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "focused\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "window\tmonitor=") != NULL);
		CHECK(strstr(rep, "\tfocused=1\t") != NULL);

		struct tp_client *target = tp_focused(&run->server);
		CHECK(target != NULL);
		if (target) {
			char dispatch[100];
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+Shift+v\n",
					 (unsigned long long)target->id);
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strncmp(rep, "OK\n", 3) == 0);
			snprintf(dispatch, sizeof(dispatch),
					 "dispatch send_key_if_focused 0x%llx Ctrl+v\n",
					 (unsigned long long)(target->id + 1));
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									dispatch, rep, sizeof(rep)));
			CHECK(strstr(rep, "ERR focused window changed") != NULL);
		}

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "tags\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "tag\tmonitor=HEADLESS-1\t") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "cursor\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "cursor\tx=") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "binds\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "bind\tmods=") != NULL);

		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"lock /usr/bin/true\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "lock takes no arguments") != NULL);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "no locker configured") != NULL);

		snprintf(run->server.settings.locker, sizeof(run->server.settings.locker),
				 "true"); /* a plain name is looked up when it runs */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"lock\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);
		run->server.settings.locker[0] = '\0';
		for (unsigned int i = 0; i < 20 && tp_native_lock_surface_count(&run->server) > 0; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tp_native_lock_surface_count(&run->server) == 0);

		/* Unknown command & bad dispatch return ERR */
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "bogus\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 99\n", rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);

		/* Subscribe without Lua hooks: must receive tag.change via IPC */
		int sfd = iht_ipc_test_connect(run->ipc_sock_path);
		CHECK(sfd >= 0);
		if (sfd >= 0) {
			const char *sub_cmd = "subscribe tag.change window.focus\n";
			CHECK(write(sfd, sub_cmd, strlen(sub_cmd)) ==
				  (ssize_t)strlen(sub_cmd));
			char sbuf[4096] = {0};
			size_t slen = 0;
			for (unsigned int i = 0; i < 20 && !strstr(sbuf, "OK\n"); i++) {
				iht_pump(&run->client, &run->server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strncmp(sbuf, "OK\n", 3) == 0);
			CHECK(tp_ipc_has_subscribers(&run->server, TP_EVENT_TAG_CHANGE));

			/* Focus HEADLESS-1 explicitly, switch to a different tag, and
			 * verify subscriber receives tag.change for HEADLESS-1. */
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"dispatch monitor focus HEADLESS-1\n", rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			tp_tags_t cur_t = tp_tagview_current(&run->server.selmon->view);
			unsigned int next_tag = (cur_t == tp_tag_mask(2)) ? 3 : 2;
			char dcmd[64], want_ev[128];
			snprintf(dcmd, sizeof(dcmd), "dispatch tag view %u\n", next_tag);
			snprintf(want_ev, sizeof(want_ev),
					 "event\ttag.change\tmonitor=HEADLESS-1\ttags=%u\t",
					 tp_tag_mask(next_tag));
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, dcmd, rep,
									sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);

			for (unsigned int i = 0; i < 30 && !strstr(sbuf, want_ev); i++) {
				iht_pump(&run->client, &run->server);
				ssize_t n = read(sfd, sbuf + slen, sizeof(sbuf) - 1 - slen);
				if (n > 0) {
					slen += (size_t)n;
					sbuf[slen] = '\0';
				}
			}
			CHECK(strstr(sbuf, want_ev) != NULL);

			/* Switch back to tag 1 */
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
									"dispatch tag view 1\n", rep, sizeof(rep)));
			CHECK(strcmp(rep, "OK\nEND\n") == 0);
			close(sfd);
			for (unsigned int i = 0; i < 10; i++)
				iht_pump(&run->client, &run->server);
			CHECK(!tp_ipc_has_subscribers(&run->server, TP_EVENT_TAG_CHANGE));
		}

		/* Lock gate: dispatch refused while locked; queries and reload allowed */
		run->server.locked = true;
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
								"dispatch tag view 3\n", rep, sizeof(rep)));
		CHECK(strstr(rep, "ERR session is locked") != NULL);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "OK\n", 3) == 0);

		/* Live reload over IPC (allowed while locked): valid then broken */
		FILE *f = fopen(run->lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = 14 }\n", f);
			fclose(f);
		}
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strcmp(rep, "OK\nEND\n") == 0);
		CHECK(run->server.settings.gap_inner == 14);

		f = fopen(run->lua_cfg, "w");
		CHECK(f != NULL);
		if (f) {
			fputs("tp.config{ gaps = \n", f);
			fclose(f);
		}
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "reload\n",
								rep, sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
		CHECK(run->server.settings.gap_inner == 14);
		run->server.locked = false;

		/* Oversized request line rejected cleanly */
		char big[TP_IPC_MAX_LINE + 32];
		memset(big, 'x', sizeof(big) - 2);
		big[sizeof(big) - 2] = '\n';
		big[sizeof(big) - 1] = '\0';
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, big, rep,
								sizeof(rep)));
		CHECK(strncmp(rep, "ERR ", 4) == 0);
	}

	/* ---- 0.2.4 (R1 finding 15): deferred per-monitor arrange on idle ---- */
	{
		struct tp_client *fc = NULL, *candidate;
		tp_list_for_each(candidate, &run->server.focus_stack, flink) {
			if (candidate->mon && !candidate->floating && !candidate->fullscreen &&
				!candidate->scratchpad && candidate->tags) {
				fc = candidate;
				break;
			}
		}
		struct tp_monitor *m = fc ? fc->mon : NULL;
		if (m) {
			tp_monitor_focus(&run->server, m);
			CHECK(tp_desktop_select(m, tp_tags_first(fc->tags), false));
			tp_focus(&run->server, fc);
		}
		CHECK(m != NULL && fc != NULL && !fc->floating && !fc->fullscreen);
		if (m && fc && !fc->floating && !fc->fullscreen) {
			/* 1) Back-to-back tp_arrange(m) calls coalesce into 1 idle pass,
			 *    leaving clean monitors untouched. */
			tp_server_dispatch(&run->server, 0);
			struct tp_hw_output *extra_out =
				tp_headless_add_output(run->headless, 640, 480);
			CHECK(extra_out != NULL);
			tp_server_dispatch(&run->server, 0);
			struct tp_monitor *m_clean = extra_out ? extra_out->data : NULL;
			CHECK(m_clean != NULL && m_clean != m);

			uint64_t cnt_m = m->arrange_count;
			uint64_t cnt_clean = m_clean ? m_clean->arrange_count : 0;
			int32_t saved_outer = run->server.settings.gap_outer;
			int32_t before_x = fc->geom.x;

			run->server.settings.gap_outer = saved_outer + 10;
			tp_arrange(m);
			tp_arrange(m);
			tp_arrange(m);
			/* Deferred: layout must not run eagerly before idle. */
			CHECK(m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m);
			CHECK(fc->geom.x == before_x);
			tp_server_dispatch(&run->server, 0);
			CHECK(!m->arrange_dirty);
			CHECK(m->arrange_count == cnt_m + 1);
			if (m_clean)
				CHECK(m_clean->arrange_count == cnt_clean);
			CHECK(fc->geom.x == before_x + 10);

			/* 2) Rapid tiled pointer resize motions coalesce into 1 pass. */
			struct tp_client *peer = NULL, *it;
			tp_list_for_each(it, &run->server.clients, link) {
				if (it != fc && it->mapped) {
					peer = it;
					break;
				}
			}
			if (peer) {
				if (peer->mon != m)
					tp_client_set_monitor(peer, m, false);
				if (peer->floating)
					tp_client_set_floating(peer, false);
				if (peer->fullscreen)
					tp_client_set_fullscreen(peer, false);
				tp_client_set_tags(peer, tp_tagview_current(&m->view));
				tp_server_dispatch(&run->server, 0);
				int32_t w_before = fc->geom.w;
				uint64_t cnt_drag = m->arrange_count;
				tp_cursor_warp(run->server.cursor, &run->pointer.base,
					fc->geom.x + 1.0, fc->geom.y + 1.0);
				iht_emit_motion(&run->server, &run->pointer, 0, 0, 900);
				iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_PRESSED, 901);
				iht_emit_button(&run->server, &run->pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_PRESSED, 902);
				CHECK(run->server.grab.mode == TP_GRAB_RESIZE && run->server.grab.tiled);
				for (int step = 1; step <= 5; step++)
					iht_emit_motion(&run->server, &run->pointer, 8.0, 0.0, 902 + step);
				CHECK(m->arrange_count == cnt_drag);
				tp_server_dispatch(&run->server, 0);
				CHECK(m->arrange_count == cnt_drag + 1);
				CHECK(fc->geom.w != w_before);
				iht_emit_button(&run->server, &run->pointer, BTN_RIGHT,
					WL_POINTER_BUTTON_STATE_RELEASED, 910);
				iht_send_key(&run->keyboard, KEY_LEFTMETA, WL_KEYBOARD_KEY_STATE_RELEASED, 911);
				CHECK(run->server.grab.mode == TP_GRAB_NONE);
			}

			/* 3) Cross-monitor move marks both dirty and runs 1 pass each. */
			if (m_clean) {
				uint64_t c_old = m->arrange_count;
				uint64_t c_new = m_clean->arrange_count;
				tp_client_set_monitor(fc, m_clean, false);
				CHECK(m->arrange_dirty && m_clean->arrange_dirty);
				CHECK(m->arrange_count == c_old && m_clean->arrange_count == c_new);
				tp_server_dispatch(&run->server, 0);
				CHECK(m->arrange_count == c_old + 1);
				CHECK(m_clean->arrange_count == c_new + 1);
				CHECK(fc->geom.x >= m_clean->usable.x);

				/* Move back to m, then mark m_clean dirty and destroy it
				 * before idle: idle must skip freed monitor cleanly. */
				tp_client_set_monitor(fc, m, false);
				tp_server_dispatch(&run->server, 0);
				tp_arrange(m_clean);
				CHECK(m_clean->arrange_dirty);
				tp_hw_output_destroy(extra_out);
				tp_server_dispatch(&run->server, 0);
			}

			/* 4) IPC windows query flushes pending dirty arrange. */
			run->server.settings.gap_outer = saved_outer;
			tp_arrange(m);
			CHECK(m->arrange_dirty);
			if (run->ipc_sock_path[0]) {
				char rep[4096];
				char want_x[64];
				snprintf(want_x, sizeof(want_x), "\tx=%d\t", before_x);
				CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
										"windows\n", rep, sizeof(rep)));
				CHECK(!m->arrange_dirty);
				CHECK(strstr(rep, want_x) != NULL);
			} else {
				tp_server_dispatch(&run->server, 0);
			}
			CHECK(fc->geom.x == before_x);

			/* ---- 0.2.5: master-stack, scroller, monocle & scratchpad ---- */
			if (peer) {
				struct tp_action a = {0};

				/* Switch to master-stack and check IPC monitors reports it. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MASTER;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MASTER);
				if (run->ipc_sock_path[0]) {
					char rep[4096];
					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tlayout=master\tdpms=1\tdescription=") != NULL);

					/* 0.2.7: keyboards query and dispatch dpms off/on. */
					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"keyboards\n", rep, sizeof(rep)));
					CHECK(strncmp(rep, "OK\n", 3) == 0);
					CHECK(strstr(rep, "keyboard\tname=") != NULL);
					CHECK(strstr(rep, "\tactive_keymap=") != NULL);

					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"dispatch dpms off HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=0\t") != NULL);

					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"dispatch dpms on HEADLESS-1\n",
											rep, sizeof(rep)));
					CHECK(strcmp(rep, "OK\nEND\n") == 0);
					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"monitors\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tdpms=1\t") != NULL);
				}
				/* Resize master wider and verify geometry updates. */
				int32_t mw_before = fc->geom.w;
				a.kind = TP_ACT_RESIZE;
				a.dir = TP_DIR_RIGHT;
				a.step = 60;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(fc->geom.w != mw_before);

				/* Switch to scroller: columns sit side by side; focusing
				 * another window scrolls / keeps it visible. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_SCROLLER;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_SCROLLER);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Switch to monocle: only the focused tiled window is enabled
				 * in the scene, filling usable minus outer gap; cycling focus
				 * flips which window is enabled. */
				a.kind = TP_ACT_LAYOUT_SET;
				a.dir = TP_LAYOUT_MONOCLE;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);
				tp_focus(&run->server, fc);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_client_scene_is_enabled(fc) && !tp_client_scene_is_enabled(peer));
				tp_focus(&run->server, peer);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_client_scene_is_enabled(peer) && !tp_client_scene_is_enabled(fc));

				/* Per-tag independence: tag 2 keeps its own layout (dwindle). */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_MONOCLE);

				/* Cycle back to dwindle. */
				a.kind = TP_ACT_LAYOUT_CYCLE;
				a.dir = 1;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_monitor_layout(m)->kind == TP_LAYOUT_DWINDLE);
				CHECK(tp_client_scene_is_enabled(fc) && tp_client_scene_is_enabled(peer));

				/* Scratchpad: move focused window (peer) to scratchpad ->
				 * hidden & floating; toggle shows it and focuses it; tag
				 * switch keeps it visible; toggle again hides it; release
				 * returns it to normal tag management. */
				tp_focus(&run->server, peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(peer->scratchpad && !peer->scratchpad_visible &&
					  peer->floating);
				CHECK(!tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&run->server) == fc);

				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(peer->scratchpad && peer->scratchpad_visible);
				CHECK(tp_client_scene_is_enabled(peer));
				CHECK(tp_focused(&run->server) == peer);
				if (run->ipc_sock_path[0]) {
					char rep[4096];
					CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
											"focused\n", rep, sizeof(rep)));
					CHECK(strstr(rep, "\tscratchpad=1\t") != NULL);
				}

				/* Switching tags keeps shown scratchpad visible. */
				a.kind = TP_ACT_TAG_VIEW;
				a.tag = 2;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_client_visible(peer) && tp_client_scene_is_enabled(peer));
				a.kind = TP_ACT_TAG_BACK;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);

				/* Toggle off hides it again. */
				a.kind = TP_ACT_SCRATCHPAD_TOGGLE;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(!peer->scratchpad_visible && !tp_client_scene_is_enabled(peer));

				/* Toggle back on and release via scratchpad move. */
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(tp_focused(&run->server) == peer);
				a.kind = TP_ACT_SCRATCHPAD_MOVE;
				tp_action_run(&run->server, &a);
				tp_server_dispatch(&run->server, 0);
				CHECK(!peer->scratchpad && !peer->scratchpad_visible);
			}
		}
	}

	/* 0.7.42: XWayland retired; shell global unknown, IPC display empty. */
	CHECK(tp_security_classify_global("xwayland_shell_v1") ==
		  TP_GLOBAL_UNKNOWN);
	if (run->ipc_sock_path[0]) {
		char rep[4096];
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "version\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\tdisplay=\n") != NULL);
		CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path, "windows\n",
								rep, sizeof(rep)));
		CHECK(strstr(rep, "\txwayland=0\t") != NULL);
	}

	/* ---- Renderer-loss recovery (R1 finding 11, 0.2.10) ---- */
	{
		struct tp_hw_renderer *r0 = run->server.renderer;
		struct tp_hw_allocator *a0 = run->server.allocator;
		CHECK(r0 != NULL && a0 != NULL);
		CHECK(run->server.renderer_recoveries == 0);

		tp_signal_emit_mutable(&run->server.renderer->events.lost, NULL);
		tp_server_dispatch(&run->server, 0);
		CHECK(run->server.renderer_recoveries == 1);
		CHECK(run->server.renderer != NULL && run->server.renderer != r0);
		CHECK(run->server.allocator != NULL && run->server.allocator != a0);
		CHECK(run->server.renderer_lost.notify != NULL);
		struct tp_monitor *rm;
		tp_list_for_each(rm, &run->server.monitors, link) {
			CHECK(rm->output->renderer == run->server.renderer);
			CHECK(rm->output->allocator == run->server.allocator);
		}

		/* Second back-to-back reset verifies listener re-arming. */
		struct tp_hw_renderer *r1 = run->server.renderer;
		struct tp_hw_allocator *a1 = run->server.allocator;
		tp_signal_emit_mutable(&run->server.renderer->events.lost, NULL);
		tp_server_dispatch(&run->server, 0);
		CHECK(run->server.renderer_recoveries == 2);
		CHECK(run->server.renderer != NULL && run->server.renderer != r1);
		CHECK(run->server.allocator != NULL && run->server.allocator != a1);
		tp_list_for_each(rm, &run->server.monitors, link) {
			CHECK(rm->output->renderer == run->server.renderer);
			CHECK(rm->output->allocator == run->server.allocator);
		}
	}

	/* Focus decorations are checked after the layout fixtures. */
	{
		run->server.settings.border_width = 3;
		struct test_window first = {0}, second = {0};
		configure_window_app(&run->client, &first, "border-first", "Border first");
		for (unsigned int i = 0; i < 30; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		struct tp_client *first_client = tp_focused(&run->server);
		configure_window_app(&run->client, &second, "border-second", "Border second");
		for (unsigned int i = 0; i < 30; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		struct tp_client *second_client = tp_focused(&run->server);
		CHECK(first_client && second_client && first_client != second_client);
		if (first_client && second_client && first_client != second_client) {
			struct tp_rect first_content = first_client->content_geom;
			struct tp_rect second_content = second_client->content_geom;
			CHECK(tp_client_border_is_enabled(second_client, 0));
			{
				float col[4];
				int bw = 0, bh = 0;
				tp_client_border_color(second_client, 0, col);
				if (second_client->tp_border[0])
					tp_scene_node_wh(second_client->tp_border[0], &bw, &bh);
				CHECK(bh == 3 && bw == second_client->geom.w);
				CHECK(col[0] == 0.0f && col[1] == 1.0f && col[2] == 0.0f &&
					  col[3] == 1.0f);
			}
			CHECK(second_content.w == second_client->geom.w - 6);
			double x = run->server.cursor->x, y = run->server.cursor->y;
			char rep[256];
			CHECK(iht_ipc_test_exchange(&run->client, &run->server, run->ipc_sock_path,
					"dispatch focus_app border-first\n", rep, sizeof(rep)));
			CHECK(tp_focused(&run->server) == first_client);
			CHECK(run->server.cursor->x == x && run->server.cursor->y == y);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			CHECK(!tp_client_border_is_enabled(second_client, 0));
			CHECK(first_client->content_geom.w == first_content.w &&
				  first_client->content_geom.h == first_content.h);
			CHECK(second_client->content_geom.w == second_content.w &&
				  second_client->content_geom.h == second_content.h);
			tp_client_set_fullscreen(first_client, true);
			tp_arrange_flush(&run->server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
			tp_client_set_fullscreen(first_client, false);
			tp_arrange_flush(&run->server);
			CHECK(tp_client_border_is_enabled(first_client, 0));
			run->server.settings.border_width = 0;
			tp_arrange_all(&run->server);
			tp_arrange_flush(&run->server);
			CHECK(!tp_client_border_is_enabled(first_client, 0));
		}
		destroy_window(&first);
		destroy_window(&second);
	}

	return true;
}
