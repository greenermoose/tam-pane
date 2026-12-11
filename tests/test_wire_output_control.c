/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "tam-pane/wire/output_control.h"
#include <assert.h>
#include <poll.h>
#include <string.h>
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include "wlr-output-power-management-unstable-v1-client-protocol.h"
#include "wlr-gamma-control-unstable-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

struct mode {
	struct zwlr_output_mode_v1 *proxy;
	int width;
	bool finished;
};

struct head {
	struct zwlr_output_head_v1 *proxy;
	struct zwlr_output_mode_v1 *current;
	struct mode modes[8];
	size_t count;
	int enabled, x, scale;
	unsigned make, adaptive, positions;
	char name[32];
	bool finished;
};

struct client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct zwlr_output_manager_v1 *manager;
	struct zwlr_output_power_manager_v1 *power;
	struct zwlr_gamma_control_manager_v1 *gamma;
	struct wl_output *output;
	unsigned version, dones, finished;
	struct head heads[8];
	size_t count;
	uint32_t serial;
};

struct fixture {
	tam_loop_t *loop;
	struct tp_wire_display *display;
	struct tp_wire_output_head specs[3];
	unsigned tested, applied, power, gamma, restored;
	uint16_t last;
	bool reject, reject_power;
	int32_t x;
};

static void mode_size(void *data, struct zwlr_output_mode_v1 *mode, int32_t w, int32_t h) {
	((struct mode *)data)->width = w;
}
static void mode_refresh(void *data, struct zwlr_output_mode_v1 *mode, int32_t refresh) {}
static void mode_preferred(void *data, struct zwlr_output_mode_v1 *mode) {}
static void mode_finished(void *data, struct zwlr_output_mode_v1 *mode) {
	((struct mode *)data)->finished = true;
}
static const struct zwlr_output_mode_v1_listener mode_events = {
	mode_size, mode_refresh, mode_preferred, mode_finished,
};

static void head_name(void *data, struct zwlr_output_head_v1 *head, const char *name) {
	snprintf(((struct head *)data)->name, sizeof(((struct head *)data)->name), "%s", name);
}
static void head_description(void *data, struct zwlr_output_head_v1 *head, const char *desc) {}
static void head_physical(void *data, struct zwlr_output_head_v1 *head, int32_t w, int32_t h) {}
static void head_mode(void *data, struct zwlr_output_head_v1 *head, struct zwlr_output_mode_v1 *mode) {
	struct head *h = data;
	assert(h->count < sizeof(h->modes) / sizeof(h->modes[0]));
	struct mode *m = &h->modes[h->count++];
	m->proxy = mode;
	zwlr_output_mode_v1_add_listener(mode, &mode_events, m);
}
static void head_enabled(void *data, struct zwlr_output_head_v1 *head, int32_t enabled) {
	((struct head *)data)->enabled = enabled;
}
static void head_current(void *data, struct zwlr_output_head_v1 *head, struct zwlr_output_mode_v1 *mode) {
	((struct head *)data)->current = mode;
}
static void head_position(void *data, struct zwlr_output_head_v1 *head, int32_t x, int32_t y) {
	struct head *h = data;
	h->x = x;
	++h->positions;
}
static void head_transform(void *data, struct zwlr_output_head_v1 *head, int32_t transform) {}
static void head_scale(void *data, struct zwlr_output_head_v1 *head, wl_fixed_t scale) {
	((struct head *)data)->scale = scale;
}
static void head_finished(void *data, struct zwlr_output_head_v1 *head) {
	((struct head *)data)->finished = true;
}
static void head_make(void *data, struct zwlr_output_head_v1 *head, const char *make) {
	++((struct head *)data)->make;
}
static void head_model(void *data, struct zwlr_output_head_v1 *head, const char *model) {}
static void head_serial(void *data, struct zwlr_output_head_v1 *head, const char *serial) {}
static void head_adaptive(void *data, struct zwlr_output_head_v1 *head, uint32_t adaptive) {
	++((struct head *)data)->adaptive;
}
static const struct zwlr_output_head_v1_listener head_events = {
	head_name, head_description, head_physical, head_mode, head_enabled, head_current,
	head_position, head_transform, head_scale, head_finished, head_make, head_model,
	head_serial, head_adaptive,
};

static void manager_head(void *data, struct zwlr_output_manager_v1 *manager,
	struct zwlr_output_head_v1 *head) {
	struct client *c = data;
	assert(c->count < sizeof(c->heads) / sizeof(c->heads[0]));
	struct head *h = &c->heads[c->count++];
	h->proxy = head;
	zwlr_output_head_v1_add_listener(head, &head_events, h);
}
static void manager_done(void *data, struct zwlr_output_manager_v1 *manager, uint32_t serial) {
	struct client *c = data;
	c->serial = serial;
	++c->dones;
}
static void manager_finished(void *data, struct zwlr_output_manager_v1 *manager) {
	++((struct client *)data)->finished;
}
static const struct zwlr_output_manager_v1_listener manager_events = {
	manager_head, manager_done, manager_finished,
};

static void registry_global(void *data, struct wl_registry *r, uint32_t name,
	const char *interface, uint32_t version) {
	struct client *c = data;
	if (!strcmp(interface, "zwlr_output_manager_v1")) {
		assert(c->version <= version);
		c->manager = wl_registry_bind(r, name, &zwlr_output_manager_v1_interface, c->version);
		zwlr_output_manager_v1_add_listener(c->manager, &manager_events, c);
	} else if (!strcmp(interface, "zwlr_output_power_manager_v1"))
		c->power = wl_registry_bind(r, name, &zwlr_output_power_manager_v1_interface, 1);
	else if (!strcmp(interface, "zwlr_gamma_control_manager_v1"))
		c->gamma = wl_registry_bind(r, name, &zwlr_gamma_control_manager_v1_interface, 1);
	else if (!strcmp(interface, "wl_output") && !c->output)
		c->output = wl_registry_bind(r, name, &wl_output_interface, 1);
}
static void registry_removed(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_events = {registry_global, registry_removed};

static void client_init(struct client *c, int fd, unsigned version) {
	c->version = version;
	c->display = wl_display_connect_to_fd(fd);
	assert(c->display);
	c->registry = wl_display_get_registry(c->display);
	wl_registry_add_listener(c->registry, &registry_events, c);
}

static void client_close(struct client *c) {
	for (size_t i = 0; i < c->count; ++i) {
		struct head *h = &c->heads[i];
		for (size_t j = 0; j < h->count; ++j)
			if (h->modes[j].proxy)
				wl_proxy_destroy((struct wl_proxy *)h->modes[j].proxy);
		if (h->proxy)
			wl_proxy_destroy((struct wl_proxy *)h->proxy);
	}
	void *proxies[] = {c->manager, c->power, c->gamma, c->output, c->registry};
	for (size_t i = 0; i < sizeof(proxies) / sizeof(proxies[0]); ++i)
		if (proxies[i])
			wl_proxy_destroy(proxies[i]);
	wl_display_disconnect(c->display);
}

static int read_peer(struct wl_display *display) {
	struct pollfd fd = {.fd = wl_display_get_fd(display), .events = POLLIN};
	int ready = poll(&fd, 1, 0);
	assert(ready >= 0);
	return ready ? wl_display_dispatch(display) : wl_display_dispatch_pending(display);
}

static void sync_done(void *data, struct wl_callback *callback, uint32_t serial) {
	*(bool *)data = true;
	wl_callback_destroy(callback);
}
static const struct wl_callback_listener sync_listener = {.done = sync_done};

static void pump(struct fixture *f, struct client *c) {
	assert(wl_display_flush(c->display) >= 0);
	assert(tam_loop_iterate(f->loop, 0) == 0);
	assert(read_peer(c->display) >= 0);
}

static void roundtrip(struct fixture *f, struct client *c) {
	bool done = false;
	wl_callback_add_listener(wl_display_sync(c->display), &sync_listener, &done);
	for (int i = 0; i < 64 && !done; ++i)
		pump(f, c);
	assert(done);
}

static void connect_client(struct fixture *f, struct client *c, unsigned version) {
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f->display, fd[0], 0));
	client_init(c, fd[1], version);
	roundtrip(f, c);
	roundtrip(f, c);
	assert(c->manager && c->power && c->gamma && c->output && c->dones == 1);
}

static bool configure(const struct tp_wire_output_config *states, size_t count,
	bool test, void *data) {
	struct fixture *f = data;
	if (test)
		++f->tested;
	else
		++f->applied;
	if (f->reject)
		return false;
	if (!test && count)
		f->x = states[0].x;
	return true;
}

static bool set_power(struct tp_wire_output *out, bool enabled, void *data) {
	struct fixture *f = data;
	++f->power;
	return !f->reject_power;
}

static bool set_gamma(struct tp_wire_output *out, const uint16_t *values,
	uint32_t size, void *data) {
	struct fixture *f = data;
	assert(size == 4);
	if (values) {
		++f->gamma;
		f->last = values[0];
	} else
		++f->restored;
	return true;
}

static void fixture_init(struct fixture *f, size_t count) {
	static const struct tp_wire_output_mode modes[] = {
		{1, 1920, 1080, 60000, true}, {2, 1280, 720, 60000, false},
	};
	f->loop = tam_loop_new();
	assert(f->loop);
	f->display = tp_wire_display_create(f->loop);
	assert(f->display);
	assert(tp_wire_output_control_init(f->display, &(struct tp_wire_output_control_options){
		.configure = configure, .set_power = set_power, .set_gamma = set_gamma, .data = f,
	}));
	for (size_t i = 0; i < count; ++i) {
		char name[32];
		snprintf(name, sizeof(name), "HEAD-%zu", i);
		struct tp_wire_output *out = tp_wire_output_create(f->display,
			&(struct tp_wire_output_state){.name = name, .description = "Example",
				.make = "Example", .model = "Display", .width = 1920, .height = 1080,
				.refresh_mhz = 60000, .scale = 1, .logical_width = 1920, .logical_height = 1080});
		assert(out);
		f->specs[i] = (struct tp_wire_output_head){.config = {
				.output = out, .mode = modes[0], .enabled = true, .scale = 256,
			}, .modes = modes, .mode_count = 2, .power_supported = true,
			.powered = true, .gamma_size = 4};
	}
	assert(tp_wire_output_control_publish(f->display, f->specs, count));
}

static void fixture_close(struct fixture *f) {
	tp_wire_display_destroy(f->display);
	tam_loop_free(f->loop);
}

static void config_succeeded(void *data, struct zwlr_output_configuration_v1 *c) {
	*(int *)data = 1;
}
static void config_failed(void *data, struct zwlr_output_configuration_v1 *c) {
	*(int *)data = 2;
}
static void config_cancelled(void *data, struct zwlr_output_configuration_v1 *c) {
	*(int *)data = 3;
}
static const struct zwlr_output_configuration_v1_listener config_events = {
	config_succeeded, config_failed, config_cancelled,
};

static int submit(struct fixture *f, struct client *c, uint32_t serial, bool test) {
	int result = 0;
	struct zwlr_output_configuration_v1 *cfg =
		zwlr_output_manager_v1_create_configuration(c->manager, serial);
	zwlr_output_configuration_v1_add_listener(cfg, &config_events, &result);
	struct zwlr_output_configuration_head_v1 *head =
		zwlr_output_configuration_v1_enable_head(cfg, c->heads[0].proxy);
	zwlr_output_configuration_head_v1_set_mode(head, c->heads[0].modes[0].proxy);
	zwlr_output_configuration_head_v1_set_position(head, 70, 0);
	zwlr_output_configuration_head_v1_set_scale(head, 320);
	if (c->version == 4)
		zwlr_output_configuration_head_v1_set_adaptive_sync(head, 1);
	if (test)
		zwlr_output_configuration_v1_test(cfg);
	else
		zwlr_output_configuration_v1_apply(cfg);
	roundtrip(f, c);
	zwlr_output_configuration_head_v1_destroy(head);
	zwlr_output_configuration_v1_destroy(cfg);
	roundtrip(f, c);
	return result;
}

struct trace { unsigned count, value, failed; };
static void power_mode(void *data, struct zwlr_output_power_v1 *ctrl, uint32_t mode) {
	struct trace *t = data;
	t->value = mode;
	++t->count;
}
static void power_failed(void *data, struct zwlr_output_power_v1 *ctrl) {
	++((struct trace *)data)->failed;
}
static const struct zwlr_output_power_v1_listener power_events = {power_mode, power_failed};
static void gamma_size(void *data, struct zwlr_gamma_control_v1 *ctrl, uint32_t size) {
	((struct trace *)data)->value = size;
}
static void gamma_failed(void *data, struct zwlr_gamma_control_v1 *ctrl) {
	++((struct trace *)data)->failed;
}
static const struct zwlr_gamma_control_v1_listener gamma_events = {gamma_size, gamma_failed};

static void send_ramp(struct zwlr_gamma_control_v1 *gamma, uint16_t value, size_t bytes) {
	uint16_t table[13] = {value};
	assert(bytes <= sizeof(table));
	int fd = memfd_create("gamma-test", MFD_CLOEXEC);
	assert(fd >= 0 && write(fd, table, bytes) == (ssize_t)bytes);
	zwlr_gamma_control_v1_set_gamma(gamma, fd);
	close(fd);
}

static void test_controls(void) {
	struct fixture f = {0};
	fixture_init(&f, 1);
	struct client c = {0}, other = {0};
	connect_client(&f, &c, 4);
	connect_client(&f, &other, 4);
	struct trace power = {0}, duplicate = {0}, gamma = {0}, gamma_duplicate = {0};
	struct zwlr_output_power_v1 *p = zwlr_output_power_manager_v1_get_output_power(c.power, c.output);
	struct zwlr_gamma_control_v1 *g = zwlr_gamma_control_manager_v1_get_gamma_control(c.gamma, c.output);
	zwlr_output_power_v1_add_listener(p, &power_events, &power);
	zwlr_gamma_control_v1_add_listener(g, &gamma_events, &gamma);
	roundtrip(&f, &c);
	assert(power.count == 1 && power.value == 1 && gamma.value == 4);
	struct zwlr_output_power_v1 *p2 =
		zwlr_output_power_manager_v1_get_output_power(other.power, other.output);
	struct zwlr_gamma_control_v1 *g2 =
		zwlr_gamma_control_manager_v1_get_gamma_control(other.gamma, other.output);
	zwlr_output_power_v1_add_listener(p2, &power_events, &duplicate);
	zwlr_gamma_control_v1_add_listener(g2, &gamma_events, &gamma_duplicate);
	roundtrip(&f, &other);
	assert(duplicate.failed == 1 && gamma_duplicate.failed == 1);
	zwlr_output_power_v1_set_mode(p, 0);
	roundtrip(&f, &c);
	assert(f.power == 1 && power.count == 2 && power.value == 0);
	assert(c.heads[0].enabled && c.dones == 1);
	tp_wire_output_power_changed(f.specs[0].config.output, true);
	roundtrip(&f, &c);
	assert(power.count == 3 && power.value == 1);
	f.reject_power = true;
	zwlr_output_power_v1_set_mode(p, 0);
	roundtrip(&f, &c);
	assert(power.failed == 1 && power.count == 3);

	send_ramp(g, 2, 24);
	send_ramp(g, 7, 24);
	assert(wl_display_flush(c.display) >= 0);
	for (int i = 0; i < 30 && f.gamma != 2; ++i)
		assert(tam_loop_iterate(f.loop, 50) == 0);
	assert(f.gamma == 2 && f.last == 7);
	send_ramp(g, 12, 24);
	zwlr_gamma_control_v1_destroy(g);
	roundtrip(&f, &c);
	assert(f.restored == 1 && f.gamma == 2);
	struct client retiring = {0};
	connect_client(&f, &retiring, 4);
	g = zwlr_gamma_control_manager_v1_get_gamma_control(retiring.gamma, retiring.output);
	roundtrip(&f, &retiring);
	send_ramp(g, 22, 24);
	assert(wl_display_flush(retiring.display) >= 0);
	assert(tam_loop_iterate(f.loop, 0) == 0);
	wl_proxy_destroy((struct wl_proxy *)g);
	client_close(&retiring);
	roundtrip(&f, &c);
	zwlr_output_power_v1_destroy(p);
	zwlr_output_power_v1_destroy(p2);
	zwlr_gamma_control_v1_destroy(g2);
	p = zwlr_output_power_manager_v1_get_output_power(c.power, c.output);
	g = zwlr_gamma_control_manager_v1_get_gamma_control(c.gamma, c.output);
	zwlr_output_power_v1_add_listener(p, &power_events, &power);
	zwlr_gamma_control_v1_add_listener(g, &gamma_events, &gamma);
	roundtrip(&f, &c);
	tp_wire_output_remove(f.specs[0].config.output);
	roundtrip(&f, &c);
	assert(gamma.failed == 1 && power.failed == 2 && c.heads[0].finished && c.dones == 2);
	zwlr_output_power_v1_destroy(p);
	zwlr_gamma_control_v1_destroy(g);
	client_close(&other);
	client_close(&c);
	fixture_close(&f);
}

static void test_versions(void) {
	for (unsigned version = 1; version <= 4; ++version) {
		struct fixture f = {0};
		struct client c = {0};
		fixture_init(&f, 1);
		connect_client(&f, &c, version);
		struct head *h = &c.heads[0];
		assert(c.count == 1 && h->count == 2 && h->scale == 256 && h->enabled);
		assert(h->make == (version >= 2) && h->adaptive == (version >= 4));
		uint32_t serial = c.serial;
		assert(tp_wire_output_control_publish(f.display, f.specs, 1));
		roundtrip(&f, &c);
		assert(c.serial == serial && c.dones == 1);
		assert(submit(&f, &c, serial, true) == 1);
		assert(f.tested == 1 && !f.applied && h->x == 0 && c.dones == 1);
		f.reject = true;
		assert(submit(&f, &c, serial, false) == 2);
		assert(h->x == 0 && c.dones == 1);
		f.reject = false;
		assert(submit(&f, &c, serial, false) == 1);
		assert(f.applied == 2 && f.x == 70 && h->scale == 320 && h->x == 70 && c.dones == 2);
		assert(submit(&f, &c, serial, false) == 3);
		assert(f.applied == 2 && c.dones == 2);

		f.specs[0].mode_count = 1;
		assert(tp_wire_output_control_publish(f.display, f.specs, 1));
		roundtrip(&f, &c);
		assert(h->modes[1].finished && h->current == h->modes[0].proxy && c.dones == 3);
		if (version >= 3) {
			zwlr_output_mode_v1_release(h->modes[1].proxy);
			h->modes[1].proxy = NULL;
		}
		zwlr_output_manager_v1_stop(c.manager);
		roundtrip(&f, &c);
		assert(c.finished == 1);
		client_close(&c);
		fixture_close(&f);
	}
}

static void test_hotplug(void) {
	struct fixture f = {0};
	struct client c = {0};
	fixture_init(&f, 1);
	connect_client(&f, &c, 4);
	int result = 0;
	struct zwlr_output_configuration_v1 *cfg =
		zwlr_output_manager_v1_create_configuration(c.manager, c.serial);
	zwlr_output_configuration_v1_add_listener(cfg, &config_events, &result);
	struct zwlr_output_configuration_head_v1 *child =
		zwlr_output_configuration_v1_enable_head(cfg, c.heads[0].proxy);
	roundtrip(&f, &c);

	struct tp_wire_output *second = tp_wire_output_create(f.display,
		&(struct tp_wire_output_state){.name = "HEAD-1", .description = "New display",
			.make = "", .model = "", .width = 1920, .height = 1080, .scale = 1,
			.logical_width = 1920, .logical_height = 1080});
	assert(second);
	f.specs[1] = f.specs[0];
	f.specs[1].config.output = second;
	f.specs[1].config.enabled = false;
	assert(tp_wire_output_control_publish(f.display, f.specs, 2));
	roundtrip(&f, &c);
	assert(c.count == 2 && c.dones == 2 && !c.heads[1].enabled && !c.heads[1].current);
	tp_wire_output_remove(f.specs[0].config.output);
	zwlr_output_configuration_head_v1_set_position(child, 200, 100);
	zwlr_output_configuration_v1_apply(cfg);
	roundtrip(&f, &c);
	assert(result == 3 && !f.applied && c.heads[0].finished && c.dones == 3);
	zwlr_output_configuration_head_v1_destroy(child);
	zwlr_output_configuration_v1_destroy(cfg);

	result = 0;
	cfg = zwlr_output_manager_v1_create_configuration(c.manager, c.serial);
	zwlr_output_configuration_v1_add_listener(cfg, &config_events, &result);
	child = zwlr_output_configuration_v1_enable_head(cfg, c.heads[1].proxy);
	zwlr_output_configuration_head_v1_set_custom_mode(child, 1000, 700, 0);
	zwlr_output_configuration_v1_apply(cfg);
	roundtrip(&f, &c);
	assert(result == 1 && f.applied == 1 && c.heads[1].enabled &&
		c.heads[1].current == c.heads[1].modes[2].proxy && c.dones == 4);
	zwlr_output_configuration_head_v1_destroy(child);
	zwlr_output_configuration_v1_destroy(cfg);
	client_close(&c);
	fixture_close(&f);
}

static void expect_error(struct fixture *f, struct client *c,
	const struct wl_interface *interface, uint32_t code) {
	assert(wl_display_flush(c->display) >= 0);
	for (int i = 0; i < 30 && !wl_display_get_error(c->display); ++i) {
		assert(tam_loop_iterate(f->loop, 25) == 0);
		read_peer(c->display);
	}
	const struct wl_interface *actual = NULL;
	assert(wl_display_get_error(c->display) == EPROTO);
	assert(wl_display_get_protocol_error(c->display, &actual, NULL) == code);
	assert(actual == interface);
}

static void test_errors(void) {
	enum error_case { MISSING, DUPLICATE, WRONG_MODE, SCALE, USED, GAMMA_SHORT, GAMMA_LONG };
	for (enum error_case kind = MISSING; kind <= GAMMA_LONG; ++kind) {
		struct fixture f = {0};
		struct client c = {0};
		fixture_init(&f, 2);
		connect_client(&f, &c, 4);
		if (kind >= GAMMA_SHORT) {
			struct trace trace = {0};
			struct zwlr_gamma_control_v1 *g =
				zwlr_gamma_control_manager_v1_get_gamma_control(c.gamma, c.output);
			zwlr_gamma_control_v1_add_listener(g, &gamma_events, &trace);
			roundtrip(&f, &c);
			send_ramp(g, 7, kind == GAMMA_SHORT ? 22 : 26);
			expect_error(&f, &c, &zwlr_gamma_control_v1_interface, 1);
			assert(!f.gamma);
			wl_proxy_destroy((struct wl_proxy *)g);
		} else {
			struct zwlr_output_configuration_v1 *cfg =
				zwlr_output_manager_v1_create_configuration(c.manager, c.serial);
			struct zwlr_output_configuration_head_v1 *head =
				zwlr_output_configuration_v1_enable_head(cfg, c.heads[0].proxy);
			const struct wl_interface *iface = &zwlr_output_configuration_v1_interface;
			uint32_t error = 0;
			switch (kind) {
			case MISSING:
				zwlr_output_configuration_v1_apply(cfg);
				error = 2;
				break;
			case DUPLICATE:
				zwlr_output_configuration_v1_disable_head(cfg, c.heads[0].proxy);
				error = 1;
				break;
			case WRONG_MODE:
				zwlr_output_configuration_head_v1_set_mode(head, c.heads[1].current);
				iface = &zwlr_output_configuration_head_v1_interface;
				error = 2;
				break;
			case SCALE:
				zwlr_output_configuration_head_v1_set_scale(head, 0);
				iface = &zwlr_output_configuration_head_v1_interface;
				error = 5;
				break;
			case USED: {
				int result = 0;
				zwlr_output_configuration_v1_add_listener(cfg, &config_events, &result);
				zwlr_output_configuration_v1_disable_head(cfg, c.heads[1].proxy);
				zwlr_output_configuration_v1_test(cfg);
				roundtrip(&f, &c);
				assert(result == 1);
				zwlr_output_configuration_v1_apply(cfg);
				error = 3;
				break;
			}
			default: abort();
			}
			expect_error(&f, &c, iface, error);
			assert(!f.applied);
			zwlr_output_configuration_head_v1_destroy(head);
			wl_proxy_destroy((struct wl_proxy *)cfg);
		}
		client_close(&c);
		fixture_close(&f);
	}
}

static void test_cli(void) {
	struct fixture f = {0};
	fixture_init(&f, 1);
	int fd[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fd) == 0);
	assert(tp_wire_display_adopt(f.display, fd[0], 0));
	assert(fcntl(fd[1], F_SETFD, 0) == 0);
	pid_t pid = fork();
	assert(pid >= 0);
	if (!pid) {
		char desc[32];
		snprintf(desc, sizeof(desc), "%d", fd[1]);
		assert(setenv("WAYLAND_SOCKET", desc, 1) == 0);
		execl("./build/tam-pane-output", "tam-pane-output", "HEAD-0,1,1920,1080,60000,120,80,1.5,0",
			(char *)NULL);
		_exit(127);
	}
	close(fd[1]);
	int status;
	while (!waitpid(pid, &status, WNOHANG))
		assert(tam_loop_iterate(f.loop, 50) == 0);
	assert(WIFEXITED(status) && WEXITSTATUS(status) == 0 && f.x == 120);
	fixture_close(&f);
}

int main(void) {
	alarm(10);
	test_versions();
	test_hotplug();
	test_controls();
	test_errors();
	test_cli();
	puts("native output control and client interoperability passed");
	return 0;
}
