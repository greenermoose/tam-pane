/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * A client is one toplevel window. It holds only what window management
 * needs; visual effects and scripting state will live in their own
 * modules, never as more flags here.
 */
#ifndef TAM_PANE_CLIENT_H
#define TAM_PANE_CLIENT_H

#include "tam-pane/geom.h"
#include "tam-pane/tags.h"
#include <stdbool.h>
#include <time.h>
#include "tam-pane/platform/native.h"

struct tp_server;
struct tp_monitor;
struct tp_decoration;
struct tp_foreign_toplevel;
struct tp_scene_node;
struct tp_hw_surface;
struct tp_hw_xdg_surface;
struct tp_hw_xdg_toplevel;
struct tp_wire_window;

struct tp_client {
	struct tp_list link;  /* tp_server.clients */
	struct tp_list flink; /* tp_server.focus_stack */
	struct tp_list presentations; /* Secondary output scenes. */
	uint64_t id;
	struct tp_server *server;
	struct tp_monitor *mon;
	char *home_output; /* original output name when displaced by hot-plug */
	/* float_geom when it left home_output, relative to that output's
	 * origin; valid while home_output is set. */
	struct tp_rect home_float_geom;
	struct tp_hw_xdg_toplevel *toplevel;
	struct tp_wire_window *wire_window;
	struct tp_scene_node *wire_buffer;
	bool wire_active;
	struct tp_scene_node *tp_tree;
	struct tp_scene_node *tp_content;
	/* Parent of first-level xdg popups, kept at the content origin (the
	 * window geometry), as wlroots puts popups under the xdg surface. */
	struct tp_scene_node *tp_popups;
	struct tp_scene_node *tp_border[4];
	struct tp_scene_node *tp_fill; /* empty content backdrop while app pending */
	struct tp_rect content_geom;
	/* Non-zero while waiting for the client to ack a size configure before
	 * app content is shown. Chrome (border + empty fill) may show sooner. */
	uint32_t await_configure;
	bool shown_once;	 /* chrome has been shown at least once */
	bool content_shown; /* app surface has been shown at matching size */
	bool announced;		/* window.open was sent, so window.close follows */
	struct tp_launch *launch; /* its program is still starting (launch.h) */
	struct tp_client *swallowed;	/* hidden tam-last this window replaced */
	struct tp_client *swallowed_by; /* child window replacing this tam-last */
	tp_tags_t tags;
	bool mapped;
	bool floating;
	bool fullscreen;
	bool pinned;
	bool scratchpad;
	bool scratchpad_visible;
	struct tp_rect geom;	   /* current placement */
	struct tp_rect float_geom; /* remembered floating placement */
	struct tp_listener map;
	struct tp_listener unmap;
	struct tp_listener commit;
	struct tp_listener destroy;
	struct tp_listener request_fullscreen;
	struct tp_listener request_maximize;
	struct tp_listener set_title;
	struct tp_listener set_app_id;
	struct tp_foreign_toplevel *foreign;
	struct tp_decoration *decoration;
};

void tp_clients_init(struct tp_server *s);
void tp_clients_finish(struct tp_server *s);

/* Resolve a mapped/created client from xdg_surface->data (wlr or tam). */
struct tp_client *tp_client_from_xdg_surface(struct tp_hw_xdg_surface *xs);

/* Accessors for the managed xdg toplevel. */
struct tp_hw_surface *tp_client_surface(const struct tp_client *c);
const char *tp_client_app_id(const struct tp_client *c);
const char *tp_client_title(const struct tp_client *c);
int tp_client_pid(const struct tp_client *c);
void tp_client_set_activated(struct tp_client *c, bool activated);

struct tp_client *tp_client_create_native(struct tp_server *, struct tp_wire_window *);
void tp_client_destroy_native(struct tp_client *);
void tp_client_native_commit(struct tp_client *);
void tp_client_native_configured(struct tp_client *, uint32_t serial);
struct tp_wire_surface *tp_client_wire_surface(const struct tp_client *);

/* Shared map/unmap pipelines called by xdg lifecycle handlers. */
void tp_client_apply_map(struct tp_client *c, struct tp_rect initial_geom,
						 bool default_floating, bool request_fullscreen);
void tp_client_apply_unmap(struct tp_client *c);
/* A frame for a program that is starting (launch.h): place it as a window,
 * without the keyboard. Then the program's window takes the client over, and
 * is told its size before it draws; when it maps, the frame becomes it. */
void tp_client_map_frame(struct tp_client *c);
void tp_client_take_window(struct tp_client *c, struct tp_wire_window *window);
void tp_client_drop_window(struct tp_client *c);
void tp_client_map_taken(struct tp_client *c, struct tp_rect initial_geom,
						 bool default_floating, bool request_fullscreen);

/* True when the window is mapped and its tags are in its monitor's view. */
bool tp_client_visible(const struct tp_client *c);
bool tp_client_visible_on(const struct tp_client *c, const struct tp_monitor *m);
void tp_client_present_on(struct tp_client *c, struct tp_monitor *m);

/* Move and resize the window. */
bool tp_client_create_scene(struct tp_client *c, struct tp_hw_surface *surface);
void tp_client_destroy_scene(struct tp_client *c);
void tp_client_place(struct tp_client *c, struct tp_rect box);
bool tp_client_has_scene(const struct tp_client *c);
bool tp_client_scene_is_enabled(const struct tp_client *c);
/* Frame callbacks for windows whose chrome shows while app content waits
 * for its size configure ack; called from the monitor's frame handler. */
void tp_client_frame_done_pending(struct tp_monitor *m,
	const struct timespec *when);
/* layer is an enum tp_layer from server.h. */
bool tp_client_on_layer(const struct tp_client *c, int layer);
bool tp_client_border_is_enabled(const struct tp_client *c, size_t edge);
void tp_client_border_color(const struct tp_client *c, size_t edge, float out[4]);
void tp_client_set_scene_enabled(struct tp_client *c, bool enabled);
void tp_client_raise_scene(struct tp_client *c);

#define TP_FLOAT_MIN_W 64
#define TP_FLOAT_MIN_H 64

void tp_client_close(struct tp_client *c);
struct tp_client *tp_client_by_id(struct tp_server *s, uint64_t id);
void tp_client_toggle_tags(struct tp_client *c, tp_tags_t mask);
void tp_client_set_tags(struct tp_client *c, tp_tags_t tags);
void tp_client_set_floating(struct tp_client *c, bool floating);
void tp_client_set_fullscreen(struct tp_client *c, bool fullscreen);
void tp_client_set_pinned(struct tp_client *c, bool pinned);
void tp_client_resize_exact(struct tp_client *c, int32_t w, int32_t h);
void tp_client_move_exact(struct tp_client *c, int32_t x, int32_t y);
void tp_client_center(struct tp_client *c);
void tp_client_raise(struct tp_client *c);
void tp_client_scratchpad_move(struct tp_client *c);
void tp_scratchpad_toggle(struct tp_server *s);
void tp_client_resize_floating(struct tp_client *c, enum tp_dir dir,
							   int32_t delta);

/* Move a window to another monitor, assigning that monitor's current view. */
void tp_client_set_monitor(struct tp_client *c, struct tp_monitor *m,
						   bool follow);

/*
 * Monitor membership. Every change of c->mon goes through
 * tp_client_attach, so a monitor's focus slots and layout trees never keep
 * a window that left (0.1.10). Callers then arrange and refocus as needed.
 */

/* Drop c from its monitor's focus slots and layout trees; c->mon stays. */
void tp_client_detach(struct tp_client *c);

/* Detach c, then put it on m (NULL: no monitor). tags == 0 keeps c->tags.
 * The floating place is left alone; see tp_client_carry_float. */
void tp_client_attach(struct tp_client *c, struct tp_monitor *m,
					  tp_tags_t tags);

/* Shift a window's floating place from usable area `from` to `to`,
 * keeping its offset and clamping it inside. Tiled windows keep a
 * floating place too, for Meta+V (B9). */
void tp_client_carry_float(struct tp_client *c, struct tp_rect from,
						   struct tp_rect to);

/* Forget the output a hot-plug displaced the window from. */
void tp_client_clear_home(struct tp_client *c);

/* The window and surface under a layout point, with surface-local
 * coordinates. Any output pointer may be NULL. */
struct tp_client *tp_client_at(struct tp_server *s, double x, double y,
							   struct tp_hw_surface **surface, double *sx,
							   double *sy);

#endif
