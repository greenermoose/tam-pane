# B57: Multiline text macro silently fails in a terminal after actions import

- **Status:** Confirmed
- **Severity:** medium
- **Affected versions:** 0.9.1, 0.9.2
- **Fixed in:**
- **Reported:** 2026-12-25, Fred
- **Found by:** KT2 desktop trial (after KT3 `tam-macro import`).

## What happens

After importing macros into the shared user actions file (`tam-macro import`),
triggering a two-line (or multiline) text macro while focused in `tam-last` at
the `tam-clam` prompt inserts nothing and gives no feedback. Single-line
macros in an editor work and leave the clipboard untouched.

## What should happen

Triggering a multiline text macro at the `tam-clam` prompt in `tam-last`
inserts all lines via bracketed paste so nothing executes by itself.

## Steps to reproduce

1. Import macros into the user actions file (`tam-macro import`) so
   `tam-pane` loads and runs `TAM_ACTION_TEXT` entries directly.
2. Define a text macro whose body contains at least one newline.
3. Focus a `tam-last` terminal at the `tam-clam` prompt.
4. Trigger the macro (by held chord, built chord, sequence, or menu).
5. Observe that nothing is inserted.

## Cause

1. `tam-last` sets its `zwp_text_input_v3` content purpose to `terminal`
   (`13`) via `tam-atom` (`src/wl/window.c`).
2. `tp_wire_ime_insert()` (`src/wire/ime.c`) refuses any text containing
   `\n` or `\r` when `purpose == 13` and returns
   `TP_WIRE_IME_TERMINAL_MULTILINE` without sending `commit_string`.
3. Before KT3, `tam-pane/macros.lua` ran `tam-macro`, which caught
   `terminal-multiline` and fell back to `tam-copy` plus `Ctrl+Shift+V`.
4. After KT3 (KB09), `tam-pane` runs `TAM_ACTION_TEXT` actions directly
   through `tp_actions_run_id()` (`src/bindings.c`). Every keyboard and
   composer caller (`src/input/keyboard.c`, `src/bindings.c`) passes `NULL`
   for `text_status_out` and discards the `TP_WIRE_IME_TERMINAL_MULTILINE`
   result, with no fallback.

`tam-last` already handles multiline `commit_string` safely via bracketed
paste (`on_ime_commit()` -> `text_needs_paste()` -> `paste_text()`, KB05 in
`tam-last 0.3.24`), so the text never reaches it.

The same gap applies when `tp_actions_run_id()` gets `TP_WIRE_IME_NO_EDITOR`
in a client without `zwp_text_input_v3`.

## Fix and verification

Pending Fred's choice of direction:

- **Option A:** Allow direct multiline `commit_string` delivery to `tam-last`
  (preserving the clipboard), while keeping the `terminal-multiline` refusal
  for unknown terminals.
- **Option B:** Handle `TP_WIRE_IME_TERMINAL_MULTILINE` (and optionally
  `TP_WIRE_IME_NO_EDITOR`) in `tp_actions_run_id()` with a guarded paste
  fallback (replacing the clipboard on fallback).
