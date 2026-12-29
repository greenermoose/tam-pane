/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "lua_bindings_private.h"

static bool ascii_ieq_n(const char *a, size_t len, const char *b) {
	for (size_t i = 0; i < len; i++) {
		if (b[i] == '\0')
			return false;
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
	}
	return b[len] == '\0';
}

static void trim_span(const char **start, size_t *len) {
	const char *s = *start;
	size_t n = *len;
	while (n > 0 && isspace((unsigned char)*s)) {
		s++;
		n--;
	}
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	*start = s;
	*len = n;
}

static bool parse_modifier(const char *tok, size_t len, uint32_t *mods) {
	if (ascii_ieq_n(tok, len, "meta") || ascii_ieq_n(tok, len, "super") ||
		ascii_ieq_n(tok, len, "logo") || ascii_ieq_n(tok, len, "mod4")) {
		*mods |= TP_MOD_META;
		return true;
	}
	if (ascii_ieq_n(tok, len, "shift")) {
		*mods |= TP_MOD_SHIFT;
		return true;
	}
	if (ascii_ieq_n(tok, len, "ctrl") || ascii_ieq_n(tok, len, "control")) {
		*mods |= TP_MOD_CTRL;
		return true;
	}
	if (ascii_ieq_n(tok, len, "alt") || ascii_ieq_n(tok, len, "mod1")) {
		*mods |= TP_MOD_ALT;
		return true;
	}
	return false;
}

static tp_keysym_t parse_keysym(const char *tok, size_t len) {
	if (len == 1) {
		switch (tok[0]) {
		case ',':
			return TP_KEYSYM_comma;
		case '.':
			return TP_KEYSYM_period;
		case '/':
			return TP_KEYSYM_slash;
		case '-':
			return TP_KEYSYM_minus;
		case '=':
			return TP_KEYSYM_equal;
		case '+':
			return TP_KEYSYM_plus;
		default:
			break;
		}
	}
	if (ascii_ieq_n(tok, len, "enter"))
		return TP_KEYSYM_Return;
	if (ascii_ieq_n(tok, len, "esc"))
		return TP_KEYSYM_Escape;
	if (ascii_ieq_n(tok, len, "space"))
		return TP_KEYSYM_space;

	if (len >= 64)
		return TP_KEYSYM_NoSymbol;
	char buf[64];
	memcpy(buf, tok, len);
	buf[len] = '\0';

	tam_keysym_t sym = tam_keysym_from_name(buf, false);
	if (sym == TAM_KEYSYM_NO_SYMBOL)
		sym = tam_keysym_from_name(buf, true);
	if (sym == TAM_KEYSYM_NO_SYMBOL)
		return TAM_KEYSYM_NO_SYMBOL;
	return tam_keysym_to_lower(sym);
}

bool tp_binding_parse_chord(const char *str, struct tp_key_spec *out, char *err,
							size_t err_size) {
	if (!str || !out)
		return false;

	const char *s = str;
	size_t len = strlen(s);
	trim_span(&s, &len);
	if (len == 0) {
		if (err && err_size > 0)
			snprintf(err, err_size, "empty key chord");
		return false;
	}

	const char *mod_str = NULL;
	size_t mod_len = 0;
	const char *key_str = NULL;
	size_t key_len = 0;

	if (s[len - 1] == '+') {
		if (len == 1) {
			key_str = "+";
			key_len = 1;
		} else if (s[len - 2] == '+') {
			mod_str = s;
			mod_len = len - 2;
			key_str = "+";
			key_len = 1;
		} else {
			if (err && err_size > 0)
				snprintf(err, err_size, "missing key after '+'");
			return false;
		}
	} else {
		const char *last_plus = NULL;
		for (size_t i = 0; i < len; i++) {
			if (s[i] == '+')
				last_plus = s + i;
		}
		if (!last_plus) {
			key_str = s;
			key_len = len;
		} else {
			mod_str = s;
			mod_len = (size_t)(last_plus - s);
			key_str = last_plus + 1;
			key_len = len - mod_len - 1;
		}
	}

	uint32_t mods = 0;
	if (mod_str) {
		if (mod_len == 0) {
			if (err && err_size > 0)
				snprintf(err, err_size, "empty modifier in chord");
			return false;
		}
		const char *p = mod_str;
		const char *end = mod_str + mod_len;
		for (;;) {
			const char *plus = memchr(p, '+', (size_t)(end - p));
			const char *tok = p;
			size_t tlen = plus ? (size_t)(plus - p) : (size_t)(end - p);
			trim_span(&tok, &tlen);
			if (tlen == 0) {
				if (err && err_size > 0)
					snprintf(err, err_size, "empty modifier in chord");
				return false;
			}
			if (!parse_modifier(tok, tlen, &mods)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "unknown modifier '%.*s'",
							 (int)tlen, tok);
				return false;
			}
			if (!plus)
				break;
			p = plus + 1;
		}
	}

	trim_span(&key_str, &key_len);
	if (key_len == 0) {
		if (err && err_size > 0)
			snprintf(err, err_size, "missing key in chord");
		return false;
	}
	if (key_len > 5 && ascii_ieq_n(key_str, 5, "code:")) {
		char cbuf[16];
		size_t nlen = key_len - 5;
		if (nlen == 0 || nlen >= sizeof(cbuf)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "invalid keycode '%.*s'", (int)key_len,
						 key_str);
			return false;
		}
		memcpy(cbuf, key_str + 5, nlen);
		cbuf[nlen] = '\0';
		int64_t code = 0;
		if (tam_parse_i64(cbuf, strlen(cbuf), 10, 0, &code) != 0 || code < 9 || code > 255) {
			if (err && err_size > 0)
				snprintf(err, err_size, "keycode out of range [9, 255]: '%s'",
						 cbuf);
			return false;
		}
		out->mods = mods;
		out->sym = TP_KEYSYM_NoSymbol;
		out->keycode = (uint32_t)code;
		return true;
	}
	tp_keysym_t sym = parse_keysym(key_str, key_len);
	if (sym == TP_KEYSYM_NoSymbol) {
		if (err && err_size > 0)
			snprintf(err, err_size, "unknown key '%.*s'", (int)key_len,
					 key_str);
		return false;
	}

	out->mods = mods;
	out->sym = sym;
	out->keycode = 0;
	return true;
}

bool tp_binding_parse_mouse(const char *str, struct tp_mouse_spec *out,
							char *err, size_t err_size) {
	if (!str || !out)
		return false;
	const char *s = str;
	size_t len = strlen(s);
	trim_span(&s, &len);
	if (len == 0) {
		if (err && err_size > 0)
			snprintf(err, err_size, "empty mouse chord");
		return false;
	}
	const char *last_plus = NULL;
	for (size_t i = 0; i < len; i++) {
		if (s[i] == '+')
			last_plus = s + i;
	}
	uint32_t mods = 0;
	const char *btn_str = s;
	size_t btn_len = len;
	if (last_plus) {
		const char *p = s;
		const char *end = last_plus;
		for (;;) {
			const char *plus = memchr(p, '+', (size_t)(end - p));
			const char *tok = p;
			size_t tlen = plus ? (size_t)(plus - p) : (size_t)(end - p);
			trim_span(&tok, &tlen);
			if (tlen == 0 || !parse_modifier(tok, tlen, &mods)) {
				if (err && err_size > 0)
					snprintf(err, err_size, "invalid modifier in mouse chord");
				return false;
			}
			if (!plus)
				break;
			p = plus + 1;
		}
		btn_str = last_plus + 1;
		btn_len = len - (size_t)(last_plus - s) - 1;
	}
	trim_span(&btn_str, &btn_len);
	uint32_t button = 0;
	if (ascii_ieq_n(btn_str, btn_len, "mouse_up")) {
		button = TP_MOUSE_WHEEL_UP;
	} else if (ascii_ieq_n(btn_str, btn_len, "mouse_down")) {
		button = TP_MOUSE_WHEEL_DOWN;
	} else if (btn_len > 6 && ascii_ieq_n(btn_str, 6, "mouse:")) {
		char bbuf[16];
		size_t nlen = btn_len - 6;
		if (nlen == 0 || nlen >= sizeof(bbuf)) {
			if (err && err_size > 0)
				snprintf(err, err_size, "invalid mouse button");
			return false;
		}
		memcpy(bbuf, btn_str + 6, nlen);
		bbuf[nlen] = '\0';
		int64_t b = 0;
		if (tam_parse_i64(bbuf, strlen(bbuf), 10, 0, &b) != 0 || b < 272 || b > 279) {
			if (err && err_size > 0)
				snprintf(err, err_size, "mouse button out of range [272, 279]");
			return false;
		}
		button = (uint32_t)b;
	} else {
		if (err && err_size > 0)
			snprintf(err, err_size, "unknown mouse target '%.*s'", (int)btn_len,
					 btn_str);
		return false;
	}
	out->mods = mods;
	out->button = button;
	return true;
}
