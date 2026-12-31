/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Compositor dispatcher actions and key-binding bridge.
 *
 * Key bindings live in Lua (src/lua_bindings.c, seeded with defaults on
 * startup and customizable in init.lua). This module implements the C actions
 * that tp.dsp.* dispatchers invoke.
 */
#include "tam-pane/bindings.h"
#include "tam-pane/actions.h"
#include "tam-pane/capture.h"
#include "tam-pane/chord.h"
#include "tam-pane/chord_overlay.h"
#include "tam-pane/client.h"
#include "tam-pane/focus.h"
#include "tam-pane/gamma.h"
#include "tam-pane/input.h"
#include "tam-pane/ipc.h"
#include "tam-pane/layout/arrange.h"
#include "tam-pane/layout/layout.h"
#include "tam-pane/lua.h"
#include "tam-pane/monitor.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/output_power.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/spawn.h"
#include "tam-pane/visuals.h"
#include "tam-pane/wire/ime.h"
#include "tam-pane/workspace.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>

static bool contains_icase(const char *haystack, const char *needle) {
	if (!haystack || !needle || !*needle)
		return false;
	size_t nlen = strlen(needle);
	for (const char *p = haystack; *p; p++) {
		size_t i = 0;
		while (i < nlen && p[i] &&
			   tolower((unsigned char)p[i]) ==
				   tolower((unsigned char)needle[i]))
			i++;
		if (i == nlen)
			return true;
	}
	return false;
}

static void focus_app_by_name(struct tp_server *s, const char *name) {
	if (!s || !name || !*name)
		return;
	struct tp_client *match = NULL;
	struct tp_client *agent_match = NULL;
	struct tp_client *c;
	tp_list_for_each(c, &s->focus_stack, flink) {
		if (!c->mapped)
			continue;
		const char *app_id = tp_client_app_id(c);
		const char *title = tp_client_title(c);
		if (app_id && contains_icase(app_id, name)) {
			match = c;
			break;
		}
		if (!agent_match && app_id &&
			strcmp(app_id, "org.tamlinux.agent") == 0 && title &&
			contains_icase(title, name)) {
			agent_match = c;
		}
	}
	if (!match)
		match = agent_match;
	if (!match)
		return;
	if (tp_desktop_reveal(match))
		tp_focus(s, match);
}


static struct tp_client *resolve_client(struct tp_server *s,
										uint64_t target_id) {
	if (target_id != 0)
		return tp_client_by_id(s, target_id);
	return tp_focused(s);
}

void tp_action_run(struct tp_server *s, const struct tp_action *act) {
	if (!s || !act)
		return;

	switch (act->kind) {
	case TP_ACT_SPAWN: {
		if (!act->append_target) {
			tp_spawn(act->cmd);
			break;
		}
		struct tp_client *c = tp_focused(s);
		if (c) {
			char command[sizeof(act->cmd) + 32];
			snprintf(command, sizeof(command), "%s --target 0x%llx",
					 act->cmd, (unsigned long long)c->id);
			tp_spawn(command);
		}
		break;
	}
	case TP_ACT_TERMINAL:
		tp_spawn(s->settings.terminal);
		break;
	case TP_ACT_CLOSE: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_close(c);
		break;
	}
	case TP_ACT_QUIT:
		tp_server_quit(s);
		break;
	case TP_ACT_FOCUS:
		tp_focus_cycle(s, act->dir);
		break;
	case TP_ACT_SWAP: {
		struct tp_client *c = tp_focused(s);
		if (!c || !c->mon || c->floating || c->fullscreen)
			break;
		if (c->mon->arrange_dirty)
			tp_arrange_flush(s);
		if (tp_layout_swap_dir(tp_monitor_layout(c->mon), c,
							   (enum tp_dir)act->dir))
			tp_arrange(c->mon);
		break;
	}
	case TP_ACT_MOVE: {
		struct tp_client *c = tp_focused(s);
		if (!c || !c->mon || c->floating || c->fullscreen)
			break;
		if (c->mon->arrange_dirty)
			tp_arrange_flush(s);
		if (tp_layout_move_dir(tp_monitor_layout(c->mon), c,
							   (enum tp_dir)act->dir, s->settings.split_ratio))
			tp_arrange(c->mon);
		break;
	}
	case TP_ACT_RESIZE: {
		struct tp_client *c = tp_focused(s);
		if (!c || !c->mon || c->fullscreen)
			break;
		enum tp_dir dir = (enum tp_dir)act->dir;
		int32_t step = act->step > 0 ? act->step : s->settings.resize_step;
		if (c->floating) {
			tp_client_resize_floating(c, dir, step);
			break;
		}
		if (c->mon->arrange_dirty)
			tp_arrange_flush(s);
		if (tp_layout_resize(tp_monitor_layout(c->mon), c, dir, step))
			tp_arrange(c->mon);
		break;
	}
	case TP_ACT_TOGGLE_FLOAT: {
		struct tp_client *c = tp_focused(s);
		if (c)
			tp_client_set_floating(c, !c->floating);
		break;
	}
	case TP_ACT_TOGGLE_FULLSCREEN: {
		struct tp_client *c = tp_focused(s);
		if (c)
			tp_client_set_fullscreen(c, !c->fullscreen);
		break;
	}
	case TP_ACT_TAG_VIEW:
	case TP_ACT_TAG_TOGGLE_VIEW:
		tp_desktop_key(s, act->tag, act->kind == TP_ACT_TAG_TOGGLE_VIEW);
		break;
	case TP_ACT_TAG_MOVE: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_set_tags(c, tp_tag_mask(act->tag));
		break;
	}
	case TP_ACT_TAG_ADD: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_set_tags(c, c->tags | tp_tag_mask(act->tag));
		break;
	}
	case TP_ACT_TAG_TOGGLE_CLIENT: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_toggle_tags(c, tp_tag_mask(act->tag));
		break;
	}
	case TP_ACT_TAG_BACK:
		tp_desktop_back(s->selmon);
		break;
	case TP_ACT_MONITOR_FOCUS: {
		struct tp_monitor *m = tp_monitor_cycle(s, act->dir);
		if (m)
			tp_monitor_focus(s, m);
		break;
	}
	case TP_ACT_MONITOR_MOVE: {
		struct tp_client *c = tp_focused(s);
		struct tp_monitor *m = tp_monitor_cycle(s, act->dir);
		if (c && m)
			tp_client_set_monitor(c, m, false);
		break;
	}
	case TP_ACT_RELOAD:
		tp_server_request_reload(s);
		break;
	case TP_ACT_LAYOUT_SET:
		if (s->selmon) {
			tp_pointer_cancel_grab(s, NULL);
			if (tp_layout_set_kind(tp_monitor_layout(s->selmon),
								   (enum tp_layout_kind)act->dir))
				tp_arrange(s->selmon);
		}
		break;
	case TP_ACT_LAYOUT_CYCLE:
		if (s->selmon) {
			tp_pointer_cancel_grab(s, NULL);
			tp_layout_cycle(tp_monitor_layout(s->selmon), act->dir);
			tp_arrange(s->selmon);
		}
		break;
	case TP_ACT_LAYOUT_NMASTER:
		if (s->selmon) {
			if (tp_layout_adjust_nmaster(tp_monitor_layout(s->selmon),
										 act->dir))
				tp_arrange(s->selmon);
		}
		break;
	case TP_ACT_SCRATCHPAD_TOGGLE:
		tp_scratchpad_toggle(s);
		break;
	case TP_ACT_SCRATCHPAD_MOVE: {
		struct tp_client *c = tp_focused(s);
		if (c)
			tp_client_scratchpad_move(c);
		break;
	}
	case TP_ACT_CHORD_TOGGLE:
		if (tp_chord_is_composing(&s->chord)) {
			if (tp_chord_cancel(&s->chord)) {
				tp_chord_overlay_update(s);
				tp_events_emit_chord(s, TP_EVENT_CHORD_CANCEL, NULL, NULL);
			}
		} else if (!s->locked && tp_chord_open(&s->chord, s->lua, false)) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_START, NULL, NULL);
		}
		break;
	case TP_ACT_CHORD_CANCEL:
		if (tp_chord_cancel(&s->chord)) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_CANCEL, NULL, NULL);
		}
		break;
	case TP_ACT_DPMS: {
		struct tp_monitor *m = tp_monitor_by_name(s, act->cmd);
		if (m && m->output)
			tp_output_power_set(s, m->output, act->dir != 0);
		break;
	}
	case TP_ACT_FOCUS_APP:
		focus_app_by_name(s, act->cmd);
		break;
	case TP_ACT_KEYBOARD_NEXT:
		tp_keyboard_next_layout(s, act->cmd[0] ? act->cmd : NULL);
		break;
	case TP_ACT_FOCUS_DIR:
		tp_focus_dir(s, (enum tp_dir)act->dir);
		break;
	case TP_ACT_SEND_KEY:
		tp_keyboard_send_key(s, act->mods, act->sym);
		break;
	case TP_ACT_CAPTURE:
		tp_capture_launch(s, act->cmd);
		break;
	case TP_ACT_MONITOR_SCALE:
		tp_monitor_set_scale(s, act->cmd[0] ? act->cmd : NULL, act->scale);
		break;
	case TP_ACT_MONITOR_MODE:
		tp_monitor_set_mode(s, act->cmd[0] ? act->cmd : NULL, act->mode_w,
							act->mode_h, act->mode_refresh, NULL, 0);
		break;
	case TP_ACT_MOUSE_MOVE:
	case TP_ACT_MOUSE_RESIZE:
		break;
	case TP_ACT_GAMMA:
		tp_gamma_set(s, act->gamma_temp ? act->gamma_temp
										: TP_GAMMA_TEMP_IDENTITY);
		break;
	case TP_ACT_FREEZE:
		if (act->dir != 0)
			tp_capture_freeze(s);
		else
			tp_capture_unfreeze(s);
		break;
	case TP_ACT_MONITOR_ENABLE:
		tp_monitor_set_enabled(s, act->cmd[0] ? act->cmd : NULL, act->dir != 0,
							   NULL, 0);
		break;
	case TP_ACT_PIN: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_set_pinned(c, act->dir < 0 ? !c->pinned : act->dir != 0);
		break;
	}
	case TP_ACT_FLOAT_SET: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_set_floating(c,
								   act->dir < 0 ? !c->floating : act->dir != 0);
		break;
	}
	case TP_ACT_RESIZE_EXACT: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_resize_exact(c, act->mode_w, act->mode_h);
		break;
	}
	case TP_ACT_MOVE_EXACT: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_move_exact(c, act->pos_x, act->pos_y);
		break;
	}
	case TP_ACT_CENTER: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_center(c);
		break;
	}
	case TP_ACT_RAISE: {
		struct tp_client *c = resolve_client(s, act->target_id);
		if (c)
			tp_client_raise(c);
		break;
	}
	}
}

enum tp_action_run_kind tp_actions_run_id(struct tp_server *s, const char *id,
										  uint64_t window_id,
										  const char **text_status_out,
										  char *err, size_t err_size) {
	if (text_status_out)
		*text_status_out = NULL;
	if (!s || !id || !*id) {
		if (err && err_size > 0)
			snprintf(err, err_size, "missing action id");
		return TP_ACTION_RUN_NOT_FOUND;
	}
	const struct tam_action_entry *e = tp_actions_find_id(&s->actions, id);
	if (!e) {
		if (err && err_size > 0)
			snprintf(err, err_size, "unknown action");
		return TP_ACTION_RUN_NOT_FOUND;
	}
	if (e->disabled) {
		if (err && err_size > 0)
			snprintf(err, err_size, "action is disabled");
		return TP_ACTION_RUN_DISABLED;
	}

	switch (e->kind) {
	case TAM_ACTION_TEXT: {
		enum tp_wire_ime_insert_result res;
		if (s->locked) {
			res = TP_WIRE_IME_LOCKED;
		} else {
			struct tp_client *focused = tp_focused(s);
			if (window_id != 0 && (!focused || focused->id != window_id)) {
				res = TP_WIRE_IME_FOCUS_CHANGED;
			} else if (!focused) {
				res = TP_WIRE_IME_NO_FOCUS;
			} else {
				res = tp_native_ime_insert(s, focused,
										   e->text ? e->text : "", e->text_len);
			}
		}
		if (text_status_out)
			*text_status_out = tp_wire_ime_insert_result_name(res);
		return TP_ACTION_RUN_TEXT_RESULT;
	}
	case TAM_ACTION_TEMPLATE:
		if (err && err_size > 0)
			snprintf(err, err_size, "template actions require tam-input");
		return TP_ACTION_RUN_UNSUPPORTED;
	case TAM_ACTION_FORWARD: {
		if (s->locked) {
			if (err && err_size > 0)
				snprintf(err, err_size, "session is locked");
			return TP_ACTION_RUN_LOCKED;
		}
		if (window_id != 0) {
			struct tp_client *focused = tp_focused(s);
			if (!focused || focused->id != window_id) {
				if (err && err_size > 0)
					snprintf(err, err_size, "focused window changed");
				return TP_ACTION_RUN_FAILED;
			}
		}
		uint32_t mods = tp_actions_mods_to_tp(e->forward.mods);
		tp_keysym_t sym = e->forward.keysym;
		if (e->forward.keycode != 0 && sym == TP_KEYSYM_NoSymbol &&
			e->forward.keycode >= 8) {
			sym = tam_keymap_key_sym_by_level(&s->tam_keymap,
											  e->forward.keycode - 8,
											  s->tam_kb_state.group, 0u);
		}
		if (!tp_keyboard_send_key(s, mods, sym)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "could not send key");
			return TP_ACTION_RUN_FAILED;
		}
		return TP_ACTION_RUN_RAN;
	}
	case TAM_ACTION_COMMAND: {
		if (s->locked) {
			if (err && err_size > 0)
				snprintf(err, err_size, "session is locked");
			return TP_ACTION_RUN_LOCKED;
		}
		if (!e->argv || e->argc == 0 || !e->argv[0] || !e->argv[0][0]) {
			if (err && err_size > 0)
				snprintf(err, err_size, "empty action command");
			return TP_ACTION_RUN_FAILED;
		}
		if (strcmp(e->argv[0], "exec") == 0) {
			if (e->argc < 2) {
				if (err && err_size > 0)
					snprintf(err, err_size, "exec requires a program");
				return TP_ACTION_RUN_FAILED;
			}
			tp_spawn_argv(&e->argv[1]);
			return TP_ACTION_RUN_RAN;
		}
		/* Try compositor dispatcher first (e.g. "close", "focus next"). */
		char joined[512];
		size_t pos = 0;
		bool fits = true;
		joined[0] = '\0';
		for (size_t i = 0; i < e->argc; i++) {
			int w = snprintf(joined + pos, sizeof(joined) - pos, "%s%s",
							 i > 0 ? " " : "", e->argv[i]);
			if (w < 0 || pos + (size_t)w >= sizeof(joined)) {
				fits = false;
				break;
			}
			pos += (size_t)w;
		}
		if (fits) {
			struct tp_action act;
			char mon_name[128] = {0};
			if (tp_ipc_parse_dispatch(joined, &act, mon_name, sizeof(mon_name),
									  NULL, 0)) {
				tp_action_run(s, &act);
				return TP_ACTION_RUN_RAN;
			}
		}
		tp_spawn_argv(e->argv);
		return TP_ACTION_RUN_RAN;
	}
	}
	if (err && err_size > 0)
		snprintf(err, err_size, "unsupported action kind");
	return TP_ACTION_RUN_UNSUPPORTED;
}

static bool client_is_terminal(const struct tp_client *c) {
	const char *app_id = c ? tp_client_app_id(c) : NULL;
	if (!app_id || !*app_id)
		return false;
	char cls[256];
	size_t n = strlen(app_id);
	if (n >= sizeof(cls))
		n = sizeof(cls) - 1;
	for (size_t i = 0; i < n; i++)
		cls[i] = (char)tolower((unsigned char)app_id[i]);
	cls[n] = '\0';

	if (strcmp(cls, "tam-last") == 0 ||
	    strcmp(cls, "foot") == 0 ||
	    strcmp(cls, "org.codeberg.dnkl.foot") == 0 ||
	    strcmp(cls, "kitty") == 0 ||
	    strcmp(cls, "alacritty") == 0 ||
	    strcmp(cls, "wezterm") == 0 ||
	    strcmp(cls, "ghostty") == 0 ||
	    strcmp(cls, "konsole") == 0 ||
	    strcmp(cls, "xterm") == 0 ||
	    strcmp(cls, "urxvt") == 0 ||
	    strcmp(cls, "st") == 0)
		return true;
	return strncmp(cls, "org.tamlinux.", 13) == 0 ||
	       strncmp(cls, "tui.", 4) == 0;
}

static void action_notice(const char *summary, const char *body) {
	if (!summary)
		summary = "Keyboard action";
	if (!body)
		body = "";
	tam_log_warn("action: %s: %s", summary, body);
	const char *dbus = getenv("DBUS_SESSION_BUS_ADDRESS");
	if (!dbus || !*dbus)
		return;
	const char *argv[] = {
		"notify-send", "-a", "tam-pane", "-u", "low", "-t", "4000",
		summary, body, NULL,
	};
	tp_spawn_argv(argv);
}

void tp_actions_run_interactive(struct tp_server *s, const char *id) {
	const char *text_status = NULL;
	char err[256] = {0};
	enum tp_action_run_kind rk =
		tp_actions_run_id(s, id, 0, &text_status, err, sizeof(err));
	if (rk == TP_ACTION_RUN_RAN)
		return;
	if (rk != TP_ACTION_RUN_TEXT_RESULT) {
		action_notice("Action not run",
					  err[0] ? err : "Action could not be executed");
		return;
	}
	if (text_status && strcmp(text_status, "inserted") == 0)
		return;

	if (text_status &&
		(strcmp(text_status, "terminal-multiline") == 0 ||
		 strcmp(text_status, "no-editor") == 0)) {
		struct tp_client *focused = tp_focused(s);
		const struct tam_action_entry *e = tp_actions_find_id(&s->actions, id);
		if (!focused || s->locked || !e || e->kind != TAM_ACTION_TEXT ||
			e->disabled) {
			action_notice("Macro not inserted",
						  "Focused window changed before fallback paste");
			return;
		}
		bool is_term = strcmp(text_status, "terminal-multiline") == 0 ||
					   client_is_terminal(focused);
		if (!tp_native_set_clipboard_text(s, e->text ? e->text : "",
										  e->text_len)) {
			action_notice("Macro not inserted",
						  "Could not set clipboard for fallback paste");
			return;
		}
		if (s->locked || tp_focused(s) != focused) {
			action_notice("Macro copied only",
						  "Replaced clipboard, but focus changed before paste");
			return;
		}
		uint32_t mods = TP_MOD_CTRL | (is_term ? TP_MOD_SHIFT : 0u);
		if (!tp_keyboard_send_key(s, mods, (tp_keysym_t)'v')) {
			action_notice("Macro copied only",
						  "Replaced clipboard, but could not send paste key");
			return;
		}
		const char *reason =
			strcmp(text_status, "terminal-multiline") == 0
				? "Replaced clipboard: multiline text in terminal"
				: "Replaced clipboard: focused window has no text-input editor";
		action_notice("Macro pasted via clipboard", reason);
		return;
	}

	const char *reason = "Direct insertion was refused";
	if (text_status) {
		if (strcmp(text_status, "sensitive") == 0)
			reason = "Focused field is sensitive (password or hidden text)";
		else if (strcmp(text_status, "locked") == 0)
			reason = "Session is locked";
		else if (strcmp(text_status, "composing") == 0)
			reason = "Composition sequence is in progress";
		else if (strcmp(text_status, "focus-changed") == 0)
			reason = "Focused window changed before insertion";
		else if (strcmp(text_status, "no-focus") == 0)
			reason = "Focus an application text field first";
		else if (strcmp(text_status, "invalid") == 0)
			reason = "Macro text is invalid or exceeds size limit";
	}
	action_notice("Macro not inserted", reason);
}

bool tp_bindings_handle_chord(struct tp_server *s, uint32_t mods,
							  tp_keysym_t sym, uint32_t evdev) {
	if (!s)
		return false;
	/* Bindings name XKB keycodes, which are evdev codes plus 8. */
	if (s->lua) {
		size_t idx = tp_lua_find_key_binding(s->lua, mods, sym, evdev + 8,
											 false, s->locked);
		if (idx == SIZE_MAX)
			idx = tp_lua_find_key_binding(s->lua, mods, sym, evdev + 8, true,
										  s->locked);
		if (idx != SIZE_MAX)
			return tp_lua_run_bind_index(s->lua, idx, s->locked);
	}
	if (s->locked)
		return false;
	const struct tam_action_entry *ae =
		tp_actions_find_chord(&s->actions, mods, sym, evdev + 8, false);
	if (!ae)
		ae = tp_actions_find_chord(&s->actions, mods, sym, evdev + 8, true);
	if (!ae)
		return false;
	tp_actions_run_interactive(s, ae->id);
	return true;
}

bool tp_bindings_handle_key(struct tp_server *s, uint32_t mods,
							tp_keysym_t sym, uint32_t keycode, bool released) {
	if (!s || !s->lua)
		return false;
	return tp_lua_handle_key_ex(s->lua, mods, sym, keycode, released,
								s->locked);
}

bool tp_bindings_handle_mouse(struct tp_server *s, uint32_t mods,
							  uint32_t button, struct tp_action *out_grab) {
	if (!s || !s->lua)
		return false;
	return tp_lua_handle_mouse(s->lua, mods, button, s->locked, out_grab);
}
