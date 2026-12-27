/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "tam-pane/bindings.h"
#include "tam-pane/actions.h"
#include "tam-pane/chord.h"
#include "tam-pane/chord_overlay.h"
#include "tam-pane/idle.h"
#include "tam-pane/input.h"
#include "tam-pane/native_scene.h"
#include "tam-pane/lua.h"
#include "tam-pane/server.h"
#include "tam-pane/server_events.h"
#include "tam-pane/shortcuts_inhibit.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tam.h>
#include <tam_keymap.h>
#include "tam-pane/platform/input.h"

static struct tp_hw_keyboard_modifiers
sanitized_mods(struct tp_server *s, struct tp_hw_keyboard *wlr) {
	struct tp_hw_keyboard_modifiers m = wlr->modifiers;
	/* When one-handed Caps Lock chord mode is enabled, tam-pane manages
	 * Regular Caps Lock for A-Z in software so hardware Caps Lock presses
	 * in Pluripotent/Building mode never leave Lock stuck on clients. */
	if (s->chord.enabled && s->chord.chord_sym == TP_KEYSYM_Caps_Lock) {
		m.locked &= ~(uint32_t)TP_HW_MODIFIER_CAPS;
	}
	return m;
}

static const char *keyboard_layout_name(const struct tp_server *s,
										uint32_t group) {
	if (!s)
		return "";
	return tam_keymap_group_name(&s->tam_keymap, group);
}

static const char *primary_keyboard_name(const struct tp_server *s) {
	struct tp_keyboard *k;
	tp_list_for_each(k, &s->keyboards, link) {
		if (k->wlr && k->wlr->base.name && *k->wlr->base.name)
			return k->wlr->base.name;
	}
	return "seat0";
}

static uint32_t keyboard_mods(struct tp_server *s, struct tp_hw_keyboard *wlr) {
	return tp_wlr_mods_to_tp(s->native_public ?
		tam_keymap_state_effective_mods(&s->tam_kb_state) :
		tp_hw_keyboard_get_modifiers(wlr));
}

static void on_modifiers(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_server *s = tp_container_of(l, s, kb_group_modifiers);
	struct tp_hw_keyboard *wlr = &s->kb_group->keyboard;
	struct tam_keymap_state *state = &s->tam_kb_state;
	if (!s->native_public || state->depressed != wlr->modifiers.depressed ||
		state->latched != wlr->modifiers.latched ||
		state->locked != wlr->modifiers.locked || state->group != wlr->modifiers.group)
		tam_keymap_state_set_mask(state, &s->tam_keymap,
			wlr->modifiers.depressed, wlr->modifiers.latched,
			wlr->modifiers.locked, wlr->modifiers.group);
	/* Key events already report activity. Modifier state can also be
	 * updated by a keymap reload or a device change. */
	if (wlr->modifiers.group != s->kb_last_layout_group) {
		s->kb_last_layout_group = wlr->modifiers.group;
		tp_events_emit_keyboard_layout(
			s, primary_keyboard_name(s),
			keyboard_layout_name(s, s->kb_last_layout_group),
			s->kb_last_layout_group);
	}
	struct tp_hw_keyboard_modifiers m = sanitized_mods(s, wlr);
	if (tp_native_modifiers(s, &m))
		return;
}

static uint32_t tp_mods_to_wlr(uint32_t tp_mods) {
	uint32_t wlr = 0;
	if (tp_mods & TP_MOD_SHIFT)
		wlr |= TP_HW_MODIFIER_SHIFT;
	if (tp_mods & TP_MOD_CTRL)
		wlr |= TP_HW_MODIFIER_CTRL;
	if (tp_mods & TP_MOD_ALT)
		wlr |= TP_HW_MODIFIER_ALT;
	if (tp_mods & TP_MOD_META)
		wlr |= TP_HW_MODIFIER_LOGO;
	return wlr;
}

static void sync_caps_leds(struct tp_server *s) {
	if (!s->kb_group)
		return;
	struct tp_hw_keyboard *wlr = &s->kb_group->keyboard;
	uint32_t leds = tp_chord_is_caps_lock(&s->chord) ? TP_HW_LED_CAPS_LOCK : 0;
	uint32_t cur = 0;
	if (s->native_public) {
		cur = s->tam_kb_state.leds;
		if (s->chord.enabled && s->chord.chord_sym == TP_KEYSYM_Caps_Lock)
			cur &= ~(uint32_t)TP_HW_LED_CAPS_LOCK;
	}
	if (wlr->modifiers.locked & TP_HW_MODIFIER_MOD2)
		cur |= TP_HW_LED_NUM_LOCK;
	tp_hw_keyboard_led_update(wlr, cur | leds);
}

static void deliver_key(struct tp_server *s, uint32_t time, uint32_t key, uint32_t state) {
	if (tp_native_key(s, time, key, state == WL_KEYBOARD_KEY_STATE_PRESSED))
		return;
}

static void deliver_modifiers(struct tp_server *s, struct tp_hw_keyboard_modifiers *mods) {
	if (tp_native_modifiers(s, mods))
		return;
}

/* The key that types Compose in the current keymap, or 0. The Menu key is
 * first: with compose:menu it works on keyboards that lack one. */
static uint32_t compose_keycode(const struct tp_server *s) {
	static const uint32_t keys[] = {
		KEY_COMPOSE, KEY_RIGHTALT, KEY_RIGHTMETA, KEY_LEFTMETA, KEY_CAPSLOCK,
	};
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (tam_keymap_key_sym_by_level(&s->tam_keymap, keys[i],
				s->tam_kb_state.group, 0u) == TAM_KEYSYM_Multi_key)
			return keys[i];
	}
	return 0;
}

/*
 * Synthesize a composed chord (e.g. Ctrl+X or shifted A-Z) to the focused
 * Wayland client. Emits BOTH modifier evdev key press/release events (needed
 * by tam-last's held-key bitmap) AND wl_keyboard.modifiers (needed by XKB
 * clients such as GTK, Qt, Chromium, and Foot).
 */
static void synthesize_keys(struct tp_server *s, struct tp_hw_keyboard *wlr,
							uint32_t mods, uint32_t keycode,
							uint32_t time_msec, bool exact) {

	static const struct {
		uint32_t bit;
		uint32_t evdev;
	} mod_keys[] = {
		{TP_MOD_META, KEY_LEFTMETA},
		{TP_MOD_CTRL, KEY_LEFTCTRL},
		{TP_MOD_ALT, KEY_LEFTALT},
		{TP_MOD_SHIFT, KEY_LEFTSHIFT},
	};

	for (size_t i = 0; i < sizeof(mod_keys) / sizeof(mod_keys[0]); i++) {
		if (mods & mod_keys[i].bit)
			deliver_key(s, time_msec, mod_keys[i].evdev,
										 WL_KEYBOARD_KEY_STATE_PRESSED);
	}

	struct tp_hw_keyboard_modifiers synth = sanitized_mods(s, wlr);
	if (exact)
		synth.depressed = 0;
	synth.depressed |= tp_mods_to_wlr(mods);
	deliver_modifiers(s, &synth);

	deliver_key(s, time_msec, keycode,
								 WL_KEYBOARD_KEY_STATE_PRESSED);
	deliver_key(s, time_msec, keycode,
								 WL_KEYBOARD_KEY_STATE_RELEASED);

	for (size_t i = sizeof(mod_keys) / sizeof(mod_keys[0]); i > 0; i--) {
		if (mods & mod_keys[i - 1].bit)
			deliver_key(s, time_msec, mod_keys[i - 1].evdev,
										 WL_KEYBOARD_KEY_STATE_RELEASED);
	}

	struct tp_hw_keyboard_modifiers real = sanitized_mods(s, wlr);
	deliver_modifiers(s, &real);
}

static void synthesize_chord(struct tp_server *s, struct tp_hw_keyboard *wlr,
							 uint32_t mods, uint32_t keycode,
							 uint32_t time_msec) {
	synthesize_keys(s, wlr, mods, keycode, time_msec, false);
}

/* Type one key with exactly these modifiers, whatever is physically held. */
static void type_key(struct tp_server *s, struct tp_hw_keyboard *wlr,
					 uint32_t mods, uint32_t keycode, uint32_t time_msec) {
	synthesize_keys(s, wlr, mods, keycode, time_msec, true);
}

/*
 * Bindings match the key's unshifted symbol (level 0), with Shift as an
 * ordinary modifier, so "Meta+Shift+1" is written with "1" on any layout
 * rather than with whatever symbol Shift+1 makes.
 */
static int level0_syms(const struct tp_server *s, uint32_t keycode,
					   const tp_keysym_t **syms, tam_keysym_t *tam_out) {
	if (!s) {
		*syms = NULL;
		return 0;
	}
	*tam_out = tam_keymap_key_sym_by_level(&s->tam_keymap, keycode,
										   s->tam_kb_state.group, 0u);
	if (*tam_out == TAM_KEYSYM_NO_SYMBOL) {
		*syms = NULL;
		return 0;
	}
	*syms = tam_out;
	return 1;
}

/*
 * Chords handled here, before Lua bindings and clients, so that no config
 * can remove them (0.1.9):
 *   Ctrl+Alt+F1..F12          switch VT, only when tam-pane owns a session
 *                             (the keymap turns these into XF86Switch_VT_n);
 *   Ctrl+Alt+Shift+Backspace  emergency quit.
 */
static bool run_compositor_key(struct tp_server *s, struct tp_hw_keyboard *wlr,
							   uint32_t keycode) {
	tam_keysym_t tam_sym =
		tam_keymap_state_key_sym(&s->tam_kb_state, &s->tam_keymap, keycode);
	if (tam_sym >= TP_KEYSYM_XF86Switch_VT_1 &&
		tam_sym <= TP_KEYSYM_XF86Switch_VT_12) {
		if (!s->change_vt)
			return false; /* nested or headless: an ordinary key */
		s->change_vt(s, tam_sym - TP_KEYSYM_XF86Switch_VT_1 + 1);
		return true;
	}

	if (s->locked)
		return false; /* gate emergency quit while session is locked */

	uint32_t mods = keyboard_mods(s, wlr);
	if (mods != (TP_MOD_CTRL | TP_MOD_ALT | TP_MOD_SHIFT))
		return false;
	const tp_keysym_t *syms = NULL;
	int n = level0_syms(s, keycode, &syms, &tam_sym);
	for (int i = 0; i < n; i++) {
		if (syms[i] == TP_KEYSYM_BackSpace) {
			tam_log_warn("emergency quit (Ctrl+Alt+Shift+Backspace)");
			tp_server_quit(s);
			return true;
		}
	}
	return false;
}

static size_t find_binding(struct tp_server *s, struct tp_hw_keyboard *wlr,
						   uint32_t keycode, bool released) {
	uint32_t mods = keyboard_mods(s, wlr);
	if (!mods && !tp_lua_has_unmodified_bindings(s->lua))
		return SIZE_MAX;
	uint32_t xkb_code = keycode + 8;
	const tp_keysym_t *syms = NULL;
	tam_keysym_t tam_sym = TAM_KEYSYM_NO_SYMBOL;
	int n = level0_syms(s, keycode, &syms, &tam_sym);
	if (n <= 0)
		return tp_lua_find_key_binding(s->lua, mods, TP_KEYSYM_NoSymbol, xkb_code,
									   released, s->locked);
	for (int i = 0; i < n; i++) {
		size_t idx = tp_lua_find_key_binding(s->lua, mods, syms[i], xkb_code,
											 released, s->locked);
		if (idx != SIZE_MAX)
			return idx;
	}
	return SIZE_MAX;
}

static const struct tam_action_entry *
find_action_binding(struct tp_server *s, struct tp_hw_keyboard *wlr,
					uint32_t keycode, bool released) {
	if (s->locked)
		return NULL;
	uint32_t mods = keyboard_mods(s, wlr);
	if (!mods && !s->actions.has_unmodified)
		return NULL;
	uint32_t xkb_code = keycode + 8;
	const tp_keysym_t *syms = NULL;
	tam_keysym_t tam_sym = TAM_KEYSYM_NO_SYMBOL;
	int n = level0_syms(s, keycode, &syms, &tam_sym);
	if (n <= 0)
		return tp_actions_find_chord(&s->actions, mods, TP_KEYSYM_NoSymbol,
									 xkb_code, released);
	for (int i = 0; i < n; i++) {
		const struct tam_action_entry *e =
			tp_actions_find_chord(&s->actions, mods, syms[i], xkb_code,
								  released);
		if (e)
			return e;
	}
	return NULL;
}

void tp_keyboard_cancel_pending_releases(struct tp_server *s) {
	memset(s->kb_release_bindings, 0, sizeof(s->kb_release_bindings));
	memset(s->kb_release_action, 0, sizeof(s->kb_release_action));
}

static void route_key(struct tp_server *s, struct tp_hw_keyboard *wlr,
		struct tp_hw_keyboard_key_event *ev) {
	tp_idle_notify_activity(s);
	uint32_t word = ev->keycode / 64;
	uint64_t mask = UINT64_C(1) << (ev->keycode % 64);
	size_t consumed_words =
		sizeof(s->kb_consumed_keys) / sizeof(s->kb_consumed_keys[0]);
	bool pressed = (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED);

	if (pressed && run_compositor_key(s, wlr, ev->keycode)) {
		if (word < consumed_words)
			s->kb_consumed_keys[word] |= mask;
		return;
	}

	bool inhibited = tp_native_shortcuts_inhibited(s);

	/* A release binding owns the physical key from the instant it matches.
	 * The key-up may arrive with different modifiers or layout. */
	if (ev->keycode < KEY_CNT) {
		size_t pending = s->kb_release_bindings[ev->keycode];
		s->kb_release_bindings[ev->keycode] = 0;
		if (!pressed && pending) {
			/* A lone release action must not land in another window. A
			 * paired one still runs, so that what the press began ends. */
			bool moved = s->kb_release_lone[ev->keycode] &&
				s->kb_release_focus[ev->keycode] != tp_native_focus_generation(s);
			if (!inhibited && !moved)
				tp_lua_run_bind_index(s->lua, pending - 1, s->locked);
			s->kb_consumed_keys[word] &= ~mask;
			return;
		}
		if (s->kb_release_action[ev->keycode][0]) {
			char act_id[TAM_ACTIONS_MAX_ID + 1];
			memcpy(act_id, s->kb_release_action[ev->keycode], sizeof(act_id));
			s->kb_release_action[ev->keycode][0] = '\0';
			if (!pressed) {
				bool moved = s->kb_release_focus[ev->keycode] !=
							 tp_native_focus_generation(s);
				if (!inhibited && !s->locked && !moved)
					tp_actions_run_interactive(s, act_id);
				s->kb_consumed_keys[word] &= ~mask;
				return;
			}
		}
	}

	/* Route through one-handed chord composer when unlocked. While the screen
	 * is frozen for a picture, the keys belong to the picker and an open
	 * composer waits. A release goes where its press went, so a key that was
	 * down before the composer opened is not left stuck in a client. */
	bool stray_release = !pressed && tp_chord_is_composing(&s->chord) &&
		!tp_keyboard_key_consumed(s, ev->keycode);
	if (!s->locked && !s->frozen && !stray_release && s->chord.enabled) {
		const tp_keysym_t *syms = NULL;
		tam_keysym_t tam_sym = TAM_KEYSYM_NO_SYMBOL;
		int n = level0_syms(s, ev->keycode, &syms, &tam_sym);
		tp_keysym_t raw_sym = (n > 0) ? syms[0] : TP_KEYSYM_NoSymbol;
		tp_keysym_t sym = (raw_sym != TP_KEYSYM_NoSymbol)
							   ? tam_keysym_to_lower(raw_sym)
							   : TP_KEYSYM_NoSymbol;
		uint32_t phys_mods = keyboard_mods(s, wlr);
		s->chord.compose_keycode = tp_chord_is_composing(&s->chord) ?
			compose_keycode(s) : 0;
		struct tp_chord_result cr = tp_chord_on_key(
			&s->chord, s->lua, raw_sym, sym, ev->keycode, pressed, phys_mods);

		/* Actions may change focus, so update the consumed keys first. */
		if (cr.kind != TP_CHORD_RES_PASSTHROUGH && word < consumed_words) {
			if (pressed)
				s->kb_consumed_keys[word] |= mask;
			else
				s->kb_consumed_keys[word] &= ~mask;
		}
		if (cr.caps_changed)
			sync_caps_leds(s);
		if (cr.started) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_START, NULL, NULL);
		} else if (cr.updated) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_UPDATE, NULL, NULL);
		} else if (cr.cancelled) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_CANCEL, NULL, NULL);
		}

		if (cr.kind == TP_CHORD_RES_RUN_KEY) {
			if (inhibited || !tp_bindings_handle_chord(s, 0, cr.sym, cr.keycode))
				type_key(s, wlr, 0, cr.keycode, ev->time_msec);
			return;
		}
		if (cr.kind == TP_CHORD_RES_CAPS_LETTER) {
			synthesize_chord(s, wlr, TP_MOD_SHIFT, cr.keycode, ev->time_msec);
			return;
		}
		if (cr.kind == TP_CHORD_RES_COMPOSE) {
			tp_chord_overlay_update(s);
			type_key(s, wlr, 0, s->chord.compose_keycode, ev->time_msec);
			type_key(s, wlr, cr.mark_mods, cr.mark_keycode, ev->time_msec);
			type_key(s, wlr, cr.mods, cr.keycode, ev->time_msec);
			tp_events_emit_chord(s, TP_EVENT_CHORD_END, "compose", NULL);
			return;
		}
		if (cr.kind == TP_CHORD_RES_RUN_SEQUENCE) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_END, "sequence",
								 cr.item.action_id);
			if (!inhibited && cr.item.action_id[0])
				tp_actions_run_interactive(s, cr.item.action_id);
			return;
		}
		if (cr.kind == TP_CHORD_RES_RUN_ITEM) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_END, "menu", cr.item.desc);
			if (!inhibited) {
				if (cr.item.action_id[0])
					tp_actions_run_interactive(s, cr.item.action_id);
				else if (s->lua)
					tp_lua_run_bind_index(s->lua, cr.item.bind_index, s->locked);
			}
			return;
		}
		if (cr.kind == TP_CHORD_RES_FINISH_CHORD) {
			tp_chord_overlay_update(s);
			char cstr[64];
			tp_chord_format(cr.mods, cr.sym, cstr, sizeof(cstr));
			if (!inhibited && tp_bindings_handle_chord(s, cr.mods, cr.sym,
														 cr.keycode)) {
				tp_events_emit_chord(s, TP_EVENT_CHORD_END, "dispatch", cstr);
			} else {
				synthesize_chord(s, wlr, cr.mods, cr.keycode, ev->time_msec);
				tp_events_emit_chord(s, TP_EVENT_CHORD_END, "forward", cstr);
			}
			return;
		}
		if (cr.kind == TP_CHORD_RES_CONSUME)
			return;
	}

	if (pressed) {
		if (!inhibited) {
			size_t press = find_binding(s, wlr, ev->keycode, false);
			size_t release = ev->keycode < KEY_CNT
								 ? find_binding(s, wlr, ev->keycode, true)
								 : SIZE_MAX;
			if (release != SIZE_MAX) {
				s->kb_release_bindings[ev->keycode] = release + 1;
				s->kb_release_lone[ev->keycode] = press == SIZE_MAX;
				s->kb_release_focus[ev->keycode] = tp_native_focus_generation(s);
			}
			if (press != SIZE_MAX || release != SIZE_MAX) {
				if (word < consumed_words)
					s->kb_consumed_keys[word] |= mask;
				if (press != SIZE_MAX)
					tp_lua_run_bind_index(s->lua, press, s->locked);
				return;
			}
			const struct tam_action_entry *ap =
				find_action_binding(s, wlr, ev->keycode, false);
			const struct tam_action_entry *ar =
				ev->keycode < KEY_CNT
					? find_action_binding(s, wlr, ev->keycode, true)
					: NULL;
			if (ar) {
				snprintf(s->kb_release_action[ev->keycode],
						 sizeof(s->kb_release_action[ev->keycode]), "%s",
						 ar->id);
				s->kb_release_focus[ev->keycode] =
					tp_native_focus_generation(s);
			}
			if (ap || ar) {
				if (word < consumed_words)
					s->kb_consumed_keys[word] |= mask;
				if (ap)
					tp_actions_run_interactive(s, ap->id);
				return;
			}
		}
	} else if (word < consumed_words && (s->kb_consumed_keys[word] & mask)) {
		s->kb_consumed_keys[word] &= ~mask;
		return;
	}

	if (tp_native_key(s, ev->time_msec, ev->keycode, pressed))
		return;
}

/* Publish the group key state after key routing. */

static void publish_native_state(struct tp_server *s) {
	struct tam_keymap_state *state = &s->tam_kb_state;
	struct tp_hw_keyboard *wlr = &s->kb_group->keyboard;
	tp_hw_keyboard_notify_modifiers(wlr, state->depressed, state->latched,
		state->locked, state->group);
	sync_caps_leds(s);
}

static void on_key(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, kb_group_key);
	struct tp_hw_keyboard_key_event *ev = data;
	bool pressed = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;
	const bool local_release = false;
	route_key(s, &s->kb_group->keyboard, ev);
	if (s->native_public && (ev->update_state || local_release) &&
		tam_keymap_state_key(&s->tam_kb_state, &s->tam_keymap, ev->keycode, pressed))
		publish_native_state(s);
}

static void on_group_leave(struct tp_listener *l, void *data) {
	struct tp_server *s = tp_container_of(l, s, kb_group_leave);
	const struct tp_key_list *keys = data;
	for (size_t i = 0; i < keys->count; ++i) {
		const uint32_t *key = &keys->codes[i];
		if (*key < KEY_CNT) {
			s->kb_release_bindings[*key] = 0;
			s->kb_release_action[*key][0] = '\0';
		}
		if (tp_keyboard_key_consumed(s, *key))
			s->kb_consumed_keys[*key / 64] &= ~(UINT64_C(1) << (*key % 64));
		else
			tp_native_key(s, (uint32_t)tam_monotonic_ms(), *key, false);
		tam_keymap_state_key(&s->tam_kb_state, &s->tam_keymap, *key, false);
	}
	publish_native_state(s);
}

static void keyboard_free(struct tp_keyboard *k) {
	if (k->grouped && k->server->kb_group && k->wlr)
		tp_hw_keyboard_group_remove_keyboard(k->server->kb_group, k->wlr);
	tp_list_remove(&k->destroy.link);
	tp_list_remove(&k->link);
	free(k);
}

static void on_destroy(struct tp_listener *l, void *data) {
	(void)data;
	struct tp_keyboard *k = tp_container_of(l, k, destroy);
	struct tp_server *s = k->server;
	/* Device teardown has already detached this keyboard from the group. */

	k->grouped = false;
	keyboard_free(k);
	if (!s->stopping)
		tp_input_update_caps(s);
}

static bool compile_keymap(struct tp_server *s) {
	const struct tp_settings *st = &s->settings;
	struct tam_keymap_spec spec = {
		.layouts = st->kb_layout[0] ? st->kb_layout : "us",
		.variants = st->kb_variant[0] ? st->kb_variant : NULL,
		.options = st->kb_options[0] ? st->kb_options : NULL,
	};
	struct tam_keymap_error err;
	if (tam_keymap_compile(&s->tam_keymap, &spec, &err) != TAM_KEYMAP_OK) {
		tam_log_warn("tam-keymap: %s; falling back to default us",
					 err.message[0] ? err.message : "invalid spec");
		struct tam_keymap_spec def = {.layouts = "us"};
		if (tam_keymap_compile(&s->tam_keymap, &def, &err) != TAM_KEYMAP_OK)
			return false;
	}
	return true;
}

bool tp_keyboards_init(struct tp_server *s) {
	const char *km_env = getenv("TAM_PANE_KEYMAP");
	if (km_env && *km_env && strcmp(km_env, "tam") != 0) {
		if (strcmp(km_env, "xkb") == 0) {
			tam_log_error("TAM_PANE_KEYMAP=xkb was retired in 0.6.5; "
						  "tam-pane unconditionally uses libtam-keymap");
		} else {
			tam_log_error("unknown TAM_PANE_KEYMAP='%s' (only 'tam' is supported)",
						  km_env);
		}
		return false;
	}
	tam_keymap_state_init(&s->tam_kb_state);

	s->kb_group = tp_hw_keyboard_group_create();
	if (!s->kb_group) {
		tam_log_error("cannot create keyboard group");
		return false;
	}
	struct tp_hw_keyboard *wlr = &s->kb_group->keyboard;
	if (!compile_keymap(s))
		return false;
	tp_hw_keyboard_set_repeat_info(wlr, s->settings.repeat_rate,
								 s->settings.repeat_delay);
	if (s->settings.numlock_by_default) {
		tp_hw_keyboard_notify_modifiers(
			wlr, wlr->modifiers.depressed, wlr->modifiers.latched,
			wlr->modifiers.locked | TP_HW_MODIFIER_MOD2, wlr->modifiers.group);
	}
	tam_keymap_state_set_mask(&s->tam_kb_state, &s->tam_keymap,
							  wlr->modifiers.depressed, wlr->modifiers.latched,
							  wlr->modifiers.locked, wlr->modifiers.group);
	s->kb_group_modifiers.notify = on_modifiers;
	tp_signal_add(&wlr->events.modifiers, &s->kb_group_modifiers);
	s->kb_group_key.notify = on_key;
	tp_signal_add(&wlr->events.key, &s->kb_group_key);
	if (s->native_public) {
		s->kb_group_leave.notify = on_group_leave;
		tp_signal_add(&s->kb_group->events.leave, &s->kb_group_leave);
	}
	return true;
}

void tp_keyboard_add(struct tp_server *s, struct tp_hw_input_device *dev) {
	if (!s->kb_group)
		return;
	struct tp_hw_keyboard *wlr = tp_hw_keyboard_from_input_device(dev);
	struct tp_keyboard *k = calloc(1, sizeof(*k));
	if (!k)
		return;
	k->server = s;
	k->wlr = wlr;

	struct tp_hw_keyboard *group_kb = &s->kb_group->keyboard;
	tp_hw_keyboard_set_repeat_info(wlr, group_kb->repeat_info.rate,
								 group_kb->repeat_info.delay);
	if (s->settings.numlock_by_default) {
		tp_hw_keyboard_notify_modifiers(
			wlr, wlr->modifiers.depressed, wlr->modifiers.latched,
			wlr->modifiers.locked | TP_HW_MODIFIER_MOD2, wlr->modifiers.group);
	}

	k->grouped = tp_hw_keyboard_group_add_keyboard(s->kb_group, wlr);
	if (!k->grouped)
		tam_log_warn("keyboard %s: failed to join keyboard group",
					 dev->name ? dev->name : "?");

	k->destroy.notify = on_destroy;
	tp_signal_add(&dev->events.destroy, &k->destroy);

	tp_list_insert(&s->keyboards, &k->link);
	if (s->native_public)
		sync_caps_leds(s);
}

void tp_keyboards_finish(struct tp_server *s) {
	if (s->kb_group_leave.notify) {
		tp_list_remove(&s->kb_group_leave.link);
		s->kb_group_leave.notify = NULL;
	}
	struct tp_keyboard *k, *tmp;
	tp_list_for_each_safe(k, tmp, &s->keyboards, link) keyboard_free(k);
	if (s->kb_group_modifiers.notify) {
		tp_list_remove(&s->kb_group_modifiers.link);
		s->kb_group_modifiers.notify = NULL;
	}
	if (s->kb_group_key.notify) {
		tp_list_remove(&s->kb_group_key.link);
		s->kb_group_key.notify = NULL;
	}
	if (s->kb_group) {
		tp_hw_keyboard_group_destroy(s->kb_group);
		s->kb_group = NULL;
	}
}

void tp_keyboards_apply_settings(struct tp_server *s) {
	bool compiled = compile_keymap(s);
	if (s->kb_group) {
		struct tp_hw_keyboard *group_kb = &s->kb_group->keyboard;
		tp_hw_keyboard_set_repeat_info(group_kb, s->settings.repeat_rate,
									 s->settings.repeat_delay);
		tam_keymap_state_set_mask(&s->tam_kb_state, &s->tam_keymap,
								  group_kb->modifiers.depressed,
								  group_kb->modifiers.latched,
								  group_kb->modifiers.locked,
								  group_kb->modifiers.group);
	}
	struct tp_keyboard *k;
	tp_list_for_each(k, &s->keyboards, link) {
		tp_hw_keyboard_set_repeat_info(k->wlr, s->settings.repeat_rate,
									 s->settings.repeat_delay);
	}
	if (compiled && s->native_public && s->kb_group)
		publish_native_state(s);
	if (compiled) {
		if (tp_chord_cancel(&s->chord)) {
			tp_chord_overlay_update(s);
			tp_events_emit_chord(s, TP_EVENT_CHORD_CANCEL, NULL, NULL);
		}
		tp_native_keymap(s);
	}
}

bool tp_keyboard_send_key(struct tp_server *s, uint32_t mods, uint32_t sym) {
	if (!s || !s->kb_group || sym == TP_KEYSYM_NoSymbol)
		return false;
	struct tp_hw_keyboard *target = &s->kb_group->keyboard;
	uint32_t evdev_code =
		tam_keymap_find_keycode(&s->tam_keymap, s->tam_kb_state.group, sym);
	if (!evdev_code)
		return false;
	/* Explicit dispatch supplies the whole chord, even while its caller's
	 * shortcut modifiers are physically held. Leave the device's key state
	 * alone so real modifier releases still reach the client normally. */
	struct tp_hw_keyboard_modifiers real = sanitized_mods(s, target);
	struct tp_hw_keyboard_modifiers chord = real;
	chord.depressed = tp_mods_to_wlr(mods);
	chord.latched = 0;
	deliver_modifiers(s, &chord);
	deliver_key(s, 0, evdev_code,
								 WL_KEYBOARD_KEY_STATE_PRESSED);
	deliver_key(s, 0, evdev_code,
								 WL_KEYBOARD_KEY_STATE_RELEASED);
	deliver_modifiers(s, &real);
	return true;
}

bool tp_keyboard_next_layout(struct tp_server *s, const char *name) {
	if (!s || !s->kb_group)
		return false;
	if (name && *name) {
		bool found = false;
		struct tp_keyboard *k;
		tp_list_for_each(k, &s->keyboards, link) {
			if (k->wlr && k->wlr->base.name &&
				strcmp(k->wlr->base.name, name) == 0) {
				found = true;
				break;
			}
		}
		if (!found)
			return false;
	} else if (tp_list_empty(&s->keyboards)) {
		return false;
	}
	struct tp_hw_keyboard *target = &s->kb_group->keyboard;
	uint32_t num = tam_keymap_num_groups(&s->tam_keymap);
	if (num == 0)
		return false;
	uint32_t next = (target->modifiers.group + 1) % num;
	tp_hw_keyboard_notify_modifiers(target, target->modifiers.depressed,
								  target->modifiers.latched,
								  target->modifiers.locked, next);
	tam_keymap_state_set_mask(&s->tam_kb_state, &s->tam_keymap,
							  target->modifiers.depressed,
							  target->modifiers.latched,
							  target->modifiers.locked, next);
	return true;
}

bool tp_keyboard_key_consumed(const struct tp_server *s, uint32_t code) {
	if (!s)
		return false;
	uint32_t word = code / 64;
	if (word >= sizeof(s->kb_consumed_keys) / sizeof(s->kb_consumed_keys[0]))
		return false;
	return (s->kb_consumed_keys[word] & (UINT64_C(1) << (code % 64))) != 0;
}

