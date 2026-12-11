/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/security.h"
#include "tam-pane/server.h"
#include <stdlib.h>
#include <tam.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_security_context_v1.h>

static bool global_filter(const struct wl_client *client,
						  const struct wl_global *global, void *data) {
	struct tp_server *s = data;
	const struct wl_interface *iface = wl_global_get_interface(global);
	const char *name = iface ? iface->name : NULL;
	enum tp_global_class cls = tp_security_classify_global(name);

	if (cls == TP_GLOBAL_UNPRIVILEGED)
		return true;

	if (cls == TP_GLOBAL_UNKNOWN) {
		tam_log_warn("unclassified Wayland global '%s': treating as privileged",
					 name ? name : "(null)");
	}

	bool has_ctx =
		s->security_context_mgr &&
		wlr_security_context_manager_v1_lookup_client(s->security_context_mgr,
													  client) != NULL;
	uid_t peer_uid = (uid_t)-1;
	wl_client_get_credentials((struct wl_client *)client, NULL, &peer_uid,
							  NULL);
	if (!tp_security_allow_privileged(has_ctx, peer_uid, getuid()))
		return false;
	switch (tp_security_global_role(name ? name : "")) {
	case TP_GLOBAL_ROLE_LOCKER:
		return tp_security_allow_session_lock(s, client);
	case TP_GLOBAL_ROLE_CAPTURE:
		return tp_security_allow_capture(s, client);
	case TP_GLOBAL_ROLE_NONE:
		return true;
	}
	return false;
}

bool tp_security_allow_exclusive_overlay(const struct tp_server *s,
										 const struct wl_client *client) {
	if (!s || !client)
		return false;
	bool has_ctx =
		s->security_context_mgr &&
		wlr_security_context_manager_v1_lookup_client(s->security_context_mgr,
													  client) != NULL;
	uid_t peer_uid = (uid_t)-1;
	wl_client_get_credentials((struct wl_client *)client, NULL, &peer_uid,
							  NULL);
	return tp_security_allow_privileged(has_ctx, peer_uid, getuid());
}

static void on_locker_client_destroy(struct wl_listener *l, void *data) {
	struct tp_server *s = wl_container_of(l, s, locker_client_destroy);
	wl_list_remove(&s->locker_client_destroy.link);
	s->locker_client_destroy.notify = NULL;
	s->locker_client = NULL;
}

void tp_security_set_locker_client(struct tp_server *s,
								   struct wl_client *client) {
	if (!s || s->locker_client == client)
		return;
	if (s->locker_client_destroy.notify) {
		wl_list_remove(&s->locker_client_destroy.link);
		s->locker_client_destroy.notify = NULL;
	}
	s->locker_client = client;
	if (client) {
		s->locker_client_destroy.notify = on_locker_client_destroy;
		wl_client_add_destroy_listener(client, &s->locker_client_destroy);
	}
}

bool tp_security_allow_session_lock(const struct tp_server *s,
									const struct wl_client *client) {
	return s && client && s->locker_client == client;
}

struct tp_capture_client {
	struct wl_list link; /* tp_server.capture_clients */
	struct wl_client *client;
	struct wl_listener destroy;
};

static void on_capture_client_destroy(struct wl_listener *l, void *data) {
	struct tp_capture_client *cc = wl_container_of(l, cc, destroy);
	wl_list_remove(&cc->destroy.link);
	wl_list_remove(&cc->link);
	free(cc);
}

bool tp_security_add_capture_client(struct tp_server *s,
									struct wl_client *client) {
	if (!s || !client)
		return false;
	struct tp_capture_client *cc;
	wl_list_for_each(cc, &s->capture_clients, link) {
		if (cc->client == client)
			return true;
	}
	cc = calloc(1, sizeof(*cc));
	if (!cc)
		return false;
	cc->client = client;
	cc->destroy.notify = on_capture_client_destroy;
	wl_client_add_destroy_listener(client, &cc->destroy);
	wl_list_insert(&s->capture_clients, &cc->link);
	return true;
}

void tp_security_remove_capture_client(struct tp_server *s,
									   struct wl_client *client) {
	if (!s || !client)
		return;
	struct tp_capture_client *cc, *tmp;
	wl_list_for_each_safe(cc, tmp, &s->capture_clients, link) {
		if (cc->client == client) {
			wl_list_remove(&cc->destroy.link);
			wl_list_remove(&cc->link);
			free(cc);
			return;
		}
	}
}

bool tp_security_allow_capture(const struct tp_server *s,
							   const struct wl_client *client) {
	if (!s || !client)
		return false;
	const struct tp_capture_client *cc;
	wl_list_for_each(cc, &s->capture_clients, link) {
		if (cc->client == client)
			return true;
	}
	return false;
}

bool tp_security_init(struct tp_server *s) {
#ifdef TP_NATIVE_PRODUCTION
	(void)s;
	return true;
#else
	wl_list_init(&s->capture_clients);
	s->security_context_mgr =
		wlr_security_context_manager_v1_create(s->display);
	if (!s->security_context_mgr) {
		tam_log_error("cannot create wp_security_context_manager_v1");
		return false;
	}
	wl_display_set_global_filter(s->display, global_filter, s);
	return true;

#endif
}

void tp_security_finish(struct tp_server *s) {
	if (!s)
		return;
	tp_security_set_locker_client(s, NULL);
	if (s->capture_clients.next) {
		struct tp_capture_client *cc, *tmp;
		wl_list_for_each_safe(cc, tmp, &s->capture_clients, link) {
			wl_list_remove(&cc->destroy.link);
			wl_list_remove(&cc->link);
			free(cc);
		}
	}
}
