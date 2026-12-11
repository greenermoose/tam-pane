/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Own output layout (P6 0.7.48). Semantics mirror wlroots 0.20
 * types/wlr_output_layout.c (read against ~/Code/wlroots): entry lookup
 * via wlr_addon, auto outputs packed right of the rightmost manual
 * output, globals exposed only while the output has a mode, commit of
 * scale/transform/mode reconfigures and re-exposes. */
#include "tam-pane/output_layout.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <tam.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/addon.h>

static const struct wlr_addon_interface tp_layout_addon_impl;

struct tp_layout_entry {
	struct tp_output_layout_output pub;
	struct wl_listener commit;
	struct wlr_addon addon;
};

static struct tp_layout_entry *entry_from_pub(
	struct tp_output_layout_output *pub) {
	return (struct tp_layout_entry *)pub;
}

static struct tp_layout_entry *entry_from_addon(struct wlr_addon *addon) {
	return (struct tp_layout_entry *)((char *)addon -
		offsetof(struct tp_layout_entry, addon));
}

static void tp_layout_handle_display_destroy(struct wl_listener *listener,
		void *data) {
	struct tp_output_layout *layout =
		wl_container_of(listener, layout, display_destroy);
	(void)data;
	tp_output_layout_destroy(layout);
}

struct tp_output_layout *tp_output_layout_create(struct wl_display *display) {
	struct tp_output_layout *layout = calloc(1, sizeof(*layout));
	if (!layout)
		return NULL;
	wl_list_init(&layout->outputs);
	layout->display = display;

	wl_signal_init(&layout->events.add);
	wl_signal_init(&layout->events.change);
	wl_signal_init(&layout->events.destroy);

	if (display) {
		layout->display_destroy.notify = tp_layout_handle_display_destroy;
		wl_display_add_destroy_listener(display, &layout->display_destroy);
	}
	return layout;
}

static void layout_entry_destroy(struct tp_layout_entry *e) {
	wl_signal_emit_mutable(&e->pub.events.destroy, NULL);
	wlr_output_destroy_global(e->pub.output);
	wl_list_remove(&e->commit.link);
	wl_list_remove(&e->pub.link);
	wlr_addon_finish(&e->addon);
	free(e);
}

void tp_output_layout_destroy(struct tp_output_layout *layout) {
	if (!layout)
		return;
	wl_signal_emit_mutable(&layout->events.destroy, NULL);
	struct tp_output_layout_output *pub, *tmp;
	wl_list_for_each_safe(pub, tmp, &layout->outputs, link)
		layout_entry_destroy(entry_from_pub(pub));
	if (layout->display)
		wl_list_remove(&layout->display_destroy.link);
	free(layout);
}

static void layout_output_box(struct tp_output_layout_output *pub,
		struct tp_rect *box) {
	box->x = pub->x;
	box->y = pub->y;
	wlr_output_effective_resolution(pub->output,
		&box->w, &box->h);
}

/*
 * Reconfigure the auto outputs and emit change. Auto outputs sit right
 * of the north east corner of the rightmost manual output in a row.
 */
static void layout_reconfigure(struct tp_output_layout *layout) {
	int max_x = INT_MIN;
	int max_x_y = INT_MIN;

	struct tp_output_layout_output *pub;
	struct tp_rect box;
	wl_list_for_each(pub, &layout->outputs, link) {
		if (pub->auto_configured)
			continue;
		layout_output_box(pub, &box);
		if (box.x + box.w > max_x) {
			max_x = box.x + box.w;
			max_x_y = box.y;
		}
	}

	if (max_x == INT_MIN) {
		max_x = 0;
		max_x_y = 0;
	}

	wl_list_for_each(pub, &layout->outputs, link) {
		if (!pub->auto_configured)
			continue;
		layout_output_box(pub, &box);
		pub->x = max_x;
		pub->y = max_x_y;
		max_x += box.w;
	}

	wl_signal_emit_mutable(&layout->events.change, NULL);
}

static void layout_update_global(struct tp_output_layout *layout,
		struct wlr_output *output) {
	if (!layout->display)
		return;
	/* No current mode: keep the output hidden from clients. */
	if (output->width > 0 && output->height > 0)
		wlr_output_create_global(output, layout->display);
	else
		wlr_output_destroy_global(output);
}

static void handle_output_commit(struct wl_listener *listener, void *data) {
	struct tp_layout_entry *e = wl_container_of(listener, e, commit);
	struct wlr_output_event_commit *event = data;

	if (event->state->committed & (WLR_OUTPUT_STATE_SCALE |
			WLR_OUTPUT_STATE_TRANSFORM | WLR_OUTPUT_STATE_MODE)) {
		layout_reconfigure(e->pub.layout);
		layout_update_global(e->pub.layout, e->pub.output);
	}
}

static void layout_addon_destroy(struct wlr_addon *addon) {
	struct tp_layout_entry *e = entry_from_addon(addon);
	struct tp_output_layout *layout = e->pub.layout;
	layout_entry_destroy(e);
	layout_reconfigure(layout);
}

static const struct wlr_addon_interface tp_layout_addon_impl = {
	.name = "tp_output_layout_output",
	.destroy = layout_addon_destroy,
};

static struct tp_layout_entry *layout_entry_create(
		struct tp_output_layout *layout, struct wlr_output *output) {
	struct tp_layout_entry *e = calloc(1, sizeof(*e));
	if (!e)
		return NULL;
	e->pub.layout = layout;
	e->pub.output = output;
	wl_signal_init(&e->pub.events.destroy);

	/* At the end, so auto-placing the new output keeps the rest. */
	wl_list_insert(layout->outputs.prev, &e->pub.link);

	wl_signal_add(&output->events.commit, &e->commit);
	e->commit.notify = handle_output_commit;

	wlr_addon_init(&e->addon, &output->addons, layout,
		&tp_layout_addon_impl);
	return e;
}

static struct tp_output_layout_output *layout_add(
		struct tp_output_layout *layout, struct wlr_output *output,
		int lx, int ly, bool auto_configured) {
	struct tp_output_layout_output *pub =
		tp_output_layout_get(layout, output);
	bool is_new = pub == NULL;
	if (is_new) {
		struct tp_layout_entry *e = layout_entry_create(layout, output);
		if (!e)
			return NULL;
		pub = &e->pub;
	}

	pub->x = lx;
	pub->y = ly;
	pub->auto_configured = auto_configured;

	layout_reconfigure(layout);
	layout_update_global(layout, output);

	if (is_new)
		wl_signal_emit_mutable(&layout->events.add, pub);
	return pub;
}

struct tp_output_layout_output *tp_output_layout_add(
		struct tp_output_layout *layout, struct wlr_output *output,
		int lx, int ly) {
	return layout_add(layout, output, lx, ly, false);
}

struct tp_output_layout_output *tp_output_layout_add_auto(
		struct tp_output_layout *layout, struct wlr_output *output) {
	return layout_add(layout, output, 0, 0, true);
}

void tp_output_layout_remove(struct tp_output_layout *layout,
		struct wlr_output *output) {
	struct tp_output_layout_output *pub =
		tp_output_layout_get(layout, output);
	if (pub) {
		layout_entry_destroy(entry_from_pub(pub));
		layout_reconfigure(layout);
	}
}

struct tp_output_layout_output *tp_output_layout_get(
		struct tp_output_layout *layout, struct wlr_output *reference) {
	if (!layout || !reference)
		return NULL;
	struct wlr_addon *addon =
		wlr_addon_find(&reference->addons, layout, &tp_layout_addon_impl);
	if (!addon)
		return NULL;
	return &entry_from_addon(addon)->pub;
}

bool tp_output_layout_contains_point(struct tp_output_layout *layout,
		struct wlr_output *reference, int lx, int ly) {
	if (reference) {
		struct tp_output_layout_output *pub =
			tp_output_layout_get(layout, reference);
		if (!pub)
			return false;
		struct tp_rect box;
		layout_output_box(pub, &box);
		if (tp_rect_empty(&box))
			return false;
		return tp_rect_contains(box, lx, ly);
	}
	return !!tp_output_layout_output_at(layout, lx, ly);
}

static bool boxes_overlap(const struct tp_rect *a,
		const struct tp_rect *b) {
	if (tp_rect_empty(a) || tp_rect_empty(b))
		return false;
	return a->x < b->x + b->w && b->x < a->x + a->w &&
		a->y < b->y + b->h && b->y < a->y + a->h;
}

bool tp_output_layout_intersects(struct tp_output_layout *layout,
		struct wlr_output *reference, const struct tp_rect *target_lbox) {
	if (!reference) {
		struct tp_output_layout_output *pub;
		wl_list_for_each(pub, &layout->outputs, link) {
			struct tp_rect box;
			layout_output_box(pub, &box);
			if (boxes_overlap(&box, target_lbox))
				return true;
		}
		return false;
	}
	struct tp_output_layout_output *pub =
		tp_output_layout_get(layout, reference);
	if (!pub)
		return false;
	struct tp_rect box;
	layout_output_box(pub, &box);
	return boxes_overlap(&box, target_lbox);
}

struct wlr_output *tp_output_layout_output_at(
		struct tp_output_layout *layout, double lx, double ly) {
	struct tp_output_layout_output *pub;
	wl_list_for_each(pub, &layout->outputs, link) {
		struct tp_rect box;
		layout_output_box(pub, &box);
		if (tp_rect_empty(&box))
			continue;
		if (tp_rect_contains(box, lx, ly))
			return pub->output;
	}
	return NULL;
}

void tp_output_layout_output_coords(struct tp_output_layout *layout,
		struct wlr_output *reference, double *lx, double *ly) {
	if (!layout || !reference)
		return;
	double src_x = lx ? *lx : 0.0;
	double src_y = ly ? *ly : 0.0;

	struct tp_output_layout_output *pub;
	wl_list_for_each(pub, &layout->outputs, link) {
		if (pub->output == reference) {
			if (lx)
				*lx = src_x - (double)pub->x;
			if (ly)
				*ly = src_y - (double)pub->y;
			return;
		}
	}
}

void tp_output_layout_closest_point(struct tp_output_layout *layout,
		struct wlr_output *reference, double lx, double ly,
		double *dest_lx, double *dest_ly) {
	if (!dest_lx && !dest_ly)
		return;

	double min_x = lx, min_y = ly, min_distance = DBL_MAX;
	struct tp_output_layout_output *pub;
	wl_list_for_each(pub, &layout->outputs, link) {
		if (reference && reference != pub->output)
			continue;

		double ox, oy, dist;
		struct tp_rect box;
		layout_output_box(pub, &box);
		if (tp_rect_empty(&box))
			continue;
		tp_rect_closest_point(&box, lx, ly, &ox, &oy);

		dist = (lx - ox) * (lx - ox) + (ly - oy) * (ly - oy);
		if (!isfinite(dist))
			dist = DBL_MAX;

		if (dist < min_distance) {
			min_x = ox;
			min_y = oy;
			min_distance = dist;
		}
	}

	if (dest_lx)
		*dest_lx = min_x;
	if (dest_ly)
		*dest_ly = min_y;
}

void tp_output_layout_get_box(struct tp_output_layout *layout,
		struct wlr_output *reference, struct tp_rect *dest_box) {
	*dest_box = (struct tp_rect){0};

	struct tp_output_layout_output *pub;
	if (reference) {
		pub = tp_output_layout_get(layout, reference);
		if (pub)
			layout_output_box(pub, dest_box);
	} else if (!wl_list_empty(&layout->outputs)) {
		int min_x = INT_MAX, min_y = INT_MAX;
		int max_x = INT_MIN, max_y = INT_MIN;
		wl_list_for_each(pub, &layout->outputs, link) {
			struct tp_rect box;
			layout_output_box(pub, &box);
			if (box.x < min_x)
				min_x = box.x;
			if (box.y < min_y)
				min_y = box.y;
			if (box.x + box.w > max_x)
				max_x = box.x + box.w;
			if (box.y + box.h > max_y)
				max_y = box.y + box.h;
		}
		dest_box->x = min_x;
		dest_box->y = min_y;
		dest_box->w = max_x - min_x;
		dest_box->h = max_y - min_y;
	}
}

struct wlr_output *tp_output_layout_adjacent_output(
		struct tp_output_layout *layout, enum tp_dir dir,
		struct wlr_output *reference, double ref_lx, double ref_ly) {
	if (!layout || !reference)
		return NULL;

	struct tp_rect ref_box;
	tp_output_layout_get_box(layout, reference, &ref_box);
	if (tp_rect_empty(&ref_box))
		return NULL;

	double min_distance = DBL_MAX;
	struct wlr_output *closest = NULL;
	struct tp_output_layout_output *pub;
	wl_list_for_each(pub, &layout->outputs, link) {
		if (pub->output == reference)
			continue;

		struct tp_rect box;
		layout_output_box(pub, &box);
		if (tp_rect_empty(&box))
			continue;

		bool match = false;
		if (dir == TP_DIR_LEFT)
			match = box.x + box.w <= ref_box.x || match;
		if (dir == TP_DIR_RIGHT)
			match = box.x >= ref_box.x + ref_box.w || match;
		if (dir == TP_DIR_UP)
			match = box.y + box.h <= ref_box.y || match;
		if (dir == TP_DIR_DOWN)
			match = box.y >= ref_box.y + ref_box.h || match;
		if (!match)
			continue;

		double x, y;
		tp_output_layout_closest_point(layout, pub->output,
			ref_lx, ref_ly, &x, &y);
		double distance =
			(x - ref_lx) * (x - ref_lx) + (y - ref_ly) * (y - ref_ly);
		if (distance < min_distance) {
			min_distance = distance;
			closest = pub->output;
		}
	}
	return closest;
}
