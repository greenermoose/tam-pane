/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/xdg_activation.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/visuals.h"
#include "tam-pane/workspace.h"
#include <tam.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_shell.h>

static void on_request_activate(struct wl_listener *l, void *data) {
	struct tp_server *s = wl_container_of(l, s, request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *ev = data;
	if (!s || s->locked || s->stopping || !ev || !ev->surface)
		return;
	/* B33: wlroots checks the serial only when the token names a seat, so a
	 * seatless token is always "valid". Only a token made from a real
	 * input event on our seat may move focus; others could steal focus
	 * while the user types elsewhere. */
	if (!ev->token || ev->token->seat != s->seat) {
		tam_log_info("xdg-activation: ignoring token without an input "
					 "event (app %s)",
					 ev->token && ev->token->app_id ? ev->token->app_id : "?");
		return;
	}

	struct wlr_xdg_surface *xs =
		wlr_xdg_surface_try_from_wlr_surface(ev->surface);
	if (!xs || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL)
		return;
	struct tp_client *c = tp_client_from_xdg_surface(xs);
	if (!c || !c->mapped)
		return;

	if (tp_desktop_reveal(c))
		tp_focus(s, c);
}

bool tp_xdg_activation_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	s->xdg_activation = wlr_xdg_activation_v1_create(s->display);
	if (!s->xdg_activation) {
		tam_log_error("cannot create xdg_activation_v1");
		return false;
	}
	s->request_activate.notify = on_request_activate;
	wl_signal_add(&s->xdg_activation->events.request_activate,
				  &s->request_activate);
	return true;

#endif
}

void tp_xdg_activation_finish(struct tp_server *s) {
	if (!s)
		return;
	if (s->request_activate.notify) {
		wl_list_remove(&s->request_activate.link);
		s->request_activate.notify = NULL;
	}
}
