/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libwayland-client driver for test_visuals_gles2, kept in its own TU:
 * wayland-client headers collide with the native platform headers the
 * server side of the test includes. */
#ifndef TP_TEST_VISUALS_GLES2_CLIENT_H
#define TP_TEST_VISUALS_GLES2_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

struct vg_client;

struct vg_client_state {
	bool ready; /* compositor, shm and xdg_wm_base bound */
	bool has_layer_shell;
	bool configured;
	bool panel_configured;
};

enum vg_shm_format {
	VG_SHM_FORMAT_ARGB8888 = 0,
	VG_SHM_FORMAT_XRGB8888 = 1,
};

struct vg_client *vg_client_connect(const char *socket);
const struct vg_client_state *vg_client_state(const struct vg_client *vc);
void vg_client_pump(struct vg_client *vc);
void vg_client_destroy(struct vg_client *vc);

void *vg_client_window_surface(struct vg_client *vc);
void *vg_client_create_window(struct vg_client *vc);
void vg_client_create_panel(struct vg_client *vc);
void *vg_client_panel_surface(struct vg_client *vc);

void *vg_client_make_buffer(struct vg_client *vc, int w, int h,
			    uint32_t pixel, enum vg_shm_format fmt);
void vg_client_surface_attach(void *surface, void *buffer);
void vg_client_surface_damage_buffer(void *surface, int x, int y, int w, int h);
void vg_client_surface_commit(void *surface);

#endif
