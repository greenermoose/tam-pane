/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "data_internal.h"
#include "tam-pane/wire/ext-data-control-v1.h"
#include <tam_wire_primary_selection_protocol.h>
#include "tam-pane/wire/wlr-data-control-unstable-v1.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <tam_wire_protocol.h>
#include <unistd.h>

struct data_protocol {
	const struct tam_wire_interface *manager, *offer;
	uint16_t selection, send, cancelled;
};

static const struct data_protocol protocols[] = {
	[TP_DATA_CORE] = {&tam_wire_data_device_manager_interface,
		&tam_wire_data_offer_interface, 5, 1, 2},
	[TP_DATA_PRIMARY] = {&tam_wire_zwp_primary_selection_device_manager_v1_interface,
		&tam_wire_zwp_primary_selection_offer_v1_interface, 1, 0, 1},
	[TP_DATA_WLR] = {&tam_wire_zwlr_data_control_manager_v1_interface,
		&tam_wire_zwlr_data_control_offer_v1_interface, 1, 0, 1},
	[TP_DATA_EXT] = {&tam_wire_ext_data_control_manager_v1_interface,
		&tam_wire_ext_data_control_offer_v1_interface, 1, 0, 1},
};

uint32_t tp_wire_data_serial(struct tp_wire_display *d) {
	if (++d->serial == 0)
		++d->serial;
	return d->serial;
}

const char *tp_wire_data_mime(const struct tp_wire_data_source *s, const char *mime) {
	if (s && mime)
		for (size_t i = 0; i < s->count; ++i)
			if (strcmp(s->mimes[i], mime) == 0)
				return s->mimes[i];
	return NULL;
}

void tp_wire_data_offer_revoke(struct tp_wire_data_offer *o) {
	if (!o)
		return;
	if (o->prev) {
		*o->prev = o->next;
		if (o->next)
			o->next->prev = o->prev;
	}
	if (o->device) {
		struct tp_wire_data_offer **slot = o->drag ? &o->device->drag_offer :
			&o->device->selection[o->selection];
		if (*slot == o)
			*slot = NULL;
	}
	o->prev = NULL;
	o->next = NULL;
	o->source = NULL;
	o->device = NULL;
	o->accepted = NULL;
}

static void offer_destroy(void *data) {
	struct tp_wire_data_offer *o = data;
	if (o->drag)
		tp_wire_drag_offer_gone(o);
	tp_wire_data_offer_revoke(o);
	free(o);
}

struct inline_write {
	tam_loop_t *loop;
	char *buf;
	size_t len, off;
};

static void inline_write_cb(int fd, unsigned events, void *data) {
	struct inline_write *w = data;
	if (events & TAM_FD_ERROR)
		goto done;
	while (w->off < w->len) {
		ssize_t n = write(fd, w->buf + w->off, w->len - w->off);
		if (n > 0) {
			w->off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			return;
		break;
	}
done:
	tam_loop_unwatch(w->loop, fd);
	close(fd);
	free(w->buf);
	free(w);
}

static void send_inline_text(struct tp_wire_display *display, int fd,
	const char *text, size_t len) {
	if (fd < 0 || !text || len == 0)
		return;
	int flags = fcntl(fd, F_GETFL);
	if (flags >= 0 && !(flags & O_NONBLOCK))
		(void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, text + off, len - off);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		return;
	}
	if (off >= len || !display || !display->loop)
		return;
	int dupfd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	if (dupfd < 0)
		return;
	size_t rem = len - off;
	struct inline_write *w = calloc(1, sizeof(*w));
	char *buf = malloc(rem);
	if (!w || !buf) {
		free(w);
		free(buf);
		close(dupfd);
		return;
	}
	memcpy(buf, text + off, rem);
	*w = (struct inline_write){
		.loop = display->loop, .buf = buf, .len = rem, .off = 0,
	};
	if (tam_loop_watch(display->loop, dupfd, TAM_FD_WRITE, inline_write_cb, w) != 0) {
		close(dupfd);
		free(buf);
		free(w);
	}
}

static void free_inline_source(struct tp_wire_data_source *s) {
	if (!s)
		return;
	for (size_t i = 0; i < s->count; ++i)
		free(s->mimes[i]);
	free(s->mimes);
	free(s->inline_text);
	free(s);
}

static void offer_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_data_offer *o = data;
	bool core = o->kind == TP_DATA_CORE;
	if (r->opcode == (core ? 2 : 1)) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (o->finished) {
		tp_wire_error(c, o->id, 3, "drag offer is finished");
		return;
	}
	if (r->opcode == (core ? 1 : 0)) {
		struct tp_wire_data_source *s = o->source;
		if (tp_wire_data_mime(s, r->args[0].s)) {
			if (s->client)
				tp_wire_event(s->client, s->id, protocols[s->kind].send, r->args, 2);
			else if (s->inline_text)
				send_inline_text(c->display, r->args[1].h, s->inline_text, s->inline_len);
		}
		/* The dispatch closure closes the received FD, including on rejection.
		 * tam_wire_send owns its duplicate if the event was queued. */
		return;
	}
	if (core)
		tp_wire_drag_offer_request(o, r);
}

static const struct tp_wire_handlers offer_handlers = {
	.request = offer_request, .destroy = offer_destroy,
};

struct tp_wire_data_offer *tp_wire_data_offer_new(struct tp_wire_data_device *dev,
	struct tp_wire_data_source *s, bool drag, enum tp_selection selection) {
	struct tp_wire_client *c = dev->client;
	const struct data_protocol *p = &protocols[dev->kind];
	struct tp_wire_data_offer *o = calloc(1, sizeof(*o));
	if (!o) {
		tp_wire_nomem(c);
		return NULL;
	}
	uint32_t version = dev->version < p->offer->version ? dev->version : p->offer->version;
	uint32_t id = tam_wire_object_new(c->wire, p->offer, version, NULL, NULL);
	if (!id || !tp_wire_bind_child(c, id, &offer_handlers, o)) {
		if (!id)
			tp_wire_nomem(c);
		free(o);
		return NULL;
	}
	*o = (struct tp_wire_data_offer){
		.client = c, .source = s, .device = dev, .id = id,
		.version = version, .kind = dev->kind, .drag = drag, .selection = selection,
		.next = s->offers, .prev = &s->offers,
	};
	if (s->offers)
		s->offers->prev = &o->next;
	s->offers = o;
	bool sent = tp_wire_event(c, dev->id, 0, &(union tam_wire_arg){.n = id}, 1);
	for (size_t i = 0; sent && i < s->count; ++i)
		sent = tp_wire_event(c, id, 0, &(union tam_wire_arg){.s = s->mimes[i]}, 1);
	if (!sent)
		tp_wire_data_offer_revoke(o);
	return sent ? o : NULL;
}

static bool control(const struct tp_wire_data_device *dev) {
	return dev->kind == TP_DATA_WLR || dev->kind == TP_DATA_EXT;
}

static bool carries(const struct tp_wire_data_device *dev, enum tp_selection slot) {
	switch (dev->kind) {
	case TP_DATA_CORE: return slot == TP_CLIPBOARD;
	case TP_DATA_PRIMARY: return slot == TP_PRIMARY;
	case TP_DATA_WLR: return slot == TP_CLIPBOARD || dev->version >= 2;
	case TP_DATA_EXT: return true;
	}
	return false;
}

static void publish(struct tp_wire_data_device *dev, enum tp_selection slot,
	struct tp_wire_data_source *source, bool blur) {
	if (!carries(dev, slot) || dev->client->dead || dev->client->fatal)
		return;
	tp_wire_data_offer_revoke(dev->selection[slot]);
	/* Core clients invalidate the offer on keyboard leave. Primary clients
	 * also receive an explicit NULL per the primary-selection protocol. */
	if (blur && dev->kind == TP_DATA_CORE)
		return;
	if (source) {
		dev->selection[slot] = tp_wire_data_offer_new(dev, source, false, slot);
		if (!dev->selection[slot])
			return;
	}
	uint16_t opcode = control(dev) && slot == TP_PRIMARY ? 3 : protocols[dev->kind].selection;
	tp_wire_event(dev->client, dev->id, opcode,
		&(union tam_wire_arg){.o = dev->selection[slot] ? dev->selection[slot]->id : 0}, 1);
}

static void publish_client(struct tp_wire_client *c, struct tp_wire_data *d, bool blur) {
	for (struct tp_wire_data_device *dev = c ? c->data_devices : NULL; dev; dev = dev->next)
		if (!control(dev))
			for (unsigned i = 0; i < TP_SELECTION_COUNT; ++i)
				publish(dev, i, blur ? NULL : d->selection[i], blur);
}

void tp_wire_data_client_gone(struct tp_wire_client *client) {
	tp_wire_seat_client_gone(client);
	struct tp_wire_data *d = client->display->data_device;
	if (d && d->focused == client)
		d->focused = NULL;
}

void tp_wire_data_focus(struct tp_wire_display *display, struct tp_wire_client *c) {
	struct tp_wire_data *d = display->data_device;
	if (d && d->locked)
		c = NULL;
	if (!d || d->focused == c)
		return;
	publish_client(d->focused, d, true);
	d->focused = c;
	publish_client(c, d, false);
}

void tp_wire_data_cancel_source(struct tp_wire_data_source *s) {
	if (!s || s->cancelled)
		return;
	s->cancelled = true;
	if (s->client)
		tp_wire_event(s->client, s->id, protocols[s->kind].cancelled, NULL, 0);
	else
		free_inline_source(s);
}

static void replace(struct tp_wire_data *d, enum tp_selection slot,
	struct tp_wire_data_source *s, uint32_t serial, bool cancel) {
	struct tp_wire_data_source *old = d->selection[slot];
	d->serial[slot] = serial;
	if (old == s)
		return;
	d->selection[slot] = s;
	if (old) {
		while (old->offers)
			tp_wire_data_offer_revoke(old->offers);
		if (cancel)
			tp_wire_data_cancel_source(old);
	}
	for (struct tp_wire_data_device *dev = d->focused ? d->focused->data_devices : NULL;
			dev; dev = dev->next)
		if (!control(dev))
			publish(dev, slot, s, false);
	for (struct tp_wire_data_device *dev = d->controls; dev; dev = dev->control_next)
		publish(dev, slot, s, false);
}

static void source_destroy(void *data) {
	struct tp_wire_data_source *s = data;
	struct tp_wire_data *d = s->client->display->data_device;
	tp_wire_drag_source_gone(s);
	for (unsigned i = 0; i < TP_SELECTION_COUNT; ++i)
		if (d->selection[i] == s)
			replace(d, i, NULL, d->serial[i], false);
	while (s->offers)
		tp_wire_data_offer_revoke(s->offers);
	for (size_t i = 0; i < s->count; ++i)
		free(s->mimes[i]);
	free(s->mimes);
	free(s);
}

static void source_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_data_source *s = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (s->kind == TP_DATA_CORE && r->opcode == 2) {
		if (s->used || s->actions_set || (r->args[0].u & ~TP_DND_ACTIONS))
			tp_wire_error(c, s->id, 0, "invalid drag source actions");
		else {
			s->actions = r->args[0].u;
			s->actions_set = true;
		}
		return;
	}
	if (s->used) {
		if (s->kind == TP_DATA_EXT || s->kind == TP_DATA_WLR)
			tp_wire_error(c, s->id, 1, "source already used");
		return;
	}
	const char *mime = r->args[0].s;
	if (tp_wire_data_mime(s, mime))
		return;
	size_t bytes = strlen(mime) + 1;
	if (s->count == 256 || bytes > 65536 - s->bytes) {
		tp_wire_nomem(c);
		return;
	}
	char **mimes = realloc(s->mimes, (s->count + 1) * sizeof(*mimes));
	if (!mimes) {
		tp_wire_nomem(c);
		return;
	}
	s->mimes = mimes;
	char *copy = strdup(mime);
	if (!copy) {
		tp_wire_nomem(c);
		return;
	}
	s->mimes[s->count++] = copy;
	s->bytes += bytes;
}

static const struct tp_wire_handlers source_handlers = {
	.request = source_request, .destroy = source_destroy,
};

static void device_destroy(void *data) {
	struct tp_wire_data_device *dev = data;
	tp_wire_drag_device_gone(dev);
	for (unsigned i = 0; i < TP_SELECTION_COUNT; ++i)
		tp_wire_data_offer_revoke(dev->selection[i]);
	*dev->prev = dev->next;
	if (dev->next)
		dev->next->prev = dev->prev;
	if (dev->control_prev) {
		*dev->control_prev = dev->control_next;
		if (dev->control_next)
			dev->control_next->control_prev = dev->control_prev;
	}
	free(dev);
}

static void device_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	struct tp_wire_data_device *dev = data;
	struct tp_wire_data *d = c->display->data_device;
	bool core = dev->kind == TP_DATA_CORE;
	if (r->opcode == (core ? 2 : 1)) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_data_source *s = r->args[0].o ?
		tp_wire_resource_data(c, r->args[0].o, &source_handlers) : NULL;
	if (r->args[0].o && !s)
		return;
	if (core && r->opcode == 0) {
		if (s && s->used) {
			tp_wire_error(c, dev->id, 1, "source already used");
			return;
		}
		struct tp_wire_surface *origin = tp_wire_surface_get(c, r->args[1].o);
		struct tp_wire_surface *icon = tp_wire_surface_get(c, r->args[2].o);
		if (!tp_wire_drag_start(dev, s, origin, icon, r->args[3].u) && s) {
			s->used = true;
			tp_wire_data_cancel_source(s);
		}
		return;
	}
	enum tp_selection slot = dev->kind == TP_DATA_PRIMARY || r->opcode == 2 ?
		TP_PRIMARY : TP_CLIPBOARD;
	uint32_t serial = control(dev) ? tp_wire_data_serial(c->display) : r->args[1].u;
	if (!control(dev) && (!tp_wire_seat_selection_serial(c, serial) ||
		(d->serial[slot] && serial - d->serial[slot] > UINT32_MAX / 2))) {
		if (s && !s->used) {
			s->used = true;
			tp_wire_data_cancel_source(s);
		}
		return;
	}
	if (s && s->used) {
		if (dev->kind == TP_DATA_PRIMARY) {
			if (s == d->selection[slot])
				d->serial[slot] = serial;
		} else
			tp_wire_error(c, dev->id, 1, "source already used");
		return;
	}
	if (s && s->actions_set) {
		tp_wire_error(c, s->id, 1, "drag source used for selection");
		return;
	}
	if (s)
		s->used = true;
	replace(d, slot, s, serial, true);
}

static const struct tp_wire_handlers device_handlers = {
	.request = device_request, .destroy = device_destroy,
};

static void manager_request(struct tp_wire_client *c, struct tam_wire_closure *r, void *data) {
	enum tp_data_kind kind = (const struct data_protocol *)data - protocols;
	if (r->opcode == 2) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	uint32_t id = r->args[0].n;
	uint32_t version = r->object->version;
	if (r->opcode == 0) {
		struct tp_wire_data_source *s = calloc(1, sizeof(*s));
		if (!s) {
			tp_wire_nomem(c);
			return;
		}
		*s = (struct tp_wire_data_source){
			.client = c, .id = id, .version = version, .kind = kind, .actions = TP_DND_COPY,
		};
		if (!tp_wire_bind_child(c, id, &source_handlers, s))
			free(s);
		return;
	}
	if (!tp_wire_seat_has_resource(c, r->args[1].o)) {
		tp_wire_error(c, 1, TAM_WIRE_DISPLAY_ERR_INVALID_OBJECT, "invalid data device seat");
		return;
	}
	struct tp_wire_data_device *dev = calloc(1, sizeof(*dev));
	if (!dev) {
		tp_wire_nomem(c);
		return;
	}
	if (!tp_wire_bind_child(c, id, &device_handlers, dev)) {
		free(dev);
		return;
	}
	*dev = (struct tp_wire_data_device){
		.client = c, .id = id, .version = version, .kind = kind,
		.next = c->data_devices, .prev = &c->data_devices,
	};
	if (dev->next)
		dev->next->prev = &dev->next;
	c->data_devices = dev;
	struct tp_wire_data *d = c->display->data_device;
	if (control(dev)) {
		dev->control_next = d->controls;
		dev->control_prev = &d->controls;
		if (d->controls)
			d->controls->control_prev = &dev->control_next;
		d->controls = dev;
	}
	if (control(dev) || d->focused == c)
		for (unsigned i = 0; i < TP_SELECTION_COUNT; ++i)
			publish(dev, i, d->selection[i], false);
}

static const struct tp_wire_handlers manager_handlers = {.request = manager_request};

static void bind(struct tp_wire_client *c, uint32_t id, uint32_t version, void *data) {
	tp_wire_bind_child(c, id, &manager_handlers, data);
}

bool tp_wire_data_enable(struct tp_wire_display *display, const struct tp_wire_data_options *ops) {
	if (!display || !display->seat || display->data_device || display->clients ||
		display->socket.fd >= 0)
		return false;
	struct tp_wire_data *d = calloc(1, sizeof(*d));
	if (!d)
		return false;
	d->display = display;
	if (ops)
		d->options = *ops;
	uint32_t names[sizeof(protocols) / sizeof(*protocols)];
	for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i) {
		const struct tam_wire_interface *iface = protocols[i].manager;
		names[i] = tp_wire_global_add(display, iface, iface->version,
			bind, (void *)&protocols[i], NULL);
		if (!names[i]) {
			while (i)
				tp_wire_global_remove(display, names[--i]);
			free(d);
			return false;
		}
	}
	display->data_device = d;
	return true;
}

bool tp_wire_data_set_clipboard_text(struct tp_wire_display *display,
	const char *text, size_t len) {
	if (!display || !display->data_device || display->data_device->locked)
		return false;
	if (len > 0 && !text)
		return false;
	static const char *const mimes[] = {
		"text/plain;charset=utf-8",
		"text/plain",
		"UTF8_STRING",
	};
	const size_t nmimes = sizeof(mimes) / sizeof(mimes[0]);
	struct tp_wire_data_source *src = calloc(1, sizeof(*src));
	char **mime_list = calloc(nmimes, sizeof(*mime_list));
	char *copy = malloc(len + 1);
	if (!src || !mime_list || !copy) {
		free(src);
		free(mime_list);
		free(copy);
		return false;
	}
	for (size_t i = 0; i < nmimes; ++i) {
		mime_list[i] = strdup(mimes[i]);
		if (!mime_list[i]) {
			for (size_t j = 0; j < i; ++j)
				free(mime_list[j]);
			free(mime_list);
			free(copy);
			free(src);
			return false;
		}
	}
	if (len > 0)
		memcpy(copy, text, len);
	copy[len] = '\0';
	*src = (struct tp_wire_data_source){
		.client = NULL,
		.mimes = mime_list,
		.count = nmimes,
		.inline_text = copy,
		.inline_len = len,
		.kind = TP_DATA_CORE,
		.used = true,
	};
	replace(display->data_device, TP_CLIPBOARD, src,
		tp_wire_data_serial(display), true);
	return true;
}

void tp_wire_data_finish(struct tp_wire_display *d) {
	if (d->data_device) {
		for (unsigned i = 0; i < TP_SELECTION_COUNT; ++i) {
			struct tp_wire_data_source *s = d->data_device->selection[i];
			if (s && !s->client) {
				while (s->offers)
					tp_wire_data_offer_revoke(s->offers);
				free_inline_source(s);
				d->data_device->selection[i] = NULL;
			}
		}
	}
	free(d->data_device);
	d->data_device = NULL;
}
