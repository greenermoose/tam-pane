/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "kms_state_private.h"

struct tp_kms_cached_fb {
	struct tp_hw_addon addon;
	struct tp_list link; /* tp_kms_backend.fb_cache */
	struct tp_kms_backend *backend;
	struct tam_kms_fb fb;
	uint32_t fourcc;
};

static void cached_fb_free(struct tp_kms_cached_fb *c) {
	struct tp_kms_backend *b = c->backend;
	struct tam_kms_error err = {0};
	if (c->fb.owned && b->ops.fb_destroy)
		b->ops.fb_destroy(b->ops_ctx, b->drm_fd, &c->fb, &err);
	tp_hw_addon_finish(&c->addon);
	tp_list_remove(&c->link);
	free(c);
}

static void cached_fb_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_kms_cached_fb *c = tp_container_of(addon, c, addon);
	cached_fb_free(c);
}

static const struct tp_hw_addon_interface cached_fb_impl = {
	.name = "tp_kms_fb",
	.destroy = cached_fb_addon_destroy,
};

struct tp_kms_poison_fb {
	struct tp_hw_addon addon;
	struct tp_list link; /* tp_kms_backend.fb_poison */
};

static void poison_fb_free(struct tp_kms_poison_fb *p) {
	tp_list_remove(&p->link);
	tp_hw_addon_finish(&p->addon);
	free(p);
}

static void poison_fb_addon_destroy(struct tp_hw_addon *addon) {
	struct tp_kms_poison_fb *p = tp_container_of(addon, p, addon);
	poison_fb_free(p);
}

static const struct tp_hw_addon_interface poison_fb_impl = {
	.name = "tp_kms_poison_fb",
	.destroy = poison_fb_addon_destroy,
};

void tp_kms_fb_cache_finish(struct tp_kms_backend *b) {
	struct tp_kms_cached_fb *c, *tmp;
	tp_list_for_each_safe(c, tmp, &b->fb_cache, link)
		cached_fb_free(c);
	struct tp_kms_poison_fb *p, *ptmp;
	tp_list_for_each_safe(p, ptmp, &b->fb_poison, link)
		poison_fb_free(p);
}

static uint32_t opaque_fourcc(uint32_t fourcc) {
	switch (fourcc) {
	case DRM_FORMAT_ARGB8888: return DRM_FORMAT_XRGB8888;
	case DRM_FORMAT_ABGR8888: return DRM_FORMAT_XBGR8888;
	case DRM_FORMAT_RGBA8888: return DRM_FORMAT_RGBX8888;
	case DRM_FORMAT_BGRA8888: return DRM_FORMAT_BGRX8888;
	case DRM_FORMAT_ARGB2101010: return DRM_FORMAT_XRGB2101010;
	case DRM_FORMAT_ABGR2101010: return DRM_FORMAT_XBGR2101010;
	default: return fourcc;
	}
}

/* The framebuffer for buf: imported once (PRIME + ADDFB2) and reused on
 * every later flip of the same buffer. *out_fb is a non-owned copy. */
bool tp_kms_import_wlr_buffer(struct tp_kms_backend *b, struct tp_hw_buffer *buf,
	const struct tp_hw_drm_format_set *primary_formats,
	struct tam_kms_fb *out_fb, uint32_t *out_fourcc,
	struct tam_kms_error *err) {
	if (tp_hw_addon_find(&buf->addons, b, &poison_fb_impl)) {
		snprintf(err->message, sizeof(err->message),
			"buffer previously rejected by KMS");
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	struct tp_hw_addon *addon = tp_hw_addon_find(&buf->addons, b, &cached_fb_impl);
	struct tp_kms_cached_fb *c =
		addon ? tp_container_of(addon, c, addon) : NULL;
	if (!c) {
		struct tp_buffer view;
		if (!tp_buffer_resolve(buf, &view) || !view.has_dmabuf) {
			snprintf(err->message, sizeof(err->message),
				"buffer does not expose DMABUF attributes");
			err->code = TAM_KMS_UNSUPPORTED;
			return false;
		}
		struct tp_hw_dmabuf_attributes *attribs = &view.dmabuf;
		uint32_t fmt = attribs->format;
		if (primary_formats && primary_formats->len > 0 &&
				!tp_hw_drm_format_set_has(primary_formats, fmt,
					attribs->modifier)) {
			uint32_t opq = opaque_fourcc(fmt);
			if (opq != fmt && tp_hw_drm_format_set_has(primary_formats,
					opq, attribs->modifier)) {
				fmt = opq;
			}
		}
		bool allow_mod = !b->snap || !b->snap->addfb2_modifiers_known ||
			b->snap->addfb2_modifiers;
		struct tam_kms_dmabuf db = {0};
		db.width = (uint32_t)attribs->width;
		db.height = (uint32_t)attribs->height;
		db.fourcc = fmt;
		db.has_modifier = allow_mod &&
			(attribs->modifier != UINT64_C(0x00ffffffffffffff));
		db.modifier = attribs->modifier;
		db.num_planes = (size_t)attribs->n_planes;
		for (size_t i = 0; i < 4; ++i)
			db.fds[i] = -1;
		for (size_t i = 0; i < db.num_planes && i < 4; ++i) {
			db.fds[i] = attribs->fd[i];
			db.strides[i] = attribs->stride[i];
			db.offsets[i] = attribs->offset[i];
		}
		c = calloc(1, sizeof(*c));
		if (!c) {
			snprintf(err->message, sizeof(err->message), "out of memory");
			err->code = TAM_KMS_IO;
			return false;
		}
		if (b->ops.fb_import_dmabuf(b->ops_ctx, b->drm_fd, &db, &c->fb,
				err) != TAM_KMS_OK) {
			free(c);
			/* Negative FB poison cache (0.7.59): O(1) zero-syscall
			 * rejection on repeat direct-scanout probes. */
			struct tp_kms_poison_fb *p = calloc(1, sizeof(*p));
			if (p) {
				tp_hw_addon_init(&p->addon, &buf->addons, b, &poison_fb_impl);
				tp_list_insert(&b->fb_poison, &p->link);
			}
			return false;
		}
		c->backend = b;
		c->fourcc = fmt;
		tp_hw_addon_init(&c->addon, &buf->addons, b, &cached_fb_impl);
		tp_list_insert(&b->fb_cache, &c->link);
	}
	*out_fb = c->fb;
	out_fb->owned = false;
	if (out_fourcc)
		*out_fourcc = c->fourcc;
	return true;
}

bool tp_kms_create_gamma_blob_from_transform(struct tp_kms_backend *b,
	const struct tp_color_transform *tr, size_t gamma_size,
	struct tam_kms_blob *out_blob, struct tam_kms_error *err) {
	*out_blob = (struct tam_kms_blob){0};
	if (!tr)
		return true; /* NULL transform clears GAMMA_LUT (blob_id = 0). */
	if (gamma_size == 0) {
		snprintf(err->message, sizeof(err->message), "CRTC has gamma_lut_size=0");
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	struct tam_kms_gamma_lut_entry *lut = calloc(gamma_size, sizeof(*lut));
	uint16_t *ramps = calloc(3 * gamma_size, sizeof(uint16_t));
	if (!lut || !ramps) {
		free(lut);
		free(ramps);
		err->code = TAM_KMS_NOMEM;
		err->system_errno = ENOMEM;
		return false;
	}
	if (!tp_color_transform_resample_u16(tr, gamma_size, ramps,
			ramps + gamma_size, ramps + 2 * gamma_size)) {
		free(lut);
		free(ramps);
		err->code = TAM_KMS_UNSUPPORTED;
		return false;
	}
	for (size_t i = 0; i < gamma_size; ++i) {
		lut[i].red = ramps[i];
		lut[i].green = ramps[gamma_size + i];
		lut[i].blue = ramps[2 * gamma_size + i];
	}
	free(ramps);
	enum tam_kms_result rc =
		b->ops.blob_create_gamma(b->ops_ctx, b->drm_fd, lut, gamma_size,
			out_blob, err);
	free(lut);
	return rc == TAM_KMS_OK;
}

bool tp_kms_refresh_snapshot(struct tp_kms_backend *b) {
	struct tam_kms_snapshot *fresh = NULL;
	struct tam_kms_error err;
	enum tam_kms_result rc =
		b->ops.snapshot_read(b->ops_ctx, b->drm_fd, &fresh, &err);
	if (rc != TAM_KMS_OK || !fresh) {
		tam_log_warn("tam_kms: snapshot read failed: %s (errno=%d)",
			err.message, err.system_errno);
		return false;
	}
	if (b->snap)
		b->ops.snapshot_free(b->ops_ctx, b->snap);
	b->snap = fresh;
	b->snapshot_valid = true;
	return true;
}

const struct tam_kms_connector *tp_kms_snap_find_connector(
	const struct tam_kms_snapshot *snap, uint32_t connector_id) {
	if (!snap)
		return NULL;
	for (size_t i = 0; i < snap->connector_count; ++i) {
		if (snap->connectors[i].id == connector_id)
			return &snap->connectors[i];
	}
	return NULL;
}

void tp_kms_rescan_connectors(struct tp_kms_backend *b) {
	if (!b->snapshot_valid && !tp_kms_refresh_snapshot(b))
		return;

	/* Destroy outputs whose connector disappeared or became disconnected. */
	struct tp_kms_output *out, *tmp;
	tp_list_for_each_safe(out, tmp, &b->outputs, link) {
		const struct tam_kms_connector *found =
			tp_kms_snap_find_connector(b->snap, out->connector_id);
		if (!found || found->connection != TAM_KMS_CONN_CONNECTED) {
			tam_log_info("tam_kms: connector %s (id=%u) disconnected",
				out->name, out->connector_id);
			tp_hw_output_destroy(&out->wlr);
		} else {
			tp_kms_output_update_from_snapshot(out, found);
		}
	}

	/* Create and announce newly connected outputs. */
	for (size_t i = 0; i < b->snap->connector_count; ++i) {
		const struct tam_kms_connector *conn = &b->snap->connectors[i];
		if (conn->connection != TAM_KMS_CONN_CONNECTED)
			continue;
		if (tp_kms_find_output(b, conn->id))
			continue;
		struct tp_kms_output *created = tp_kms_output_create(b, conn);
		if (!created)
			continue;
		created->announced = true;
		tp_signal_emit_mutable(&b->wlr.events.new_output, &created->wlr);
	}
}
