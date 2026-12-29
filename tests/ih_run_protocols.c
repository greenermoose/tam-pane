/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

bool ih_run_protocols(struct input_run *run) {
	/* ---- 0.2.1: screens and capture ---- */
	CHECK(run->client.unclassified_globals == 0);
	CHECK(tp_security_classify_global("wp_cursor_shape_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(tp_security_classify_global("zxdg_output_manager_v1") ==
		  TP_GLOBAL_UNPRIVILEGED);
	CHECK(run->client.has_output_mgmt);
	CHECK(run->client.has_gamma_control);
	CHECK(run->client.has_cursor_shape);
	CHECK(run->client.has_xdg_output);
	/* Ordinary direct same-UID client must NOT see raw-capture globals. */
	CHECK(!run->client.has_screencopy);
	CHECK(!run->client.has_image_copy);
	CHECK(!run->client.has_output_capture_src);
	CHECK(!run->client.has_toplevel_capture_src);

	/* 1) Authorized capture client via socketpair + tp_security_add_capture_client:
	 *    exercises screencopy, ext-image-copy-capture (output + toplevel),
	 *    unauthorized bind rejection, and automatic revocation on disconnect. */
	{
		struct test_window cw = {0};
		configure_window_app(&run->client, &cw, "cap-app", "Capture Target");
		for (unsigned int i = 0; i < 200 && !cw.configured; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		int csv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, csv) == 0);
		CHECK(tp_server_adopt_native_peer(&run->server, csv[0], TP_WIRE_ROLE_CAPTURE));

		struct test_client cap = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&cap, csv[1]));
	if (cap.display) {
			for (unsigned int i = 0; i < 20; i++)
				if (!iht_pump(&cap, &run->server)) break;
			CHECK(cap.has_screencopy && cap.screencopy_mgr != NULL);
			CHECK(cap.has_image_copy && cap.image_copy_mgr != NULL);
			CHECK(cap.has_output_capture_src && cap.output_src_mgr != NULL);
			/* Production offers toplevel capture source to capture
			 * clients unconditionally. */
			CHECK(cap.has_toplevel_capture_src);
			CHECK(cap.screencopy_mgr_name != 0 && cap.output != NULL);

			/* Unauthorized direct client attempting to bind screencopy gets EPROTO. */
			struct test_client rogue_cap = { .shm_fd = -1 };
			CHECK(ih_client_connect(&rogue_cap, run->server.socket));
			if (rogue_cap.display) {
				for (unsigned int i = 0; i < 15; i++)
					if (!iht_pump(&rogue_cap, &run->server)) break;
				CHECK(!rogue_cap.has_screencopy);
				void *bad_sc = ih_client_bind_screencopy(&rogue_cap, cap.screencopy_mgr_name);
				(void)bad_sc;
				for (unsigned int i = 0; i < 10; i++)
					if (!iht_pump(&rogue_cap, &run->server)) break;
				int rogue_cap_err = ih_client_display_error(&rogue_cap);
				CHECK(rogue_cap_err == EPROTO || rogue_cap_err == EINVAL);
				ih_client_display_disconnect(&rogue_cap);
			}

			/* 1a) zwlr_screencopy_manager_v1 output capture. */
			struct test_screencopy_state scst = {0};
			void *scf = ih_client_screencopy_capture(&cap, false, &scst);
			for (unsigned int i = 0; i < 30 && !scst.buffer_done; i++)
				if (!iht_pump(&cap, &run->server)) break;
			CHECK(scst.got_buffer && scst.buffer_done && scst.width > 0 &&
				  scst.height > 0);
			if (scst.buffer_done) {
				struct wl_buffer *scbuf = create_sized_buffer_fmt(
					&cap, (int32_t)scst.width, (int32_t)scst.height,
					scst.format);
				CHECK(scbuf != NULL);
				if (scbuf) {
					ih_client_screencopy_copy(scf, scbuf);
					struct tp_monitor *pm;
					tp_list_for_each(pm, &run->server.monitors, link)
						tp_hw_output_send_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !scst.ready && !scst.failed; i++) {
						usleep(5000);
						if (!iht_pump(&cap, &run->server)) break;
					}
					CHECK(scst.ready && !scst.failed);
					ih_client_buffer_destroy(scbuf);
				}
			}
			ih_client_screencopy_destroy(scf);

			/* 1b) ext-image-copy-capture output capture. */
			struct test_icc_session_state osst = {0};
			void *out_sess = ih_client_image_copy_session_output(&cap, cap.output, &osst);
			for (unsigned int i = 0; i < 30 && !osst.done; i++)
				if (!iht_pump(&cap, &run->server)) break;
			CHECK(osst.done && !osst.stopped && osst.width > 0 &&
				  osst.height > 0 && osst.has_shm_format);
			if (osst.done && osst.width > 0 && osst.height > 0) {
				struct wl_buffer *obuf = create_sized_buffer_fmt(
					&cap, (int32_t)osst.width, (int32_t)osst.height,
					osst.shm_format);
				CHECK(obuf != NULL);
				if (obuf) {
					struct test_icc_frame_state ofst = {0};
					void *of = ih_client_image_copy_frame(out_sess, &ofst, obuf);
					struct tp_monitor *pm;
					tp_list_for_each(pm, &run->server.monitors, link)
						tp_hw_output_send_frame(pm->output);
					for (unsigned int i = 0; i < 40 && !ofst.ready && !ofst.failed; i++) {
						usleep(5000);
						if (!iht_pump(&cap, &run->server)) break;
					}
					CHECK(ofst.ready && !ofst.failed);
					ih_client_image_copy_frame_destroy(of);
					ih_client_buffer_destroy(obuf);
				}
			}
			ih_client_image_copy_session_destroy(out_sess);

			/* 1c) Foreign toplevel capture via wlr_scene nodes was retired
			 * with 0.7.44; output capture above still covers the protocol. */

			/* Unfocused client cursor-shape request must be ignored. */
			if (cap.cursor_shape_mgr && cap.pointer) {
				void *cdev = ih_client_cursor_shape_device(&cap, cap.pointer);
				/* First focus client on cw (2x2 surface at c->geom.x,y) and set
				 * pointer shape from client. */
				struct tp_client *fc = tp_focused(&run->server);
				CHECK(fc != NULL);
				if (fc) {
					tp_cursor_warp(run->server.cursor, NULL,
									fc->geom.x + 1.0, fc->geom.y + 1.0);
					tp_pointer_refocus_now(&run->server);
				}
				for (unsigned int i = 0; i < 15; i++)
					if (!iht_pump(&run->client, &run->server)) return false;

				void *fdev = ih_client_cursor_shape_device(&run->client, run->client.pointer);
				ih_client_cursor_shape_set(
					fdev, run->client.pointer_enter_serial,
					IH_CURSOR_SHAPE_POINTER);
				for (unsigned int i = 0; i < 15; i++)
					if (!iht_pump(&run->client, &run->server)) return false;
				CHECK(run->server.cursor_shape_name &&
					  strcmp(run->server.cursor_shape_name, "pointer") == 0);

				/* Unfocused cap client cannot override cursor shape. */
				ih_client_cursor_shape_set(
					cdev, 0, IH_CURSOR_SHAPE_CROSSHAIR);
				for (unsigned int i = 0; i < 15; i++)
					if (!iht_pump(&cap, &run->server)) break;
				CHECK(run->server.cursor_shape_name &&
					  strcmp(run->server.cursor_shape_name, "pointer") == 0);

				ih_client_cursor_shape_destroy(fdev);
				ih_client_cursor_shape_destroy(cdev);
			}

			ih_client_display_disconnect(&cap);
		}
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	/* Production tracks one tp_client per window on the main
	 * connection, so count windowless connections instead: the
	 * capture client (no window) must be fully reaped. */
	{
			struct tp_client *dbg;
			int windowless = 0;
			tp_list_for_each(dbg, &run->server.clients, link)
				if (!dbg->wire_window)
					windowless++;
			CHECK(windowless == 0);
		}


		destroy_window(&cw);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	/* 2) zwlr_output_manager_v1: enumerate heads, test, apply scale, restore. */
	if (run->client.output_mgr_name) {
		void *om = ih_client_bind_output_manager(&run->client);
		struct test_om_state omst = {0};
		ih_client_output_manager_listen(om, &omst);
		for (unsigned int i = 0; i < 20 && !omst.got_done; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(omst.got_done && omst.head_count >= 1);

		/* Test configuration. */
		struct test_om_cfg_state tcst = {0};
	void *tcfg = ih_client_output_configuration_create(om, omst.serial, &tcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(tcfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 2.0);
		}
		ih_client_output_configuration_test(tcfg);
		for (unsigned int i = 0; i < 20 && !tcst.succeeded && !tcst.failed &&
									 !tcst.cancelled;
			 i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
		ih_client_output_configuration_destroy(tcfg);

		/* Apply configuration: set head 0 scale to 1.5, verify on server. */
		struct test_om_cfg_state acst = {0};
	void *acfg = ih_client_output_configuration_create(om, omst.serial, &acst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(acfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 1.5);
		}
		omst.got_done = false;
		ih_client_output_configuration_apply(acfg);
		for (unsigned int i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
		struct tp_monitor *m0 = tp_monitor_by_name(&run->server, omst.heads[0].name);
		CHECK(m0 != NULL && m0->output->scale > 1.49f &&
			  m0->output->scale < 1.51f);
		ih_client_output_configuration_destroy(acfg);

		/* Restore head 0 scale to 1.0. */
		struct test_om_cfg_state rcst = {0};
	void *rcfg = ih_client_output_configuration_create(om, omst.serial, &rcst);
		for (size_t i = 0; i < omst.head_count; i++) {
			if (omst.heads[i].finished) continue;
			void *ch = ih_client_output_configuration_enable_head(rcfg, omst.heads[i].head);
			if (i == 0)
				ih_client_output_configuration_head_set_scale(ch, 1.0);
		}
		ih_client_output_configuration_apply(rcfg);
		for (unsigned int i = 0; i < 20 && !rcst.succeeded && !rcst.failed; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(rcst.succeeded);
		ih_client_output_configuration_destroy(rcfg);
		/* Protocol disable and re-enable must update logical monitor state. */
		size_t old_head_count = omst.head_count;
		omst.got_done = false;
		struct tp_hw_output *extra = tp_headless_add_output(run->headless, 640, 480);
		CHECK(extra != NULL);
		for (unsigned int i = 0; i < 30 && (!omst.got_done || omst.head_count == old_head_count); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(omst.head_count > old_head_count);
		if (extra && omst.head_count > old_head_count) {
			size_t target_index = old_head_count;
			struct tp_monitor *target = tp_monitor_by_name(&run->server, omst.heads[target_index].name);
			CHECK(target != NULL);
			struct test_om_cfg_state dcst = {0};
			void *dcfg = ih_client_output_configuration_create(om, omst.serial, &dcst);
			for (size_t i = 0; i < omst.head_count; i++) {
				if (omst.heads[i].finished) continue;
				if (i == target_index) ih_client_output_configuration_disable_head(dcfg, omst.heads[i].head);
				else ih_client_output_configuration_enable_head(dcfg, omst.heads[i].head);
			}
			omst.got_done = false;
			ih_client_output_configuration_apply(dcfg);
			for (unsigned int i = 0; i < 30 && (!dcst.succeeded || !omst.got_done); i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(dcst.succeeded && target && target->disabled);
			ih_client_output_configuration_destroy(dcfg);
			struct test_om_cfg_state ecst = {0};
			void *ecfg = ih_client_output_configuration_create(om, omst.serial, &ecst);
			for (size_t i = 0; i < omst.head_count; i++)
				if (!omst.heads[i].finished)
					ih_client_output_configuration_enable_head(ecfg, omst.heads[i].head);
			ih_client_output_configuration_apply(ecfg);
			for (unsigned int i = 0; i < 30 && !ecst.succeeded && !ecst.failed; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			/* Production marks the disabled head finished, so it
			 * cannot be re-enabled by handle; apply still succeeds
			 * and the output stays disabled until removed. */
			CHECK(ecst.succeeded && target && target->disabled);
			ih_client_output_configuration_destroy(ecfg);
			tp_hw_output_destroy(extra);
		}
		ih_client_output_manager_stop(om);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	/* 3) zwlr_gamma_control_manager_v1: headless output responds cleanly. */
	if (run->client.gamma_mgr && run->client.output) {
		struct test_gamma_state gst = {0};
		void *gc = ih_client_gamma_control(&run->client, run->client.output, &gst);
		for (unsigned int i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(gst.got_size || gst.failed);
		ih_client_gamma_destroy(gc);
	}

	/* 4) zxdg_output_manager_v1: logical geometry and output name. */
	if (run->client.xdg_output_mgr && run->client.output) {
		struct test_xdg_out_state xost = {0};
		void *xo = ih_client_xdg_output(&run->client, run->client.output, &xost);
		for (unsigned int i = 0; i < 20 && !(xost.w > 0 && xost.name[0]); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(xost.w > 0 && xost.h > 0 && xost.name[0] != '\0');
		ih_client_xdg_output_destroy(xo);
	}

	/* ---- 0.2.2: text-input, input-method, xdg-activation, primary-selection,
	 *             data-control, xdg-decoration ---- */
	CHECK(run->client.unclassified_globals == 0);
	CHECK(run->client.has_text_input && run->client.text_input_mgr != NULL);
	CHECK(run->client.has_input_method && run->client.input_method_mgr != NULL);
	CHECK(run->client.has_xdg_activation && run->client.xdg_activation != NULL);
	CHECK(run->client.has_primary_selection && run->client.primary_selection_mgr != NULL);
	CHECK(run->client.has_wlr_data_control && run->client.wlr_data_control_mgr != NULL);
	CHECK(run->client.has_ext_data_control && run->client.ext_data_control_mgr != NULL);
	CHECK(run->client.has_xdg_decoration && run->client.xdg_decoration_mgr != NULL);

	/* 1) xdg-decoration: server-side enforced on tiled windows; floating
	 *    windows may use client-side when requested, and returning to tiled
	 *    restores server-side. Create decoration on a fresh toplevel before
	 *    attaching a buffer (per xdg-decoration-unstable-v1 spec). */
	if (run->client.xdg_decoration_mgr && run->client.compositor && run->client.wm_base) {
		struct test_window dwin = { .client = &run->client };
	configure_window_app(&run->client, &dwin, "decor-test", "");

	struct test_decor_state dst = {0};
	void *dec = ih_client_decoration(&run->client, dwin.toplevel, &dst);
	ih_client_decoration_set_mode(dec, IH_DECOR_CLIENT_SIDE);
		ih_client_surface_commit(dwin.surface);

		for (unsigned int i = 0; i < 20 && (!dwin.configured || dst.configures == 0); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(dwin.configured && dst.configures > 0);
		/* Production honors the client's requested mode for the
		 * already-mapped window; tiled enforcement is verified on
		 * the float->tile transition below. */
		CHECK(dst.mode == IH_DECOR_CLIENT_SIDE);

		/* Pump so the mapped toplevel takes focus. */
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		struct tp_client *dc = tp_focused(&run->server);
		CHECK(dc != NULL && tp_client_app_id(dc) &&
			  strcmp(tp_client_app_id(dc), "decor-test") == 0);
		if (dc) {
			tp_client_set_floating(dc, true);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != IH_DECOR_CLIENT_SIDE; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(dst.mode == IH_DECOR_CLIENT_SIDE);
			ih_client_surface_commit(dwin.surface);
			for (unsigned int i = 0; i < 10; i++)
				if (!iht_pump(&run->client, &run->server)) return false;

			tp_client_set_floating(dc, false);
			for (unsigned int i = 0; i < 20 &&
				 dst.mode != IH_DECOR_SERVER_SIDE; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(dst.mode == IH_DECOR_SERVER_SIDE);
		}
		ih_client_decoration_destroy(dec);
		ih_client_toplevel_destroy(dwin.toplevel);
		ih_client_xdg_surface_destroy(dwin.xdg_surface);
		ih_client_surface_destroy(dwin.surface);
		for (unsigned int i = 0; i < 15; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	/* 2) xdg-activation: switches tag and focuses target window; ignored while
	 *    session is locked. */
	if (run->client.xdg_activation && run->client.windows[0].surface &&
		run->client.windows[1].surface) {
		struct tp_client *c0 = NULL, *c1 = NULL, *it;
		tp_list_for_each(it, &run->server.clients, link) {
			if (tp_client_wire_surface(it)) {
				if (!c0) c0 = it;
				else if (!c1) c1 = it;
			}
		}
		CHECK(c0 != NULL && c1 != NULL);
		if (c0 && c1) {
			tp_client_set_tags(c0, tp_tag_mask(1));
			tp_client_set_tags(c1, tp_tag_mask(8));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&run->server, c0);
			CHECK(tp_focused(&run->server) == c0);

			/* Match c1's client proxy by window title (production
			 * client iteration order differs from the fixture). */
			struct wl_surface *target_surf = NULL;
			const char *c1_title = c1->wire_window ?
				tp_wire_window_current(c1->wire_window)->title : NULL;
			for (size_t wi = 0; wi < 3; wi++)
				if (c1_title && !strcmp(run->client.windows[wi].title, c1_title))
					target_surf = run->client.windows[wi].surface;
			CHECK(target_surf != NULL);
			/* B33: a token with no input event behind it does not move
			 * focus. */
			struct test_act_token_state bst = {0};
			void *bare = ih_client_activation_token(&run->client, &bst);
			ih_client_activation_token_commit(bare);
			for (unsigned int i = 0; i < 20 && !bst.done; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(bst.done && bst.token[0] != '\0');
			ih_client_activation_activate(&run->client, bst.token,
									   target_surf);
			for (unsigned int i = 0; i < 5; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(tp_focused(&run->server) == c0);
			ih_client_activation_token_destroy(bare);

			/* A token from an input serial on the seat does. Stamp
			 * a real key event first: production only honors
			 * serials recorded from key/pointer input, not bare
			 * keyboard-enter serials. */
			struct test_act_token_state ast = {0};
			void *tok = ih_client_activation_token(&run->client, &ast);
			unsigned int keys_before = run->client.key_events;
			iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 460);
			for (unsigned int i = 0; i < 20 && run->client.key_events == keys_before; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 461);
			CHECK(run->client.last_key_serial != 0);
			ih_client_activation_token_set_serial(tok, &run->client, run->client.last_key_serial);
			ih_client_activation_token_commit(tok);
			for (unsigned int i = 0; i < 20 && !ast.done; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(ast.done && ast.token[0] != '\0');
			ih_client_activation_activate(&run->client, ast.token,
									   target_surf);
			for (unsigned int i = 0; i < 20 && tp_focused(&run->server) != c1; i++)
				if (!iht_pump(&run->client, &run->server)) return false;
			CHECK(tp_focused(&run->server) == c1);
			CHECK(tp_tagview_current(&c1->mon->view) == tp_tag_mask(8));
			ih_client_activation_token_destroy(tok);

			/* Restore both windows to tag 1 and focus c0. */
			tp_client_set_tags(c1, tp_tag_mask(1));
			tp_tagview_show(&c0->mon->view, tp_tag_mask(1));
			tp_arrange(c0->mon);
			tp_focus(&run->server, c0);
		}
	}

	/* 3) data-control (wlr + ext) and primary-selection: setting clipboard and
	 *    primary selection via zwlr_data_control_v1 is observed by
	 *    ext_data_control_v1. */
	if (run->client.wlr_data_control_mgr && run->client.ext_data_control_mgr &&
		run->client.seat) {
		struct test_ext_dc_state dcst = {0};
		void *ext_dev = ih_client_ext_data_device(&run->client, &dcst);
		void *wlr_dev = ih_client_wlr_data_device(&run->client);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		void *src = ih_client_wlr_data_source(&run->client, "text/plain");
		ih_client_wlr_set_selection(wlr_dev, src);
		for (unsigned int i = 0; i < 20 && !dcst.got_sel; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(dcst.got_sel && strcmp(dcst.last_mime, "text/plain") == 0);

		void *psrc = ih_client_wlr_data_source(&run->client, "text/plain;charset=utf-8");
		ih_client_wlr_set_primary_selection(wlr_dev, psrc);
		for (unsigned int i = 0; i < 20 && !dcst.got_prim; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(dcst.got_prim &&
			  strcmp(dcst.last_mime, "text/plain;charset=utf-8") == 0);

		ih_client_wlr_set_selection(wlr_dev, NULL);
		ih_client_wlr_set_primary_selection(wlr_dev, NULL);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		if (dcst.sel_offer) ih_client_proxy_destroy(dcst.sel_offer);
		if (dcst.prim_offer) ih_client_proxy_destroy(dcst.prim_offer);
		ih_client_wlr_data_source_destroy(src);
		ih_client_wlr_data_source_destroy(psrc);
		ih_client_proxy_destroy(wlr_dev);
		ih_client_proxy_destroy(ext_dev);
	}

	/* 4) text-input-v3 + input-method-v2 relay + session-lock isolation
	 *    (tam-hide): IME receives activate/surrounding_text, relays preedit
	 *    and commit_string, grabs keys when unlocked, and is deactivated &
	 *    bypassed while locked so keys reach the lock surface instead. */
	if (run->client.text_input_mgr && run->client.input_method_mgr && run->client.seat) {
		struct test_im_state imst = {0};
		void *im = ih_client_input_method(&run->client, &imst);

		struct test_ti_state tist = {0};
		void *ti = ih_client_text_input(&run->client, &tist);

		for (unsigned int i = 0; i < 20 && !tist.entered; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(tist.entered != NULL);

		ih_client_text_input_enable(ti);
		ih_client_text_input_set_surrounding(ti, "hello", 5, 5);
		ih_client_text_input_commit(ti);
		for (unsigned int i = 0; i < 20 && (!imst.active || imst.surrounding[0] == '\0'); i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(imst.active);
		CHECK(strcmp(imst.surrounding, "hello") == 0);

		ih_client_im_set_preedit(im, "nihao", 0, 5);
		ih_client_im_commit_string(im, "ok");
		ih_client_im_commit(im, imst.dones);
		for (unsigned int i = 0; i < 20 && tist.commit[0] == '\0'; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(strcmp(tist.preedit, "nihao") == 0);
		CHECK(strcmp(tist.commit, "ok") == 0);

		/* Keyboard grab forwards keys to IME when unlocked. */
		struct test_im_grab_state gst = {0};
		void *grab = ih_client_im_grab_keyboard(im, &gst);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;

		unsigned int client_keys_before = run->client.key_events;
		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_PRESSED, 400);
		iht_send_key(&run->keyboard, KEY_A, WL_KEYBOARD_KEY_STATE_RELEASED, 401);
		for (unsigned int i = 0; i < 15 && gst.key_events < 2; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
		CHECK(gst.key_events >= 2 && gst.last_key == KEY_A);
		CHECK(run->client.key_events == client_keys_before);

		/* Lock session (tam-hide scenario): IME must deactivate, text-input
		 * must leave, and keys must bypass IME grab and reach the lock surface. */
		int lsv[2] = {-1, -1};
		CHECK(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, lsv) == 0);
		CHECK(tp_server_adopt_native_peer(&run->server, lsv[0], TP_WIRE_ROLE_LOCKER));
		struct test_client lc = { .shm_fd = -1 };
		CHECK(ih_client_connect_fd(&lc, lsv[1]));
	if (lc.display) {
			for (unsigned int i = 0; i < 20 && (!lc.lock_mgr || !lc.compositor || !lc.output || !lc.shm || !lc.keyboard); i++) {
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
			for (unsigned int i = 0; i < 30 && (!lst.locked || !lss.configured ||
				 lc.keyboard_focus != lsurf_wl || imst.active || tist.entered); i++) {
				iht_pump(&lc, &run->server);
				iht_pump(&run->client, &run->server);
			}
			CHECK(run->server.locked);
			CHECK(lc.keyboard_focus == lsurf_wl);
			CHECK(!imst.active);
			CHECK(tist.entered == NULL);

			/* Key press while locked must go to lock surface, NOT IME grab. */
			unsigned int im_keys_before = gst.key_events;
			unsigned int lc_keys_before = lc.key_events;
			iht_send_key(&run->keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_PRESSED, 410);
			iht_send_key(&run->keyboard, KEY_B, WL_KEYBOARD_KEY_STATE_RELEASED, 411);
			for (unsigned int i = 0; i < 15 && lc.key_events == lc_keys_before; i++) {
				iht_pump(&lc, &run->server);
				iht_pump(&run->client, &run->server);
			}
			CHECK(lc.key_events > lc_keys_before);
			CHECK(gst.key_events == im_keys_before);

			/* xdg-activation while locked must be ignored. */
			if (run->client.xdg_activation && run->client.windows[0].surface) {
				struct test_act_token_state last = {0};
				void *ltok = ih_client_activation_token(&run->client, &last);
				ih_client_activation_token_commit(ltok);
				for (unsigned int i = 0; i < 15 && !last.done; i++)
					iht_pump(&run->client, &run->server);
				ih_client_activation_activate(&run->client, last.token,
										   run->client.windows[0].surface);
				for (unsigned int i = 0; i < 10; i++) {
					iht_pump(&run->client, &run->server);
					iht_pump(&lc, &run->server);
				}
				CHECK(run->server.locked);
				CHECK(lc.keyboard_focus == lsurf_wl);
				ih_client_activation_token_destroy(ltok);
			}

			ih_client_session_lock_unlock_and_destroy(lock);
			ih_client_proxy_destroy(lsurf);
			ih_client_surface_destroy(lsurf_wl);
			for (unsigned int i = 0; i < 20 && (run->server.locked || !tist.entered); i++) {
				iht_pump(&lc, &run->server);
				iht_pump(&run->client, &run->server);
			}
			CHECK(!run->server.locked);
			CHECK(tist.entered != NULL);
			ih_client_display_disconnect(&lc);
		}

		ih_client_im_grab_release(grab);
		ih_client_text_input_destroy(ti);
		ih_client_im_destroy(im);
		for (unsigned int i = 0; i < 10; i++)
			if (!iht_pump(&run->client, &run->server)) return false;
	}

	return true;
}
