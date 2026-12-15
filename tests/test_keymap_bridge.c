/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Check libtam-keymap's XKB_V1 text exporter and state machine against
 * saved expected results captured from libxkbcommon (D308 step 3):
 * per-layout keysym tables, group names and exporter text hashes in
 * test_keymap_bridge_expected.h. No libxkbcommon at build or run time. */
#include "check.h"
#include "test_keymap_bridge_expected.h"
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <tam_keymap.h>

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

static uint64_t fnv1a(const char *text) {
	uint64_t h = UINT64_C(1469598103934665603);
	for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
		h ^= *p;
		h *= UINT64_C(1099511628211);
	}
	return h;
}

static void verify_keymap(const struct keymap_expected_config *exp) {
	struct tam_keymap km;
	struct tam_keymap_error err;
	struct tam_keymap_spec sp = {
		.layouts = exp->layouts,
		.variants = NULL,
		.options = exp->options,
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
	CHECK(fnv1a(xkb_text) == exp->text_hash);

	uint32_t ng = tam_keymap_num_groups(&km);
	CHECK(ng == exp->ngroups);
	for (uint32_t g = 0; g < ng && g < exp->ngroups; g++) {
		const char *tn = tam_keymap_group_name(&km, g);
		CHECK(tn != NULL && strcmp(tn, exp->group_names[g]) == 0);
	}

	struct tam_keymap_state tst;
	tam_keymap_state_init(&tst);

	const size_t nstates = sizeof(states) / sizeof(states[0]);
	const size_t nkeys = sizeof(probe_keys) / sizeof(probe_keys[0]);
	CHECK(nstates == 9u);
	CHECK(nkeys == 81u);

	for (uint32_t g = 0; g < ng; g++) {
		for (size_t si = 0; si < nstates; si++) {
			tam_keymap_state_set_mask(&tst, &km, states[si].dep, 0u,
									  states[si].loc, g);

			for (size_t ki = 0; ki < nkeys; ki++) {
				uint32_t ev = probe_keys[ki];
				tam_keysym_t tsym = tam_keymap_state_key_sym(&tst, &km, ev);
				uint32_t want = exp->keysyms[(g * nstates + si) * nkeys + ki];
				if (tsym != want) {
					fprintf(stderr,
							"MISMATCH layout=%s opts=%s group=%u state=%s "
							"evdev=%u: tam=0x%x want=0x%x\n",
							exp->layouts,
							exp->options ? exp->options : "",
							g, states[si].label, ev, tsym, want);
					CHECK(tsym == want);
				}
			}
		}
	}

	free(xkb_text);
}

int main(void) {
	for (size_t i = 0; i < sizeof(keymap_expected_configs) /
							  sizeof(keymap_expected_configs[0]);
		 i++)
		verify_keymap(&keymap_expected_configs[i]);

	CHECK_DONE("keymap_bridge");
}
