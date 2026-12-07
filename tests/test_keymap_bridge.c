/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Cross-check libtam-keymap.a's XKB_V1 text exporter and state machine
 * against real libxkbcommon across every shipped layout and key option. */
#include "check.h"
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <tam_keymap.h>
#include <xkbcommon/xkbcommon.h>

static void verify_keymap_against_xkb(const char *layouts,
									  const char *variants,
									  const char *options) {
	struct tam_keymap km;
	struct tam_keymap_error err;
	struct tam_keymap_spec sp = {
		.layouts = layouts,
		.variants = variants,
		.options = options,
	};
	CHECK(tam_keymap_compile(&km, &sp, &err) == TAM_KEYMAP_OK);

	size_t need = 0;
	CHECK(tam_keymap_to_xkb_v1(&km, NULL, 0, &need, &err) == TAM_KEYMAP_OK);
	CHECK(need > 500u);

	char *xkb_text = malloc(need + 1u);
	CHECK(xkb_text != NULL);
	if (!xkb_text)
		return;

	CHECK(tam_keymap_to_xkb_v1(&km, xkb_text, need + 1u, NULL, &err) ==
		  TAM_KEYMAP_OK);

	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	CHECK(ctx != NULL);
	struct xkb_keymap *xkm = xkb_keymap_new_from_string(
		ctx, xkb_text, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	CHECK(xkm != NULL);
	if (!xkm) {
		fprintf(stderr, "xkb_keymap_new_from_string failed for layouts=%s opts=%s\n",
				layouts ? layouts : "", options ? options : "");
		free(xkb_text);
		xkb_context_unref(ctx);
		return;
	}

	uint32_t ng = tam_keymap_num_groups(&km);
	CHECK(xkb_keymap_num_layouts(xkm) == ng);
	for (uint32_t g = 0; g < ng; g++) {
		const char *xn = xkb_keymap_layout_get_name(xkm, g);
		const char *tn = tam_keymap_group_name(&km, g);
		CHECK(xn != NULL && strcmp(xn, tn) == 0);
	}

	/* Representative evdev keys covering letters, digits, punctuation,
	 * modifiers, navigation, keypad, function keys, and compose/altgr. */
	static const uint32_t probe_keys[] = {
		KEY_ESC, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
		KEY_0, KEY_MINUS, KEY_EQUAL, KEY_BACKSPACE, KEY_TAB,
		KEY_Q, KEY_W, KEY_E, KEY_R, KEY_T, KEY_Y, KEY_U, KEY_I, KEY_O, KEY_P,
		KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_ENTER, KEY_LEFTCTRL,
		KEY_A, KEY_S, KEY_D, KEY_F, KEY_G, KEY_H, KEY_J, KEY_K, KEY_L,
		KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_LEFTSHIFT, KEY_BACKSLASH,
		KEY_Z, KEY_X, KEY_C, KEY_V, KEY_B, KEY_N, KEY_M,
		KEY_COMMA, KEY_DOT, KEY_SLASH, KEY_RIGHTSHIFT, KEY_LEFTALT, KEY_SPACE,
		KEY_CAPSLOCK, KEY_F1, KEY_F5, KEY_F12, KEY_NUMLOCK,
		KEY_KP7, KEY_KP5, KEY_KP0, KEY_KPDOT, KEY_102ND,
		KEY_RIGHTCTRL, KEY_RIGHTALT, KEY_HOME, KEY_UP, KEY_LEFT, KEY_RIGHT,
		KEY_END, KEY_DOWN, KEY_DELETE, KEY_LEFTMETA, KEY_RIGHTMETA, KEY_COMPOSE,
		KEY_MUTE, KEY_VOLUMEDOWN, KEY_VOLUMEUP,
	};

	/* Modifier combinations: (depressed, locked) */
	static const struct {
		uint32_t dep;
		uint32_t loc;
		const char *label;
	} states[] = {
		{0u, 0u, "base"},
		{TAM_KEYMAP_MOD_SHIFT, 0u, "shift"},
		{0u, TAM_KEYMAP_MOD_LOCK, "caps"},
		{TAM_KEYMAP_MOD_SHIFT, TAM_KEYMAP_MOD_LOCK, "shift+caps"},
		{TAM_KEYMAP_MOD_MOD5, 0u, "altgr"},
		{TAM_KEYMAP_MOD_MOD5 | TAM_KEYMAP_MOD_SHIFT, 0u, "altgr+shift"},
		{0u, TAM_KEYMAP_MOD_MOD2, "numlock"},
		{TAM_KEYMAP_MOD_SHIFT, TAM_KEYMAP_MOD_MOD2, "shift+numlock"},
		{TAM_KEYMAP_MOD_CTRL | TAM_KEYMAP_MOD_MOD1, 0u, "ctrl+alt"},
	};

	struct xkb_state *xst = xkb_state_new(xkm);
	CHECK(xst != NULL);
	struct tam_keymap_state tst;
	tam_keymap_state_init(&tst);

	for (uint32_t g = 0; g < ng; g++) {
		for (size_t si = 0; si < sizeof(states) / sizeof(states[0]); si++) {
			tam_keymap_state_set_mask(&tst, &km, states[si].dep, 0u,
									  states[si].loc, g);
			xkb_state_update_mask(xst, states[si].dep, 0u, states[si].loc,
								  0u, 0u, g);

			for (size_t ki = 0; ki < sizeof(probe_keys) / sizeof(probe_keys[0]);
				 ki++) {
				uint32_t ev = probe_keys[ki];
				tam_keysym_t tsym = tam_keymap_state_key_sym(&tst, &km, ev);
				xkb_keysym_t xsym = xkb_state_key_get_one_sym(xst, ev + 8u);
				if (tsym != xsym) {
					fprintf(stderr,
							"MISMATCH layout=%s opts=%s group=%u state=%s "
							"evdev=%u: tam=0x%x xkb=0x%x\n",
							layouts ? layouts : "", options ? options : "",
							g, states[si].label, ev, tsym, xsym);
					CHECK(tsym == xsym);
				}
			}
		}
	}

	xkb_state_unref(xst);
	xkb_keymap_unref(xkm);
	xkb_context_unref(ctx);
	free(xkb_text);
}

int main(void) {
	static const char *const layouts[] = {
		"us", "uk", "de", "fr", "us-intl", "dvorak", "colemak",
	};
	for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
		verify_keymap_against_xkb(layouts[i], NULL, NULL);
	}
	verify_keymap_against_xkb("us", NULL, "compose:ralt");
	verify_keymap_against_xkb("us", NULL, "caps:escape");
	verify_keymap_against_xkb("us", NULL, "caps:swapescape");
	verify_keymap_against_xkb("us", NULL, "ctrl:nocaps");
	verify_keymap_against_xkb("us,de", NULL, "compose:ralt");
	verify_keymap_against_xkb("us,fr", NULL, NULL);

	CHECK_DONE("keymap_bridge");
}
