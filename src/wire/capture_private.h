/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "capture_internal.h"
#include "desktop_internal.h"
#include "lock_idle_internal.h"
#include "tam-pane/geom.h"
#include "tam-pane/wire/output.h"
#include "tam-pane/wire/ext-image-capture-source-v1.h"
#include "tam-pane/wire/ext-image-copy-capture-v1.h"
#include "tam-pane/wire/wlr-screencopy-unstable-v1.h"
#include <drm/drm_fourcc.h>
#include <errno.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { SHM_ARGB, SHM_XRGB };
enum { FAILED_UNKNOWN, FAILED_CONSTRAINTS, FAILED_STOPPED };
enum { SC_BUFFER, SC_FLAGS, SC_READY, SC_FAILED, SC_DAMAGE, SC_DMA, SC_DONE };
enum { EXT_TRANSFORM, EXT_DAMAGE, EXT_TIME, EXT_READY, EXT_FAILED };

struct capture_mode {
	int32_t width, height;
	uint32_t transform;
	bool dma, requested;
};

struct tp_wire_capture_server {
	struct tp_wire_capture_options options;
	struct tp_wire_capture *targets;
	struct capture_frame *jobs;
};

struct tp_wire_capture {
	struct tp_wire_capture *next, **prev;
	struct tp_wire_display *display;
	const void *owner;
	struct tp_wire_output *output;
	struct capture_mode modes[3];
	struct capture_session *sessions;
	struct capture_frame *frames;
	struct capture_cursor *cursors;
	struct capture_history *history;
	size_t refs;
	int32_t x, y, hx, hy;
	bool cursor_visible;
};

struct capture_session {
	struct capture_session *next, **prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	struct capture_frame *frame;
	struct tp_wire_capture_box damage;
	uint32_t id;
	enum tp_wire_capture_mode mode;
	bool stopped;
};

struct capture_cursor {
	struct capture_cursor *next, **prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	uint32_t id;
	bool created, visible;
};

struct capture_manager {
	struct capture_history *history;
	size_t refs;
};

struct capture_history {
	struct capture_history *next, *target_next, **target_prev;
	struct tp_wire_capture *target;
	struct tp_wire_capture_box damage;
	enum tp_wire_capture_mode mode;
};

struct capture_frame {
	struct capture_frame *next, **prev, *job_next, **job_prev;
	struct tp_wire_capture *target;
	struct tp_wire_client *client;
	struct capture_session *session;
	struct capture_manager *manager;
	struct capture_history *history;
	struct tp_wire_buffer *buffer;
	struct tp_wire_capture_box source, damage, sent_damage;
	struct timespec timestamp;
	uint32_t id, transform;
	enum tp_wire_capture_mode mode;
	int fence, result;
	bool used, pending, done, dma, with_damage, reserved;
	void *source_pin;
	void (*source_unpin)(void *);
};


bool tp_cap_available(struct tp_wire_capture *t, enum tp_wire_capture_mode mode);
bool tp_cap_buffer_valid(const struct capture_frame *f, const struct tp_wire_buffer *b);
bool tp_cap_has_dma(const struct tp_wire_capture *t, enum tp_wire_capture_mode mode);
struct capture_history *tp_cap_history_get(struct capture_manager *m,
	struct tp_wire_capture *t, enum tp_wire_capture_mode mode);
struct tp_wire_capture *tp_cap_target_ref(struct tp_wire_capture *t);
struct tp_wire_capture_box tp_cap_extent(const struct capture_mode *m);
struct tp_wire_capture_box tp_cap_intersect(struct tp_wire_capture_box a,
	struct tp_wire_capture_box b);
uint32_t tp_cap_drm_format(enum tp_wire_capture_mode mode);
unsigned tp_cap_shm_format(enum tp_wire_capture_mode mode);
void tp_cap_constraints(struct capture_session *s);
void tp_cap_cursor_update(struct capture_cursor *c, bool visible,
	bool position, bool hotspot);
void tp_cap_forget(struct tp_wire_capture *t);
void tp_cap_frame_acquire(struct capture_frame *f);
void tp_cap_frame_destroy(void *data);
void tp_cap_frame_free(struct capture_frame *f);
void tp_cap_frame_result(struct capture_frame *f, int result);
void tp_cap_manager_unref(void *data);
void tp_cap_merge(struct tp_wire_capture_box *a, struct tp_wire_capture_box b);
void tp_cap_session_free(struct capture_session *s);
void tp_cap_session_stop(struct capture_session *s);
void tp_cap_target_unref(void *data);
void tp_cap_wait_fence(int fd);
