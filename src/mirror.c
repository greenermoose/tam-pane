/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/mirror.h"
#include "tam-pane/client.h"
#include "tam-pane/monitor.h"
#include "tam-pane/server.h"
#include "tam-pane/workspace.h"
#include <limits.h>
#include <math.h>

bool tp_mirror_active(const struct tp_server *s) {
	return s->desktop_outputs > 1 && s->desktop_mode == TP_DESKTOP_MIRROR;
}

/* How many of the windows m shows are already in its own layout. */
static unsigned int arranged_on(struct tp_monitor *m, unsigned int slot) {
	unsigned int n = 0;
	struct tp_client *c;
	tp_list_for_each(c, &m->server->clients, link) {
		if (tp_client_visible_on(c, m) &&
			tp_layout_contains(&m->layouts[slot], c))
			n++;
	}
	return n;
}

struct tp_monitor *tp_mirror_lead(struct tp_monitor *m) {
	struct tp_server *s = m->server;
	if (!tp_mirror_active(s) || m->desktop_index == UINT_MAX)
		return m;
	unsigned int slot = tp_tags_slot(tp_tagview_current(&m->view));
	struct tp_monitor *lead = s->mirror_lead[slot];
	if (lead && lead->desktop_index != UINT_MAX)
		return lead;

	/* Keep the arrangement the person made: the display that holds most of
	 * these windows leads, and the selected display wins a tie. */
	lead = s->selmon && s->selmon->desktop_index != UINT_MAX ? s->selmon : m;
	unsigned int most = arranged_on(lead, slot);
	for (unsigned int i = 0; i < s->desktop_outputs; i++) {
		struct tp_monitor *other = tp_desktop_output(s, i);
		unsigned int n = other ? arranged_on(other, slot) : 0;
		if (n > most) {
			most = n;
			lead = other;
		}
	}
	s->mirror_lead[slot] = lead;
	return lead;
}

void tp_mirror_reset(struct tp_server *s, const struct tp_monitor *m) {
	for (unsigned int i = 0; i < TP_TAG_SLOTS; i++) {
		if (!m || s->mirror_lead[i] == m)
			s->mirror_lead[i] = NULL;
	}
}

struct tp_rect tp_mirror_fit(struct tp_rect shape, struct tp_rect into) {
	if (shape.w <= 0 || shape.h <= 0 || into.w <= 0 || into.h <= 0)
		return into;
	double scale = fmin((double)into.w / shape.w, (double)into.h / shape.h);
	int32_t w = (int32_t)lround(shape.w * scale);
	int32_t h = (int32_t)lround(shape.h * scale);
	return (struct tp_rect){into.x + (into.w - w) / 2,
							into.y + (into.h - h) / 2, w, h};
}

struct tp_rect tp_mirror_view(struct tp_monitor *m) {
	struct tp_monitor *lead = tp_mirror_lead(m);
	return lead == m ? m->usable : tp_mirror_fit(lead->usable, m->usable);
}

struct tp_rect tp_mirror_map(struct tp_rect box, struct tp_rect from,
							 struct tp_rect to) {
	if (from.w <= 0 || from.h <= 0 || to.w <= 0 || to.h <= 0)
		return box;
	double sx = (double)to.w / from.w, sy = (double)to.h / from.h;
	return (struct tp_rect){
		to.x + (int32_t)lround((box.x - from.x) * sx),
		to.y + (int32_t)lround((box.y - from.y) * sy),
		(int32_t)lround(box.w * sx), (int32_t)lround(box.h * sy)};
}

void tp_mirror_to_lead(struct tp_monitor *m, double *x, double *y) {
	struct tp_monitor *lead = tp_mirror_lead(m);
	struct tp_rect view = tp_mirror_view(m), to = lead->usable;
	if (lead == m || view.w <= 0 || view.h <= 0)
		return;
	*x = to.x + (*x - view.x) * to.w / view.w;
	*y = to.y + (*y - view.y) * to.h / view.h;
}
