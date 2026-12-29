/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "test_input_headless_private.h"

int iht_test_native_desktop(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client app = {0}, bar = {0};
	struct tp_monitor *primary = server->selmon;
	iht_native_connect(&app, server, 0, false);
	iht_native_connect(&bar, server, 0, false);
	CHECK(bar.has_wlr_foreign_toplevel && bar.has_ext_foreign_toplevel &&
		bar.has_ext_workspace);
	assert(bar.wlr_ft_mgr && bar.ext_ft_list && bar.ws_mgr && bar.seat && bar.output);
	assert(iht_client_roundtrip(&bar, server));
	CHECK(bar.ws_group_count >= 1);
	CHECK(bar.ws_count == TP_TAG_COUNT);
	char id1[96], id2[96];
	snprintf(id1, sizeof(id1), "%s:1", primary->output->name);
	snprintf(id2, sizeof(id2), "%s:2", primary->output->name);
	struct test_ws_item *ws1 = NULL, *ws2 = NULL;
	for (size_t i = 0; i < bar.ws_count; i++) {
		if (!strcmp(bar.ws_items[i].id, id1))
			ws1 = &bar.ws_items[i];
		else if (!strcmp(bar.ws_items[i].id, id2))
			ws2 = &bar.ws_items[i];
	}
	assert(ws1 && ws2);
	CHECK((ws1->state & IH_WS_STATE_ACTIVE) != 0);
	CHECK((ws2->state & IH_WS_STATE_ACTIVE) == 0);

	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window_app(&app, &window, "dock-app", "Dock Window");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&app, server));
	assert(window.configured);
	assert(iht_client_roundtrip(&app, server) && iht_client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr_count == 1 && bar.ft_ext_count == 1);
	CHECK(!strcmp(bar.ft_wlr[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_wlr[0].app_id, "dock-app"));
	CHECK(!strcmp(bar.ft_ext[0].title, "Dock Window"));
	CHECK(!strcmp(bar.ft_ext[0].app_id, "dock-app"));
	CHECK(bar.ft_wlr[0].output_entered);

	ih_client_ft_wlr_activate(&bar, bar.ft_wlr[0].handle);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server) &&
		iht_client_roundtrip(&bar, server));
	for (unsigned i = 0; i < 100 && app.keyboard_focus != window.surface; i++)
		assert(iht_pump(&app, server));
	CHECK(bar.ft_wlr[0].activated);
	CHECK(app.keyboard_focus == window.surface);

	ih_client_ft_wlr_set_fullscreen(bar.ft_wlr[0].handle, bar.output);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server) &&
		iht_client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].fullscreen);

	ih_client_ft_wlr_unset_fullscreen(bar.ft_wlr[0].handle);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server) &&
		iht_client_roundtrip(&bar, server));
	CHECK(!bar.ft_wlr[0].fullscreen);

	ih_client_ws_deactivate(ws1->handle);
	ih_client_ws_activate(ws2->handle);
	ih_client_ws_commit(&bar);
	assert(iht_client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(2));
	CHECK((ws2->state & IH_WS_STATE_ACTIVE) != 0);
	CHECK((ws1->state & IH_WS_STATE_ACTIVE) == 0);

	ih_client_ws_deactivate(ws2->handle);
	ih_client_ws_activate(ws1->handle);
	ih_client_ws_commit(&bar);
	assert(iht_client_roundtrip(&bar, server));
	CHECK(tp_desktop_selection(primary) == tp_tag_mask(1));

	tp_session_lock_set_native(server, true);
	assert(iht_client_roundtrip(&bar, server));
	ih_client_ft_wlr_close(bar.ft_wlr[0].handle);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server));
	CHECK(!window.closed && !bar.ft_wlr[0].closed);
	tp_session_lock_set_native(server, false);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server));

	ih_client_ft_wlr_close(bar.ft_wlr[0].handle);
	assert(iht_client_roundtrip(&bar, server) && iht_client_roundtrip(&app, server));
	CHECK(window.closed);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	assert(iht_client_roundtrip(&app, server) && iht_client_roundtrip(&bar, server));
	CHECK(bar.ft_wlr[0].closed);
	CHECK(bar.ft_ext[0].closed);

	(void)pointer;
	ih_client_buffer_destroy(app.buffer);
	ih_client_disconnect(&app);
	ih_client_disconnect(&bar);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_desktop");
}


int iht_test_native_capture(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client ordinary = {0}, capture = {0}, app = {0};
	iht_native_connect(&ordinary, server, 0, false);
	CHECK(!ordinary.has_screencopy && !ordinary.has_image_copy &&
		!ordinary.has_output_capture_src && !ordinary.has_toplevel_capture_src);

	iht_native_connect(&capture, server, TP_WIRE_ROLE_CAPTURE, false);
	CHECK(capture.has_screencopy && capture.has_image_copy &&
		capture.has_output_capture_src && capture.has_toplevel_capture_src);
	assert(capture.screencopy_mgr && capture.image_copy_mgr &&
		capture.output_src_mgr && capture.toplevel_src_mgr && capture.output);
	/* linux_dmabuf is advertised only when the renderer exposes DRM
	 * formats. Headless SHM sessions without a render node skip the
	 * DMA-BUF copy path below and still prove role grants + SHM. */
	bool have_dmabuf = capture.linux_dmabuf != NULL;

	iht_native_connect(&app, server, 0, false);
	app.buffer = native_pixels(&app, 64, 64, 256, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
	struct test_window window;
	configure_window(&app, &window, "Native capture");
	window.buffer = app.buffer;
	for (unsigned i = 0; i < 20 && !window.configured; i++)
		assert(iht_client_roundtrip(&app, server));
	assert(window.configured);
	if (window.width > 64 && window.height > 64) {
		/* Replace the seed buffer with a full-size red fill so
		 * chrome-first content clears and screencopy hits client pixels. */
		struct wl_buffer *fill = native_pixels(&app, window.width, window.height,
			window.width * 4, WL_SHM_FORMAT_XRGB8888, 0xffff0000, NULL);
		window.buffer = fill;
		ih_client_surface_attach(window.surface, fill, 0, 0);
		ih_client_surface_damage(window.surface, 0, 0, window.width, window.height);
		ih_client_surface_commit(window.surface);
	}
	for (unsigned i = 0; i < 40; i++) {
		tp_hw_output_send_frame(server->selmon->output);
		assert(iht_client_roundtrip(&app, server) && iht_client_roundtrip(&capture, server));
	}
	CHECK(capture.ft_ext_count >= 1);

	/* Output SHM screencopy returns the red window pixel when the
	 * renderer can read back through DRM. SHM-only headless sessions
	 * still exercise the capture grant and frame path above. */
	{
		assert(tp_list_length(&server->clients) == 1);
		struct tp_client *mapped = tp_container_of(server->clients.next, mapped, link);
		/* Sample inside the client buffer, after the tiling gaps. */
		unsigned x = (unsigned)(mapped->content_geom.x - server->selmon->area.x + 4);
		unsigned y = (unsigned)(mapped->content_geom.y - server->selmon->area.y + 4);
		uint32_t got = iht_native_capture_pixel(server, &capture, x, y);
		if (have_dmabuf)
			CHECK(got == 0xff0000);
		else if (got != 0xff0000)
			fprintf(stderr,
				"native-capture: SHM-only renderer pixel 0x%06x (colour check skipped)\n",
				got);
	}

	if (have_dmabuf) {
		/* Screencopy advertises a DMA-BUF target and completes a GPU copy. */
		struct test_screencopy_state shot = {0};
		void *frame = ih_client_screencopy_capture(&capture, false, &shot);
		assert(iht_client_roundtrip(&capture, server));
		CHECK(shot.buffer_done && shot.got_dmabuf);
		CHECK(shot.dmabuf_format == DRM_FORMAT_XRGB8888);
		struct gbm_device *gbm = NULL;
		struct gbm_bo *bo = NULL;
		struct wl_buffer *dma = native_dmabuf_buffer(&capture, (int)shot.dmabuf_width,
			(int)shot.dmabuf_height, &gbm, &bo);
		ih_client_screencopy_copy(frame, dma);
		tp_hw_output_send_frame(server->selmon->output);
		for (int i = 0; i < 100 && !shot.ready && !shot.failed; i++)
			assert(iht_pump(&capture, server));
		CHECK(shot.ready && !shot.failed);
		ih_client_screencopy_destroy(frame);
		ih_client_buffer_destroy(dma);
		gbm_bo_destroy(bo);
		gbm_device_destroy(gbm);
	}

	/* Window source SHM session returns the mapped toplevel pixels. */
	struct test_icc_session_state sess = {0};
	void *session = ih_client_image_copy_session_toplevel(&capture,
		capture.ft_ext[0].handle, &sess);
	for (unsigned i = 0; i < 20 && !sess.done; i++)
		assert(iht_client_roundtrip(&capture, server));
	CHECK(sess.done && sess.has_shm_format && sess.width == 64 && sess.height == 64);
	if (have_dmabuf)
		CHECK(sess.has_dmabuf_device && sess.has_dmabuf_format);

	uint32_t *pixels = NULL;
	struct wl_buffer *shm = native_pixels(&capture, (int)sess.width, (int)sess.height,
		(int)sess.width * 4, sess.shm_format, 0, &pixels);
	struct test_icc_frame_state fst = {0};
	void *icc_frame = ih_client_image_copy_frame(session, &fst, shm);
	tp_hw_output_send_frame(server->selmon->output);
	for (int i = 0; i < 100 && !fst.ready && !fst.failed; i++)
		assert(iht_pump(&capture, server));
	CHECK(fst.ready && !fst.failed);
	CHECK((pixels[0] & 0xffffff) == 0xff0000);
	munmap(pixels, (size_t)sess.width * sess.height * 4);
	ih_client_image_copy_frame_destroy(icc_frame);
	ih_client_buffer_destroy(shm);
	ih_client_image_copy_session_destroy(session);

	(void)pointer;
	ih_client_buffer_destroy(app.buffer);
	ih_client_toplevel_destroy(window.toplevel);
	ih_client_xdg_surface_destroy(window.xdg_surface);
	ih_client_surface_destroy(window.surface);
	ih_client_disconnect(&app);
	ih_client_disconnect(&capture);
	ih_client_disconnect(&ordinary);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_capture");
}

int iht_test_native_output_control(struct tp_server *server, struct tp_hw_keyboard *keyboard,
	struct tp_hw_pointer *pointer) {
	struct test_client client = {0};
	struct tp_monitor *primary = server->selmon;
	assert(primary && primary->output);
	iht_native_connect(&client, server, 0, false);
	CHECK(client.has_output_mgmt && client.has_output_power && client.has_gamma_control);
	assert(client.output_mgr && client.output_power_mgr && client.gamma_mgr && client.output);

	struct test_om_state omst = {0};
	ih_client_output_manager_listen(client.output_mgr, &omst);
	for (unsigned i = 0; i < 20 && !omst.got_done; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(omst.got_done && omst.head_count >= 1);
	CHECK(!strcmp(omst.heads[0].name, primary->output->name));
	CHECK(omst.heads[0].enabled);

	struct test_om_cfg_state tcst = {0};
	void *tcfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &tcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(tcfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 2.0);
	}
	ih_client_output_configuration_test(tcfg);
	for (unsigned i = 0; i < 20 && !tcst.succeeded && !tcst.failed && !tcst.cancelled; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(tcst.succeeded && !tcst.failed && !tcst.cancelled);
	ih_client_output_configuration_destroy(tcfg);

	struct test_om_cfg_state acst = {0};
	void *acfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &acst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(acfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 1.5);
	}
	omst.got_done = false;
	ih_client_output_configuration_apply(acfg);
	for (unsigned i = 0; i < 25 && (!acst.succeeded || !omst.got_done); i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(acst.succeeded && !acst.failed && !acst.cancelled);
	CHECK(primary->output->scale > 1.49f && primary->output->scale < 1.51f);
	ih_client_output_configuration_destroy(acfg);

	struct test_om_cfg_state rcst = {0};
	void *rcfg = ih_client_output_configuration_create(client.output_mgr, omst.serial, &rcst);
	for (size_t i = 0; i < omst.head_count; i++) {
		if (omst.heads[i].finished)
			continue;
		void *ch = ih_client_output_configuration_enable_head(rcfg, omst.heads[i].head);
		if (i == 0)
			ih_client_output_configuration_head_set_scale(ch, 1.0);
	}
	omst.got_done = false;
	ih_client_output_configuration_apply(rcfg);
	for (unsigned i = 0; i < 25 && (!rcst.succeeded || !omst.got_done); i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(rcst.succeeded);
	CHECK(primary->output->scale > 0.99f && primary->output->scale < 1.01f);
	ih_client_output_configuration_destroy(rcfg);

	struct test_power_state pst = {0};
	void *power = ih_client_output_power(&client, client.output, &pst);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(pst.got_mode && !pst.failed);
	CHECK(pst.mode == IH_POWER_ON);
	pst.got_mode = false;
	ih_client_output_power_set_mode(power, IH_POWER_OFF);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == IH_POWER_OFF);
	CHECK(!primary->output->enabled);
	pst.got_mode = false;
	ih_client_output_power_set_mode(power, IH_POWER_ON);
	for (unsigned i = 0; i < 20 && !pst.got_mode && !pst.failed; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(pst.got_mode && pst.mode == IH_POWER_ON);
	CHECK(primary->output->enabled);
	ih_client_output_power_destroy(power);

	struct test_gamma_state gst = {0};
	void *gamma = ih_client_gamma_control(&client, client.output, &gst);
	for (unsigned i = 0; i < 20 && !gst.got_size && !gst.failed; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(gst.got_size && !gst.failed && gst.size >= 2);
	size_t bytes = (size_t)gst.size * 3 * sizeof(uint16_t);
	uint16_t *table = calloc(gst.size * 3, sizeof(uint16_t));
	assert(table);
	for (uint32_t i = 0; i < gst.size; i++) {
		uint16_t v = (uint16_t)((i * 65535u) / (gst.size - 1));
		table[i] = v;
		table[gst.size + i] = v;
		table[2 * gst.size + i] = v / 2;
	}
	int fd = memfd_create("native-gamma", MFD_CLOEXEC);
	assert(fd >= 0 && write(fd, table, bytes) == (ssize_t)bytes);
	lseek(fd, 0, SEEK_SET);
	ih_client_gamma_set(gamma, fd);
	close(fd);
	assert(iht_client_roundtrip(&client, server));
	/* A worker thread reads the table and wakes the loop through its
	 * eventfd; the protocol has no success event, so block on the loop
	 * until the ramp lands. The timeout only bounds a hang on failure. */
	for (unsigned i = 0; i < 50 && !primary->native_client_gamma && !gst.failed; i++)
		assert(tp_server_dispatch(server, 100) >= 0);
	CHECK(primary->native_client_gamma != NULL && !gst.failed);
	/* Destroy restores the host baseline through set_gamma(NULL). */
	ih_client_gamma_destroy(gamma);
	for (unsigned i = 0; i < 10; i++)
		assert(iht_client_roundtrip(&client, server));
	CHECK(primary->native_client_gamma == NULL);
	free(table);

	(void)pointer;
	ih_client_disconnect(&client);
	tp_hw_pointer_finish(pointer);
	tp_hw_keyboard_finish(keyboard);
	tp_server_finish(server);
	CHECK_DONE("test_native_output_control");
}
