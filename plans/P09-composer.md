# P09 — Reach the same action with held keys or one hand

**Status** — Complete in Develop, 0.8.55 to 0.9.2 (KB03, KB04, KB09, KB13 done). Tamlinux P40 owns the
order across repositories.

## Goal

A held chord, a built chord, a sequence and a menu selection select one
action. An unbound chord still goes to the application.

## Design

- A macro binds on key release. In [keyboard.c](../src/input/keyboard.c)
  a held chord remembers a release index and the menu runs a binding by
  index. A built chord uses `tp_bindings_handle`, whose lookup passes
  keycode zero and release false, so it misses the macro. KB03 fixes this.
- tam-pane inserts the text of a chosen macro itself (D329). It already
  holds the focused text input and its content type, so focus and
  sensitivity are checked in the same step as delivery. This is delivery
  only. Compose rules and typed abbreviations stay in the input method,
  and the compositor never reads typed text.
- tam-pane reads the action files itself through libtam. A bad file keeps
  the last good set. A stable ID replaces the binding index.
- Lock, emergency and VT keys never depend on an action file.
- Keep Caps plus a letter for Caps Lock, solo Right Alt for building,
  held AltGr, shifted marks, menu filtering and modified Escape. Keep mark
  synthesis ([W175](../work/W175-caps-marks)) for every engine.

## Slices

One prompt does one slice. Take the first `todo` slice whose needs are done.
The [slice
order](https://github.com/greenermoose/tamlinux/blob/dev/plans/P40-keyboard-actions.md#slice-order)
covers the other repositories. If other work has taken a version, use the
next free one and keep the KB number.

### KB03 — Run the same macro by held, built and menu chord (0.8.55)

- **Status:** done 2026-12-24, 0.8.55 ([W187](../work/W187-one-macro-three-routes))
- **Who:** agent
- **Needs:** none
- **Claim:** src/input/keyboard.c, src/bindings.c, src/chord.c,
  include/tam-pane/, tests/, bugs/
- **Do:** First write a failing test: macros bind on release, but a finished
  built chord calls tp_bindings_handle, which looks up a press binding with
  keycode 0. File it as a bug. Then resolve a built chord with its real
  keycode, press binding first and release binding second, and run it once.
  Try to reproduce B15 and record the result.
- **Check:** make test-unit, make test-input and make test-headless.
- **Done when:** A release binding and a code:N binding each run once by all
  three routes. An unbound chord still reaches the application with balanced
  events. A focus change between press and release cannot paste into another
  window.

### KB04 — Insert text into the focused editor (0.9.0)

- **Status:** done 2026-12-24, 0.9.0 ([W188](../work/W188-insert-text))
- **Who:** agent
- **Needs:** KB03
- **Claim:** src/wire/ime.c, include/tam-pane/wire/ime.h, src/ipc.c,
  src/ipc_proto.c, include/tam-pane/ipc.h, arch/ipc.md, arch/wire-ime.md,
  tests/
- **Do:** Add insert-text WINDOW-ID LENGTH, followed by that many bytes of
  UTF-8 (at most 40,000). Send commit_string and done on the enabled text
  input. Split at UTF-8 boundaries into pieces of at most 4,000 bytes. Reply
  with one of inserted, no-editor, sensitive, terminal-multiline,
  focus-changed, composing or locked. Check everything before sending the
  first piece. The compositor reads no typed text for this.
- **Check:** make test-wire-server, make test-input and make test-headless,
  with new cases for each reply.
- **Done when:** A 10,000-character macro with multi-byte text arrives once
  and unchanged. Password purpose or hidden-text hints get nothing. Every
  refusal sends nothing. It works with tam-input, with another input method
  and with none.

### KB09 — Load action files and run by ID (0.9.1)

- **Status:** done 2026-12-24, 0.9.1 ([W189](../work/W189-load-action-files))
- **Who:** agent
- **Needs:** KB04, KB08
- **Claim:** src/actions.c, src/lua_bindings.c, src/chord.c,
  src/ipc_proto.c, include/tam-pane/, arch/, tests/, Makefile
- **Do:** Read the system and user files through libtam-actions on start and
  reload. Add them to the binding list, the composer menu and an actions
  query with a content hash. Insert text directly by ID. Without a user
  file, behave exactly as 0.9.0. A bad file keeps the last good set and
  reports file and line. A Lua binding and an action on one chord is a
  reported conflict.
- **Check:** make test-unit, make test-input and make test-headless.
- **Done when:** The same action runs once by held chord, built chord, menu
  and ID. A broken edit during a session changes nothing. Emergency and VT
  keys work with no file, a bad file and a locked screen.

### KB13 — Show and run sequences in the composer (0.9.2)

- **Status:** done 2026-12-24, 0.9.2 ([W190](../work/W190-composer-sequences))
- **Who:** agent
- **Needs:** KB09, KB12
- **Claim:** src/chord.c, src/chord_overlay.c, src/input/keyboard.c,
  src/events.c, tests/, keys/
- **Do:** Add a sequence state over the libtam prefix lookup. Show the steps
  so far, the next keys with titles, and how to leave. Draw non-ASCII titles
  or show the action ID. Emit the state as chord events. Clear it on focus
  change, lock, keymap change and reload.
- **Check:** make test-unit, make test-input and make test-headless. Try
  every letter from both opening keys.
- **Done when:** All KB12 fixtures pass. Caps letters, accents by mark, solo
  Right Alt, held AltGr, menu search and Ctrl+Esc behave as before. After a
  cancel, the next key types normally.

## Dependencies, risks and open points

Reuses libtam-keymap and the existing text-input code. No extra keyboard
hook. A wrong prefix could swallow ordinary typing, so ambiguous defaults
are refused at load. Fred decides the sequence and cancel keys in KT4.
