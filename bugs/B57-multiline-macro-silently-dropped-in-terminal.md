# B57: Multiline text macro silently fails in a terminal after actions import

- **Status:** Verified
- **Severity:** medium
- **Affected versions:** 0.9.1, 0.9.2
- **Fixed in:** 0.9.3; Fred's desktop trial passed 2026-12-26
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

Two-step plan agreed with Fred (Option A first to unblock KT2, then narrow
Option B compatibility fallback):

- **Step 1 (Option A — implemented on `dev`):**
  - Added `tp_wire_ime_insert_ex()` with `allow_terminal_multiline` in
    `src/wire/ime.c`, and updated `tp_native_ime_insert()` in
    `src/native_scene.c` to allow direct multiline `commit_string` delivery
    when the focused client's `app_id` is `"tam-last"` (which handles
    multiline commits as bracketed paste via KB05). Unknown terminals still
    receive `terminal-multiline` and send nothing.
  - Separated `TP_WIRE_IME_NO_FOCUS` (`no-focus`) and `TP_WIRE_IME_INVALID`
    (`invalid`) from `TP_WIRE_IME_NO_EDITOR` (`no-editor`), so `no-editor`
    strictly means an unlocked, valid-text request on a focused window that
    lacks an enabled `zwp_text_input_v3`.
- **Step 2 (Option B — implemented on `dev`):**
  - Added compositor-owned UTF-8 clipboard source support
    (`tp_wire_data_set_clipboard_text()` in `src/wire/data.c`,
    `tp_native_set_clipboard_text()` in `src/native_scene.c`) with
    non-blocking pipe writes and `tam_loop` fallback for partial writes.
  - Added `tp_actions_run_interactive()` in `src/bindings.c` and wired all
    keyboard/composer callers (`src/input/keyboard.c`, `src/bindings.c`) to
    it. On `terminal-multiline` or `no-editor`, it performs guarded
    clipboard paste (`Ctrl+Shift+v` for terminals, `Ctrl+v` otherwise) and
    logs/notifies that the clipboard was replaced. On every other refusal
    (`sensitive`, `locked`, `composing`, `focus-changed`, `no-focus`,
    `invalid`), it never touches the clipboard and logs/notifies the reason
    without exposing macro text.
