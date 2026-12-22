# P09 — Reach the same action with held keys or one hand

**Status** — Planned, 2026-12-21. Unscheduled support for
Tamlinux P40. Keep current gestures during tam-twig P13 step 0.

## Goal

A held chord, a built chord and a menu selection should select one action.
Preserve the composer's ability to send an unbound chord to the application.

## Work and acceptance

1. Trace a release-bound `Meta+Alt+m` and a physical `code:N` macro through
   all three routes. In [keyboard.c](../src/input/keyboard.c) hardware
   remembers a release index and the menu runs a binding by index.
   The built chord uses `tp_bindings_handle`, whose Lua lookup passes
   keycode zero and release false. Capture the difference before changing
   dispatch. Test held modifiers, repeats, inhibition, reload and a focus
   change between press and release. Verify the target captured by
   `append_target` and guarded paste. A release alone does not prove that
   the original target still has focus.
2. Resolve a completed chord by the same identity as the physical pair,
   including code and release, exactly once. Give the menu stable IDs
   tied to a generation. Reject stale choices. Check one action, no
   forwarded duplicate and balanced events for an unbound chord. Send
   only the ID, generation and focus token to the text owner. The input
   method checks editor activation. Keep lock and emergency handling
   independent of the catalog. Never buffer editor text for expansion.
3. Add a prefix tree with an explicit Sequences choice. Try Enter at
   the empty opener only. Keep Caps plus any letter for Caps Lock,
   solo Right Alt for building, held AltGr, shifted marks, filtering,
   opener confirmation and modified Escape. Show the prefix, next keys,
   titles and exit without a clock. Backspace goes up. Test returning
   directly to typing after cancellation, including the [B15 case](../bugs/B15-caps-lock-chord-popup-swallows-letters.md).
   Preview the same safe state in tam-keys. Render non-ASCII labels or
   provide unambiguous text alternatives.
4. Repeat [W175](../work/W175-caps-marks) with the session defaults,
   `test_chord`, `test_wire_ime` and `test_input_headless`. Keep mark
   synthesis for local and external Compose until proven equivalent.
   Cancel pending choices on focus, lock, keymap or generation change.

## Dependencies, risks and open points

Reuse libtam-keymap and existing input-method routing. No extra keyboard
hook. An incorrect prefix can swallow ordinary typing. Reject ambiguous
defaults before loading and retain the previous catalog. Decide the entry
gesture and whether bare Escape cancels in new or existing modes before
changing the standard or activating `chord_cancel_key`.
