# B15: Caps Lock chord popup swallows A-Z letters instead of entering Caps Lock

- **Status:** Reported
- **Severity:** medium
- **Affected versions:** 0.6.0 seen (`TAM_PANE_INPUT=tam`); earlier versions unknown
- **Fixed in:**
- **Reported:** 2026-12-07, by Fred
- **Found by:** Fred, on bosgame

## What happens

During the 0.6.0 direct-`libinput` hardware trial, pressing `Caps Lock`
opened the chord composer overlay, and pressing `A` through `Z` afterward
produced nothing in the focused `tam-last` window, leaving typing in that
window blocked until the state was cleared.

Immediately afterward in the same session, pressing `Caps Lock` and then `a`
worked as intended: the overlay vanished, `A` was typed, and a second
`Caps Lock` turned Regular Caps Lock off.

## What should happen

With `Caps Lock` configured as the primary chord key (`chord_enabled = true`,
`chord_key = "Caps_Lock"`), pressing `Caps Lock` followed immediately by
`A`–`Z` always dismisses the chord overlay, enters Regular Caps Lock mode,
lights the Caps Lock LED, and types uppercase `A`–`Z`.

## Steps to reproduce

Not yet reproduced on demand. Seen once on bosgame (boot `d881cd60`,
2026-12-07 between 13:16 and 13:19 EST, following a live `tam-pane msg reload`
at 13:13:31).

## Cause

Unknown until reproduced. Evidence and code observations so far:

- Right after recovery, `tam-pane msg chord` reported
  `mode=idle chord= filter= matches=2 selected=0`. Because `tp_chord_cancel`
  (`src/chord.c`) clears `chord` and `filter` without calling `refilter`,
  `matches=2` reflects `st->filtered_len` from the composing state just
  before cancellation (out of 197 total bindings).
- In `src/chord.c`, `TP_CHORD_PLURIPOTENT` transitions to
  `TP_CHORD_CAPS_LOCK` only when `st->mode == TP_CHORD_PLURIPOTENT` and
  `sym` is `a`–`z`. Anything that transitions `st->mode` to
  `TP_CHORD_BUILDING` first causes all subsequent `A`–`Z` presses to be
  consumed (`TP_CHORD_RES_CONSUME`) while the overlay stays open (`Escape`
  does not cancel since `8fc255c`; only `Caps Lock` exits). However, Fred
  confirmed he did not intentionally press a non-letter key before `A`–`Z`.
- Separate observation in `src/text_input.c`: `tp_text_input_forward_modifiers`
  forwards `&kb->modifiers` to an active `zwp_input_method_keyboard_grab_v2`
  (`fcitx5`) without applying `sanitized_mods()` (`src/input/keyboard.c`),
  which normally strips `WLR_MODIFIER_CAPS` when `chord_sym == Caps_Lock`.

Next time it recurs, run `tam-pane msg chord` from another terminal or SSH/VT
before dismissing the overlay so `mode`, `chord`, `filter`, and `matches` are
captured live.

## Fix and verification

Open. 2026-12-24 (KB03): not reproduced. The unit test for Caps Lock then a
letter passes on 0.8.55. By the code, letters are swallowed only after the
composer has left its first state: another key or modifier came first, or
Right Alt or IPC opened it. Not tried on hardware.
