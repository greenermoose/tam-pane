/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ipc_private.h"
#include "tam-pane/session.h"

#define TP_IPC_MAX_FIELD 512

/* ---- Reply builders ---- */

static tam_str_t append_window_line(tam_str_t out, const struct tp_server *s,
									const struct tp_client *c) {
	const char *mon = (c->mon && c->mon->output && c->mon->output->name)
						  ? c->mon->output->name
						  : "";
	const char *app_id = tp_client_app_id(c);
	const char *title = tp_client_title(c);
	if (!app_id)
		app_id = "";
	if (!title)
		title = "";
	bool focused = (s->focused_client == c);

	out = tam_str_cat(out, "window\tmonitor=");
	out = tp_ipc_escape_append(out, mon);
	/* Only the empty frame of a program that is starting says so. */
	if (tp_launch_is_frame(c))
		out = tam_str_cat(out, "\tloading=1");
	out = tam_str_cat_printf(
		out,
		"\tid=0x%llx\tpid=%d\ttags=%u\tfocused=%d\tfloating=%d\tfullscreen=%d"
		"\tpinned=%d\tscratchpad=%d\txwayland=%d\tx=%d\ty=%d\tw=%d\th=%d",
		(unsigned long long)c->id, tp_client_pid(c), c->tags, focused ? 1 : 0,
		c->floating ? 1 : 0, c->fullscreen ? 1 : 0, c->pinned ? 1 : 0,
		c->scratchpad ? 1 : 0, 0, c->geom.x,
		c->geom.y, c->geom.w, c->geom.h);
	if (c->swallowed_by)
		out = tam_str_cat_printf(out, "\tswallowed_by=0x%llx",
								 (unsigned long long)c->swallowed_by->id);
	out = tam_str_cat(out, "\tapp_id=");
	out = tp_ipc_escape_append_capped(out, app_id, TP_IPC_MAX_FIELD);
	out = tam_str_cat(out, "\ttitle=");
	out = tp_ipc_escape_append_capped(out, title, TP_IPC_MAX_FIELD);
	return tam_str_cat_len(out, "\n", 1);
}

tam_str_t tp_ipc_build_version(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\nversion\tversion=");
	out = tp_ipc_escape_append(out, TP_VERSION);
	out = tam_str_cat(out, "\tsocket=");
	out = tp_ipc_escape_append(out, s->socket ? s->socket : "");
	out = tam_str_cat(out, "\tdisplay=");
	return tam_str_cat(out, "\nEND\n");
}

tam_str_t tp_ipc_build_monitors(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		const char *name =
			(m->output && m->output->name) ? m->output->name : "";
		const char *desc = "";
		if (m->output && m->output->description && *m->output->description)
			desc = m->output->description;
		else if (m->output && m->output->model && *m->output->model)
			desc = m->output->model;
		int dpms = (m->output && !m->output->enabled) ? 0 : 1;
		int enabled = m->disabled ? 0 : 1;
		float scale = m->output ? m->output->scale : 1.0f;
		int phys_w = m->output ? m->output->width : m->area.w;
		int phys_h = m->output ? m->output->height : m->area.h;
		int refresh = m->output ? m->output->refresh : 0;
		int transform = m->output ? (int)m->output->transform : 0;
		tp_tags_t cur = tp_tagview_current(&m->view);
		tp_tags_t prev = m->view.slot[m->view.cur ^ 1u];
		out = tam_str_cat(out, "monitor\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_printf(
			out,
			"\tx=%d\ty=%d\tw=%d\th=%d\tphys_w=%d\tphys_h=%d\trefresh=%d\ttransform=%d"
			"\tusable_x=%d\tusable_y=%d\tusable_w=%d\tusable_h=%d"
			"\tscale=%.2f\ttags=%u\tprev_tags=%u\tfocused=%d\tlayout=%s\tdpms=%d\tdescription=",
			m->area.x, m->area.y, m->area.w, m->area.h, phys_w, phys_h, refresh,
			transform, m->usable.x, m->usable.y, m->usable.w, m->usable.h,
			scale, cur, prev, s->selmon == m ? 1 : 0,
			tp_layout_kind_name(tp_monitor_layout(m)->kind), dpms);
		out = tp_ipc_escape_append(out, desc);
		out = tam_str_cat_printf(out, "\tenabled=%d\n", enabled);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_windows(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_client *c;
	tp_list_for_each(c, &s->clients, link) {
		if (!c->mapped)
			continue;
		out = append_window_line(out, s, c);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_focused(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_client *c = tp_focused(s);
	if (c && c->mapped)
		out = append_window_line(out, s, c);
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_tags(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		tp_tags_t occupied = 0;
		struct tp_client *c;
		tp_list_for_each(c, &s->clients, link) {
			if (c->mapped && c->mon == m && !c->scratchpad)
				occupied |= c->tags;
		}
		const char *name =
			(m->output && m->output->name) ? m->output->name : "";
		out = tam_str_cat(out, "tag\tmonitor=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_printf(
			out, "\tview=%u\tprev_view=%u\toccupied=%u\tfocused=%d\n",
			tp_tagview_current(&m->view), m->view.slot[m->view.cur ^ 1u],
			occupied, s->selmon == m ? 1 : 0);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

static bool desktop_list_window(const struct tp_client *c, const char **local) {
	*local = NULL;
	if (!c->mapped || (c->scratchpad && !c->scratchpad_visible))
		return false;
	if (c->scratchpad || (c->floating && c->pinned)) {
		if (!c->mon || !tp_client_visible(c))
			return false;
		*local = c->mon->output->name;
		return true;
	}
	return c->tags != 0;
}

tam_str_t tp_ipc_build_desktop(struct tp_server *s) {
	enum { WINDOW_LIMIT = 128 };
	struct tp_client *c;
	tp_tags_t occupied = 0, omitted = 0;
	unsigned int total = 0;
	const char *local;
	tp_list_for_each(c, &s->clients, link) {
		if (!desktop_list_window(c, &local))
			continue;
		total++;
		if (!local) {
			occupied |= c->tags;
			if (total > WINDOW_LIMIT)
				omitted |= c->tags;
		}
	}
	tam_str_t out = tam_str_new("OK\n");
	const char *mode = s->desktop_outputs < 2 ? "-" :
		s->desktop_mode == TP_DESKTOP_TUPLE ? "T" :
		s->desktop_mode == TP_DESKTOP_MIRROR ? "M" : "W";
	out = tam_str_cat_printf(out, "desktop\t%s\t%u\t%u\t%u\t%u\n",
		mode, tp_desktop_count(s), s->desktop_outputs, occupied, omitted);
	struct tp_monitor *focus_mon =
		(s->focused_layer && s->focused_layer->mon) ? s->focused_layer->mon :
		(s->focused_client && s->focused_client->mon) ? s->focused_client->mon :
		s->selmon;
	struct tp_monitor *pointer_mon =
		s->cursor ? tp_monitor_at(s, s->cursor->x, s->cursor->y) : NULL;
	for (unsigned int i = 0; out && i < s->desktop_outputs; i++) {
		struct tp_monitor *m = tp_desktop_output(s, i);
		unsigned int flags = (m == focus_mon ? 1u : 0u) |
			(m == pointer_mon ? 2u : 0u);
		out = tam_str_cat(out, "output\t");
		out = tp_ipc_escape_append(out, m->output->name);
		out = tam_str_cat_printf(out, "\t%u\t%u\n", tp_desktop_selection(m), flags);
	}
	unsigned int windows = 0;
	tp_list_for_each(c, &s->clients, link) {
		if (!out || windows == WINDOW_LIMIT)
			break;
		if (!desktop_list_window(c, &local))
			continue;
		const char *title = tp_client_title(c);
		if (!title || !*title)
			title = tp_client_app_id(c);
		char label[145];
		snprintf(label, sizeof(label), "%.144s", title && *title ? title : "Untitled window");
		out = tam_str_cat_printf(out, "window\t%u\t", local ? 0 : c->tags);
		out = tp_ipc_escape_append(out, local ? local : "");
		out = tam_str_cat(out, "\t");
		out = tp_ipc_escape_append(out, label);
		out = tam_str_cat(out, "\n");
		windows++;
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_cursor(struct tp_server *s) {
	int x = 0, y = 0;
	const char *mon_name = "";
	if (s->cursor) {
		x = (int)s->cursor->x;
		y = (int)s->cursor->y;
		struct tp_monitor *m = tp_monitor_at(s, s->cursor->x, s->cursor->y);
		if (m && m->output && m->output->name)
			mon_name = m->output->name;
	}
	tam_str_t out = tam_str_new("OK\ncursor\t");
	out = tam_str_cat_printf(out, "x=%d\ty=%d\tmonitor=", x, y);
	out = tp_ipc_escape_append(out, mon_name);
	return tam_str_cat(out, "\nEND\n");
}

struct bind_iter_ctx {
	tam_str_t out;
};

static void append_mods(tam_str_t *outp, uint32_t mods) {
	if (!*outp)
		return;
	if (mods == 0) {
		*outp = tam_str_cat(*outp, "none");
		return;
	}
	bool first = true;
	static const struct {
		uint32_t bit;
		const char *name;
	} table[] = {
		{TP_MOD_META, "Meta"},
		{TP_MOD_CTRL, "Ctrl"},
		{TP_MOD_ALT, "Alt"},
		{TP_MOD_SHIFT, "Shift"},
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
		if (mods & table[i].bit) {
			if (!first)
				*outp = tam_str_cat_len(*outp, "+", 1);
			*outp = tam_str_cat(*outp, table[i].name);
			first = false;
			if (!*outp)
				return;
		}
	}
}

static void on_each_bind(const struct tp_lua_bind_info *info, void *userdata) {
	struct bind_iter_ctx *ctx = userdata;
	if (!ctx->out)
		return;
	char key_name[64];
	if (info->keycode > 0) {
		snprintf(key_name, sizeof(key_name), "code:%u", info->keycode);
	} else if (tam_keysym_to_name(info->sym, key_name, sizeof(key_name)) < 0) {
		snprintf(key_name, sizeof(key_name), "0x%x", (unsigned)info->sym);
	}

	ctx->out = tam_str_cat(ctx->out, "bind\tmods=");
	append_mods(&ctx->out, info->mods);
	ctx->out = tam_str_cat(ctx->out, "\tkey=");
	ctx->out = tp_ipc_escape_append(ctx->out, key_name);
	ctx->out = tam_str_cat_printf(ctx->out, "\tlocked=%d\taction=",
								  info->allow_locked ? 1 : 0);
	if (info->is_lua)
		ctx->out = tam_str_cat(ctx->out, "lua");
	else
		ctx->out = tp_ipc_format_action(ctx->out, &info->action);
	if (info->desc[0]) {
		ctx->out = tam_str_cat(ctx->out, "\tdesc=");
		ctx->out = tp_ipc_escape_append(ctx->out, info->desc);
	}
	ctx->out = tam_str_cat_len(ctx->out, "\n", 1);
}

tam_str_t tp_ipc_build_binds(const struct tp_server *s) {
	struct bind_iter_ctx ctx = {.out = tam_str_new("OK\n")};
	if (s->lua)
		tp_lua_for_each_bind(s->lua, on_each_bind, &ctx);
	size_t n = tp_actions_count(&s->actions);
	for (size_t i = 0; i < n && ctx.out; i++) {
		const struct tam_action_entry *e = tp_actions_get(&s->actions, i);
		if (!tp_actions_entry_is_compositor(e))
			continue;
		for (size_t ti = 0; ti < e->trigger_count && ctx.out; ti++) {
			const struct tam_action_trigger *t = &e->triggers[ti];
			if (t->kind != TAM_ACTION_TRIGGER_CHORD)
				continue;
			if (tp_actions_chord_conflicted(&s->actions, e->id, &t->chord))
				continue;
			char key_name[64];
			if (t->chord.keycode > 0) {
				snprintf(key_name, sizeof(key_name), "code:%u",
						 t->chord.keycode);
			} else if (tam_keysym_to_name(t->chord.keysym, key_name,
										  sizeof(key_name)) < 0) {
				snprintf(key_name, sizeof(key_name), "0x%x",
						 (unsigned)t->chord.keysym);
			}
			ctx.out = tam_str_cat(ctx.out, "bind\tmods=");
			append_mods(&ctx.out, tp_actions_mods_to_tp(t->chord.mods));
			ctx.out = tam_str_cat(ctx.out, "\tkey=");
			ctx.out = tp_ipc_escape_append(ctx.out, key_name);
			ctx.out = tam_str_cat(ctx.out, "\tlocked=0\taction=action:");
			ctx.out = tp_ipc_escape_append(ctx.out, e->id ? e->id : "");
			if (e->title && e->title[0]) {
				ctx.out = tam_str_cat(ctx.out, "\tdesc=");
				ctx.out = tp_ipc_escape_append(ctx.out, e->title);
			}
			ctx.out = tam_str_cat_len(ctx.out, "\n", 1);
		}
	}
	return tam_str_cat(ctx.out, "END\n");
}

tam_str_t tp_ipc_build_actions(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	size_t count = tp_actions_count(&s->actions);
	size_t conflicts = tp_actions_conflict_count(&s->actions);
	out = tam_str_cat(out, "actions\tsha256=");
	out = tp_ipc_escape_append(out, tp_actions_sha256(&s->actions));
	out = tam_str_cat_printf(out, "\tcount=%zu\tconflicts=%zu\n", count,
							 conflicts);
	for (size_t i = 0; i < count && out; i++) {
		const struct tam_action_entry *e = tp_actions_get(&s->actions, i);
		char triggers[512];
		tp_actions_format_triggers(e, triggers, sizeof(triggers));
		out = tam_str_cat(out, "action\tid=");
		out = tp_ipc_escape_append(out, e->id ? e->id : "");
		out = tam_str_cat(out, "\ttitle=");
		out = tp_ipc_escape_append(out, (e->title && e->title[0]) ? e->title
																  : (e->id ? e->id : ""));
		out = tam_str_cat(out, "\tcontext=");
		out = tp_ipc_escape_append(out, e->context ? e->context : "");
		out = tam_str_cat_printf(out, "\tkind=%s\tdisabled=%d\ttriggers=",
								 tp_actions_kind_name(e->kind),
								 e->disabled ? 1 : 0);
		out = tp_ipc_escape_append(out, triggers);
		out = tam_str_cat(out, "\tfile=");
		out = tp_ipc_escape_append(out, e->file ? e->file : "");
		out = tam_str_cat_printf(out, "\tline=%u\n", e->line);
	}
	for (size_t i = 0; i < conflicts && out; i++) {
		const struct tp_action_conflict *cf =
			tp_actions_conflict_get(&s->actions, i);
		out = tam_str_cat(out, "conflict\tid=");
		out = tp_ipc_escape_append(out, cf->id);
		out = tam_str_cat(out, "\tchord=");
		out = tp_ipc_escape_append(out, cf->chord_str);
		out = tam_str_cat(out, "\tfile=");
		out = tp_ipc_escape_append(out, cf->file);
		out = tam_str_cat_printf(out, "\tline=%u\tlua_desc=", cf->line);
		out = tp_ipc_escape_append(out, cf->lua_desc);
		out = tam_str_cat_len(out, "\n", 1);
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_keyboards(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_hw_keyboard *seat_kb = s->kb_group ? &s->kb_group->keyboard : NULL;
	struct tp_hw_keyboard *group_kb = s->kb_group ? &s->kb_group->keyboard : NULL;
	struct tp_keyboard *k;
	bool first = true;
	tp_list_for_each(k, &s->keyboards, link) {
		if (!k->wlr)
			continue;
		struct tp_hw_keyboard *state_kb = (k->grouped && group_kb) ? group_kb : k->wlr;
		const char *name = k->wlr->base.name ? k->wlr->base.name : "";
		uint32_t group = state_kb->modifiers.group;
		const char *active_keymap = "";
		tam_str_t layouts = tam_str_new("");
		if (tam_keymap_num_groups(&s->tam_keymap) > 0) {
			uint32_t num = tam_keymap_num_groups(&s->tam_keymap);
			if (group >= num)
				group = 0;
			active_keymap = tam_keymap_group_name(&s->tam_keymap, group);
			for (uint32_t i = 0; i < num; i++) {
				if (i > 0)
					layouts = tam_str_cat_len(layouts, ",", 1);
				layouts = tam_str_cat(
					layouts, tam_keymap_group_name(&s->tam_keymap, i));
			}
		}
		bool is_main = (k->wlr == seat_kb) ||
					   (k->grouped && group_kb && seat_kb == group_kb && first);
		out = tam_str_cat(out, "keyboard\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat(out, "\tlayout=");
		out = tp_ipc_escape_append(out, layouts ? layouts : "");
		out = tam_str_cat(out, "\tactive_keymap=");
		out = tp_ipc_escape_append(out, active_keymap);
		out = tam_str_cat_printf(out, "\tactive_layout_index=%u\tmain=%d\n",
								 group, is_main ? 1 : 0);
		first = false;
		tam_str_free(layouts);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_devices(const struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	struct tp_input_device *d;
	tp_list_for_each(d, &s->input_devices, link) {
		if (!d->wlr)
			continue;
		const char *type = tp_input_device_kind_name(d->kind);
		const char *name = d->name[0] ? d->name
			: (d->wlr->name ? d->wlr->name : "");
		out = tam_str_cat(out, "device\ttype=");
		out = tp_ipc_escape_append(out, type);
		out = tam_str_cat(out, "\tname=");
		out = tp_ipc_escape_append(out, name);
		out = tam_str_cat_len(out, "\n", 1);
		if (!out)
			return NULL;
	}
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_chord(const struct tp_server *s) {
	const struct tp_chord_state *st = &s->chord;
	char cbuf[64];
	tp_chord_format(st->mods, st->sym, cbuf, sizeof(cbuf));
	tam_str_t out = tam_str_new("OK\nchord\tmode=");
	out = tp_ipc_escape_append(out, tp_chord_mode_name(st->mode));
	out = tam_str_cat(out, "\tchord=");
	out = tp_ipc_escape_append(out, cbuf);
	out = tam_str_cat(out, "\tfilter=");
	out = tp_ipc_escape_append(out, st->filter);
	out = tam_str_cat_printf(out, "\tmatches=%zu\tselected=%zu\n",
							 st->filtered_len, st->selected);
	return tam_str_cat(out, "END\n");
}

bool tp_ipc_locker_running(struct tp_server *s) {
	return tp_native_locker_running(s);
}

tam_str_t tp_ipc_build_lock_state(struct tp_server *s) {
	size_t outputs = 0;
	struct tp_monitor *m;
	tp_list_for_each(m, &s->monitors, link) {
		if (m->output && m->output->enabled)
			outputs++;
	}
	bool given = tp_session_is_released(s->session);
	bool locked = s->locked || given;
	size_t surfaces = given ? outputs : tp_session_lock_mapped_surface_count(s);
	bool active = given || tp_native_lock_has_owner(s);
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(
		out,
		"lock\tlocked=%d\tactive=%d\tlocker_running=%d\tsurfaces=%zu\toutputs=%zu\n",
		locked ? 1 : 0, active ? 1 : 0,
		tp_ipc_locker_running(s) ? 1 : 0,
		surfaces, outputs);
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_gamma(struct tp_server *s) {
	uint32_t temp = s->gamma_temp ? s->gamma_temp : TP_GAMMA_TEMP_IDENTITY;
	int enabled = (temp != TP_GAMMA_TEMP_IDENTITY) ? 1 : 0;
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(out, "gamma\ttemperature=%u\tenabled=%d\n", temp,
							 enabled);
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_freeze(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	out = tam_str_cat_printf(out, "freeze\tactive=%d\n", s->frozen ? 1 : 0);
	return tam_str_cat(out, "END\n");
}

tam_str_t tp_ipc_build_visuals(struct tp_server *s) {
	tam_str_t out = tam_str_new("OK\n");
	if (!out)
		return NULL;
	struct tp_visuals_stats st;
	tp_visuals_get_stats(s, &st);
	out = tam_str_cat_printf(
		out,
		"visuals\tactive=%d\tgles2=%d\tcorner_radius=%d\tshadow=%d\t"
		"shadow_radius=%d\tblur=%d\tblur_radius=%d\tblur_passes=%d\t"
		"blur_panels=%d\tblur_ops=%llu\tanimations=%d\tanimations_active=%d\t"
		"animations_on_battery=%d\ton_battery=%d\tanimation_duration_ms=%d\t"
		"animation_curve=%s\tactive_animations=%u\tframes_visual=%llu\t"
		"frames_plain=%llu\n",
		st.active ? 1 : 0, st.gles2 ? 1 : 0, s->settings.corner_radius,
		s->settings.shadow_enabled ? 1 : 0, s->settings.shadow_radius,
		s->settings.blur_enabled ? 1 : 0, s->settings.blur_radius,
		s->settings.blur_passes, s->settings.blur_panels ? 1 : 0,
		(unsigned long long)st.blur_ops,
		s->settings.animations_enabled ? 1 : 0, st.animations_active ? 1 : 0,
		s->settings.animations_on_battery ? 1 : 0, st.on_battery ? 1 : 0,
		s->settings.animation_duration_ms,
		tp_visuals_curve_name(s->settings.animation_curve),
		(unsigned)st.active_animations, (unsigned long long)st.frames_visual,
		(unsigned long long)st.frames_plain);
	return tam_str_cat(out, "END\n");
}
