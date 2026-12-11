/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/desktop.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/seat.h"
#include "tam-pane/wire/surface.h"
#include "wire_shell_client.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include <errno.h>
#include <stdio.h>
#include <sys/socket.h>

struct window_watch {
	struct zwlr_foreign_toplevel_handle_v1 *handle, *parent;
	struct ext_foreign_toplevel_handle_v1 *ext;
	char title[64], app_id[64], identifier[33];
	unsigned state, done, closed, enters, leaves, parent_events;
};

struct tag_watch {
	struct ext_workspace_handle_v1 *handle;
	char id[32];
	unsigned tag, coordinate, caps, state, removed;
};

struct bar {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_output *outputs[2];
	struct wl_seat *seat;
	struct zwlr_foreign_toplevel_manager_v1 *foreign;
	struct ext_foreign_toplevel_list_v1 *ext;
	struct ext_workspace_manager_v1 *workspaces;
	struct ext_workspace_group_handle_v1 *group;
	uint32_t foreign_name, ext_name, workspace_name, output_name, seat_name, compositor_name;
	struct window_watch windows[8], list[8];
	struct tag_watch tags[9];
	unsigned windows_count, list_count, tag_count, workspace_done;
	unsigned group_enters, group_leaves, output_enters, output_leaves, group_removed;
	unsigned foreign_finished, ext_finished, workspace_finished;
};

static void title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *value) {
	struct window_watch *w = data;
	snprintf(w->title, sizeof(w->title), "%s", value);
}
static void app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *value) {
	struct window_watch *w = data;
	snprintf(w->app_id, sizeof(w->app_id), "%s", value);
}
static void enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	assert(o);
	++((struct window_watch *)data)->enters;
}
static void leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
	assert(o);
	++((struct window_watch *)data)->leaves;
}
static void state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *values) {
	struct window_watch *w = data;
	w->state = 0;
	uint32_t *value;
	wl_array_for_each(value, values) {
		assert(*value < 4);
		w->state |= 1u << *value;
	}
}
static void done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
	++((struct window_watch *)data)->done;
}
static void closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
	++((struct window_watch *)data)->closed;
}
static void parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h,
	struct zwlr_foreign_toplevel_handle_v1 *p) {
	struct window_watch *w = data;
	w->parent = p;
	++w->parent_events;
}
static const struct zwlr_foreign_toplevel_handle_v1_listener foreign_handle_events = {
	title, app_id, enter, leave, state, done, closed, parent,
};
static void foreign_window(void *data, struct zwlr_foreign_toplevel_manager_v1 *m,
	struct zwlr_foreign_toplevel_handle_v1 *h) {
	struct bar *b = data;
	assert(b->windows_count < 8);
	struct window_watch *w = &b->windows[b->windows_count++];
	w->handle = h;
	zwlr_foreign_toplevel_handle_v1_add_listener(h, &foreign_handle_events, w);
}
static void foreign_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m) {
	struct bar *b = data;
	b->foreign = NULL;
	++b->foreign_finished;
	zwlr_foreign_toplevel_manager_v1_destroy(m);
}
static const struct zwlr_foreign_toplevel_manager_v1_listener foreign_events = {
	foreign_window, foreign_finished,
};

static void ext_closed(void *data, struct ext_foreign_toplevel_handle_v1 *h) { closed(data, NULL); }
static void ext_done(void *data, struct ext_foreign_toplevel_handle_v1 *h) { done(data, NULL); }
static void ext_title(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	title(data, NULL, s);
}
static void ext_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	app_id(data, NULL, s);
}
static void ext_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) {
	struct window_watch *w = data;
	assert(*s && strlen(s) <= 32 && !w->identifier[0]);
	strcpy(w->identifier, s);
}
static const struct ext_foreign_toplevel_handle_v1_listener ext_handle_events = {
	ext_closed, ext_done, ext_title, ext_app_id, ext_identifier,
};
static void ext_window(void *data, struct ext_foreign_toplevel_list_v1 *m,
	struct ext_foreign_toplevel_handle_v1 *h) {
	struct bar *b = data;
	assert(b->list_count < 8);
	struct window_watch *w = &b->list[b->list_count++];
	w->ext = h;
	ext_foreign_toplevel_handle_v1_add_listener(h, &ext_handle_events, w);
}
static void ext_finished(void *data, struct ext_foreign_toplevel_list_v1 *m) {
	++((struct bar *)data)->ext_finished;
}
static const struct ext_foreign_toplevel_list_v1_listener ext_events = {ext_window, ext_finished};

static void tag_id(void *data, struct ext_workspace_handle_v1 *h, const char *s) {
	struct tag_watch *t = data;
	assert(!t->id[0] && strlen(s) < sizeof(t->id));
	strcpy(t->id, s);
}
static void tag_name(void *data, struct ext_workspace_handle_v1 *h, const char *s) {
	assert(strlen(s) == 1 && *s >= '1' && *s <= '9');
	((struct tag_watch *)data)->tag = *s - '0';
}
static void tag_coordinate(void *data, struct ext_workspace_handle_v1 *h, struct wl_array *a) {
	assert(a->size == sizeof(uint32_t));
	((struct tag_watch *)data)->coordinate = *(uint32_t *)a->data;
}
static void tag_state(void *data, struct ext_workspace_handle_v1 *h, uint32_t value) {
	((struct tag_watch *)data)->state = value;
}
static void tag_caps(void *data, struct ext_workspace_handle_v1 *h, uint32_t caps) {
	((struct tag_watch *)data)->caps = caps;
}
static void tag_removed(void *data, struct ext_workspace_handle_v1 *h) {
	++((struct tag_watch *)data)->removed;
}
static const struct ext_workspace_handle_v1_listener tag_events = {
	tag_id, tag_name, tag_coordinate, tag_state, tag_caps, tag_removed,
};

static void group_caps(void *data, struct ext_workspace_group_handle_v1 *g, uint32_t caps) {
	assert(!caps);
}
static void group_output_enter(void *data, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) {
	assert(o);
	++((struct bar *)data)->output_enters;
}
static void group_output_leave(void *data, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) {
	assert(o);
	++((struct bar *)data)->output_leaves;
}
static void group_enter(void *data, struct ext_workspace_group_handle_v1 *g,
	struct ext_workspace_handle_v1 *h) {
	assert(h && wl_proxy_get_user_data((struct wl_proxy *)h));
	++((struct bar *)data)->group_enters;
}
static void group_leave(void *data, struct ext_workspace_group_handle_v1 *g,
	struct ext_workspace_handle_v1 *h) {
	struct tag_watch *t = wl_proxy_get_user_data((struct wl_proxy *)h);
	assert(t && !t->removed);
	++((struct bar *)data)->group_leaves;
}
static void group_removed(void *data, struct ext_workspace_group_handle_v1 *g) {
	struct bar *b = data;
	assert(b->group_leaves == 9);
	++b->group_removed;
}
static const struct ext_workspace_group_handle_v1_listener group_events = {
	group_caps, group_output_enter, group_output_leave, group_enter, group_leave, group_removed,
};
static void group(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_group_handle_v1 *g) {
	struct bar *b = data;
	assert(!b->group);
	b->group = g;
	ext_workspace_group_handle_v1_add_listener(g, &group_events, b);
}
static void workspace(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_handle_v1 *h) {
	struct bar *b = data;
	assert(b->tag_count < 9);
	struct tag_watch *t = &b->tags[b->tag_count++];
	t->handle = h;
	ext_workspace_handle_v1_add_listener(h, &tag_events, t);
}
static void workspace_done(void *data, struct ext_workspace_manager_v1 *m) {
	++((struct bar *)data)->workspace_done;
}
static void workspace_finished(void *data, struct ext_workspace_manager_v1 *m) {
	struct bar *b = data;
	b->workspaces = NULL;
	++b->workspace_finished;
	ext_workspace_manager_v1_destroy(m);
}
static const struct ext_workspace_manager_v1_listener workspace_events = {
	group, workspace, workspace_done, workspace_finished,
};

static void bar_global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct bar *b = data;
	if (!strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name))
		b->foreign_name = name;
	else if (!strcmp(interface, ext_foreign_toplevel_list_v1_interface.name))
		b->ext_name = name;
	else if (!strcmp(interface, ext_workspace_manager_v1_interface.name))
		b->workspace_name = name;
	else if (!strcmp(interface, "wl_output"))
		b->output_name = name;
	else if (!strcmp(interface, "wl_seat"))
		b->seat_name = name;
	else if (!strcmp(interface, "wl_compositor"))
		b->compositor_name = name;
}
static void global_removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener bar_globals = {bar_global, global_removed};

static void connect_bar(struct bar *b, int fd) {
	b->display = wl_display_connect_to_fd(fd);
	assert(b->display);
	b->registry = wl_display_get_registry(b->display);
	wl_registry_add_listener(b->registry, &bar_globals, b);
}

static void bind_bar(struct bar *b, unsigned version) {
	assert(b->foreign_name && b->ext_name && b->workspace_name);
	b->foreign = wl_registry_bind(b->registry, b->foreign_name,
		&zwlr_foreign_toplevel_manager_v1_interface, version);
	zwlr_foreign_toplevel_manager_v1_add_listener(b->foreign, &foreign_events, b);
	b->ext = wl_registry_bind(b->registry, b->ext_name, &ext_foreign_toplevel_list_v1_interface, 1);
	ext_foreign_toplevel_list_v1_add_listener(b->ext, &ext_events, b);
	b->workspaces = wl_registry_bind(b->registry, b->workspace_name, &ext_workspace_manager_v1_interface, 1);
	ext_workspace_manager_v1_add_listener(b->workspaces, &workspace_events, b);
}

static void destroy_bar_objects(struct bar *b) {
	for (unsigned i = 0; i < b->windows_count; ++i)
		zwlr_foreign_toplevel_handle_v1_destroy(b->windows[i].handle);
	for (unsigned i = 0; i < b->list_count; ++i)
		ext_foreign_toplevel_handle_v1_destroy(b->list[i].ext);
	for (unsigned i = 0; i < b->tag_count; ++i)
		ext_workspace_handle_v1_destroy(b->tags[i].handle);
	if (b->group)
		ext_workspace_group_handle_v1_destroy(b->group);
	if (b->foreign)
		zwlr_foreign_toplevel_manager_v1_destroy(b->foreign);
	if (b->ext)
		ext_foreign_toplevel_list_v1_destroy(b->ext);
	if (b->workspaces)
		ext_workspace_manager_v1_destroy(b->workspaces);
	if (b->seat)
		wl_seat_release(b->seat);
	for (unsigned i = 0; i < 2; ++i)
		if (b->outputs[i])
			wl_output_release(b->outputs[i]);
}

static void disconnect_bar(struct bar *b) {
	destroy_bar_objects(b);
	wl_registry_destroy(b->registry);
	wl_display_disconnect(b->display);
}

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_output *output;
	struct tp_wire_window *window;
	struct shell_client app;
	struct shell_window top;
	struct wl_buffer *buffer;
#ifndef BENCH_DESKTOP
	unsigned actions[3], commits;
#endif
};

static const struct tp_wire_output_state mode = {
	.name = "left", .description = "Left", .make = "test", .model = "test",
	.width = 128, .height = 96, .logical_width = 128, .logical_height = 96, .scale = 1,
};

static void pump_native(struct fixture *f, struct wl_display *display) {
	assert(wl_display_flush(display) >= 0);
	for (unsigned i = 0; i < 3; ++i)
		assert(tam_loop_iterate(f->loop, 0) == 0);
	assert(read_peer(display) >= 0);
}

static void initial(struct tp_wire_window *w, void *data) {
	((struct fixture *)data)->window = w;
}

static void app_global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	shell_global(data, r, name, interface, version);
}
static const struct wl_registry_listener app_globals = {app_global, global_removed};

static int adopt(struct fixture *f) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], 0));
	return fd[1];
}

static void map_top(struct fixture *f, struct shell_window *w) {
	wl_surface_commit(w->surface);
	pump_native(f, f->app.peer.display);
	assert(w->serial);
	xdg_surface_ack_configure(w->xdg, w->serial);
	wl_surface_attach(w->surface, f->buffer, 0, 0);
	wl_surface_commit(w->surface);
	pump_native(f, f->app.peer.display);
}

static void setup(struct fixture *f, const struct tp_wire_desktop_options *options) {
	f->loop = tam_loop_new();
	f->display = tp_wire_display_create(f->loop);
	assert(f->display && tp_wire_surface_enable(f->display, NULL));
	assert(tp_wire_seat_enable(f->display, &(struct tp_wire_seat_options){.name = "seat0"}));
	assert(tp_wire_shell_enable(f->display, &(struct tp_wire_shell_options){.initial = initial, .data = f}));
	assert(tp_wire_desktop_enable(f->display, options));
	f->output = tp_wire_output_create(f->display, &mode);
	assert(f->output && tp_wire_desktop_tags(f->output, 1));
	f->app.version = f->app.peer.version = 7;
	f->app.peer.display = wl_display_connect_to_fd(adopt(f));
	f->app.peer.registry = wl_display_get_registry(f->app.peer.display);
	wl_registry_add_listener(f->app.peer.registry, &app_globals, &f->app);
	pump_native(f, f->app.peer.display);
	pump_native(f, f->app.peer.display);
	shell_toplevel_make(&f->app, &f->top);
	xdg_toplevel_set_title(f->top.toplevel, "one");
	xdg_toplevel_set_app_id(f->top.toplevel, "example");
	f->buffer = shell_buffer(&f->app);
	map_top(f, &f->top);
	assert(tp_wire_desktop_window_state(f->window, f->output, true, true));
}

static void finish(struct fixture *f) {
	shell_toplevel_destroy(&f->top);
	wl_buffer_destroy(f->buffer);
	wl_shm_destroy(f->app.shm);
	xdg_wm_base_destroy(f->app.wm);
	wl_seat_release(f->app.peer.seat);
	wl_compositor_destroy(f->app.peer.compositor);
	wl_registry_destroy(f->app.peer.registry);
	wl_display_disconnect(f->app.peer.display);
	tp_wire_display_destroy(f->display);
	tam_loop_free(f->loop);
}

#ifndef BENCH_DESKTOP
static void action(struct tp_wire_window *w, enum tp_wire_desktop_action action,
	struct tp_wire_output *o, bool enabled, void *data) {
	struct fixture *f = data;
	++f->actions[action];
	if (action == TP_WIRE_DESKTOP_FULLSCREEN)
		assert(o == f->output && enabled);
	if (action == TP_WIRE_DESKTOP_CLOSE)
		tp_wire_window_close(w);
}

static void commit(const struct tp_wire_workspace_request *requests, size_t n, void *data) {
	struct fixture *f = data;
	assert(n == 2 && requests[0].output == f->output && requests[1].output == f->output);
	assert(requests[0].tag == 1 && !requests[0].activate);
	assert(requests[1].tag == 2 && requests[1].activate);
	++f->commits;
	assert(tp_wire_desktop_tags(f->output, 0));
	assert(tp_wire_desktop_tags(f->output, 2));
}

static void ready_bar(struct fixture *f, struct bar *b, unsigned version) {
	connect_bar(b, adopt(f));
	pump_native(f, b->display);
	bind_bar(b, version);
	pump_native(f, b->display);
	assert(b->windows_count == 1 && b->list_count == 1);
	assert(b->windows[0].done == 1 && b->list[0].done == 1);
	assert(b->tag_count == 9 && b->group_enters == 9 && b->workspace_done == 1);
}

int main(void) {
	struct fixture f = {0};
	struct bar first = {0}, legacy = {0};
	setup(&f, &(struct tp_wire_desktop_options){
		.data = &f, .window_request = action, .workspace_commit = commit});
	ready_bar(&f, &first, 3);
	ready_bar(&f, &legacy, 1);
	assert(first.windows[0].state == 12 && legacy.windows[0].state == 4);
	assert(!legacy.windows[0].parent_events);
	assert(!strcmp(first.list[0].identifier, legacy.list[0].identifier));
	assert(!strcmp(first.windows[0].title, "one") && !strcmp(first.list[0].app_id, "example"));
	for (unsigned i = 0; i < 9; ++i) {
		assert(first.tags[i].coordinate == i && first.tags[i].tag == i + 1);
		assert(first.tags[i].caps == 3 && first.tags[i].state == (i == 0));
	}
	for (unsigned i = 0; i < 2; ++i)
		first.outputs[i] = wl_registry_bind(first.registry, first.output_name, &wl_output_interface, 4);
	first.seat = wl_registry_bind(first.registry, first.seat_name, &wl_seat_interface, 7);
	pump_native(&f, first.display);
	assert(first.windows[0].enters == 2 && first.output_enters == 2);

	unsigned initial_done = first.windows[0].done;
	xdg_toplevel_set_title(f.top.toplevel, "two");
	xdg_toplevel_set_title(f.top.toplevel, "two");
	pump_native(&f, f.app.peer.display);
	pump_native(&f, first.display);
	assert(first.windows[0].done == initial_done + 1 && !strcmp(first.windows[0].title, "two"));

	zwlr_foreign_toplevel_handle_v1_activate(first.windows[0].handle, first.seat);
	zwlr_foreign_toplevel_handle_v1_set_fullscreen(first.windows[0].handle, first.outputs[0]);
	zwlr_foreign_toplevel_handle_v1_close(first.windows[0].handle);
	pump_native(&f, first.display);
	pump_native(&f, f.app.peer.display);
	assert(f.actions[0] == 1 && f.actions[1] == 1 && f.actions[2] == 1 && f.top.closed == 1);

	ext_workspace_handle_v1_deactivate(first.tags[0].handle);
	ext_workspace_handle_v1_activate(first.tags[1].handle);
	ext_workspace_manager_v1_commit(legacy.workspaces);
	pump_native(&f, first.display);
	pump_native(&f, legacy.display);
	assert(f.commits == 0);
	tp_wire_shell_locked(f.display, true);
	zwlr_foreign_toplevel_handle_v1_close(first.windows[0].handle);
	pump_native(&f, first.display);
	tp_wire_shell_locked(f.display, false);
	ext_workspace_manager_v1_commit(first.workspaces);
	pump_native(&f, first.display);
	assert(!f.commits && f.actions[2] == 1);

	unsigned batches = first.workspace_done;
	ext_workspace_handle_v1_deactivate(first.tags[0].handle);
	ext_workspace_handle_v1_activate(first.tags[1].handle);
	ext_workspace_manager_v1_commit(first.workspaces);
	pump_native(&f, first.display);
	assert(f.commits == 1 && first.workspace_done == batches + 1);
	assert(!first.tags[0].state && first.tags[1].state);

	struct shell_window child = {0};
	shell_toplevel_make(&f.app, &child);
	xdg_toplevel_set_parent(child.toplevel, f.top.toplevel);
	map_top(&f, &child);
	pump_native(&f, first.display);
	assert(first.windows_count == 2 && first.windows[1].parent == first.windows[0].handle);
	struct bar duplicate = {
		.display = first.display, .registry = first.registry, .foreign_name = first.foreign_name,
		.ext_name = first.ext_name, .workspace_name = first.workspace_name,
	};
	bind_bar(&duplicate, 3);
	pump_native(&f, first.display);
	assert(duplicate.windows_count == 2 && duplicate.list_count == 2);
	assert(duplicate.windows[0].parent == duplicate.windows[1].handle);
	assert(!strcmp(duplicate.list[1].identifier, first.list[0].identifier));
	zwlr_foreign_toplevel_manager_v1_stop(duplicate.foreign);
	ext_workspace_manager_v1_stop(duplicate.workspaces);
	pump_native(&f, first.display);
	destroy_bar_objects(&duplicate);

	ext_workspace_handle_v1_activate(first.tags[0].handle);
	pump_native(&f, first.display);
	tp_wire_output_remove(f.output);
	ext_workspace_manager_v1_commit(first.workspaces);
	pump_native(&f, first.display);
	assert(f.commits == 1 && first.output_leaves == 2 && first.windows[0].leaves == 2);
	assert(first.group_removed == 1 && first.tags[8].removed == 1);

	wl_surface_attach(f.top.surface, NULL, 0, 0);
	wl_surface_commit(f.top.surface);
	pump_native(&f, f.app.peer.display);
	pump_native(&f, first.display);
	assert(first.windows[0].closed == 1 && first.list[0].closed == 1 && !first.windows[1].parent);
	map_top(&f, &f.top);
	pump_native(&f, first.display);
	assert(first.list_count == 3 && strcmp(first.list[2].identifier, first.list[0].identifier));
	zwlr_foreign_toplevel_handle_v1_close(first.windows[0].handle);
	zwlr_foreign_toplevel_manager_v1_stop(first.foreign);
	ext_foreign_toplevel_list_v1_stop(first.ext);
	ext_workspace_manager_v1_stop(first.workspaces);
	pump_native(&f, first.display);
	assert(f.actions[2] == 1 && first.foreign_finished && first.ext_finished && first.workspace_finished);
	shell_toplevel_destroy(&child);
	pump_native(&f, f.app.peer.display);
	pump_native(&f, first.display);
	assert(first.windows[1].closed == 1 && first.list[1].closed == 1);

	struct wl_compositor *compositor = wl_registry_bind(legacy.registry,
		legacy.compositor_name, &wl_compositor_interface, 6);
	struct wl_surface *rectangle = wl_compositor_create_surface(compositor);
	/* The first handle is closed. The remapped top owns the newest one. */
	pump_native(&f, legacy.display);
	assert(legacy.windows_count == 3);
	zwlr_foreign_toplevel_handle_v1_set_rectangle(legacy.windows[2].handle,
		rectangle, 0, 0, -1, 10);
	assert(wl_display_flush(legacy.display) >= 0);
	for (unsigned i = 0; i < 3; ++i)
		assert(tam_loop_iterate(f.loop, 0) == 0);
	assert(read_peer(legacy.display) < 0 && wl_display_get_error(legacy.display) == EPROTO);
	const struct wl_interface *error_iface = NULL;
	assert(wl_display_get_protocol_error(legacy.display, &error_iface, NULL) == 0 &&
		error_iface == &zwlr_foreign_toplevel_handle_v1_interface);
	wl_surface_destroy(rectangle);
	wl_compositor_destroy(compositor);
	disconnect_bar(&legacy);
	disconnect_bar(&first);
	finish(&f);
	puts("native desktop shell interop passed");
}
#endif
