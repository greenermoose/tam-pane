# tam-pane keybindings and one-handed composer

`tam-pane` follows the [Tamlinux keybinding standard](https://github.com/greenermoose/tam-idol/blob/dev/keys/keybindings.md).

## Layer ownership

- `tam-pane` owns `Meta` (`Meta`, `Meta+Shift`, `Meta+Ctrl`; `Meta+Alt` is reserved for user text macros). Applications never bind `Meta`.
- Emergency quit (`Ctrl+Alt+Shift+Backspace`) and VT switches (`Ctrl+Alt+F1`–`F12`, when `tam-pane` owns the session) are built in and never depend on Lua config or action files.
- Shared desktop and editor actions load through `libtam-actions` on startup and reload; a bad edit keeps the last good action set active.

## One-handed chord composer and sequences

The composer has five states (`idle`, `pluripotent`, `building`, `sequence`, and `caps_lock`) with **no timeouts**:

- **Primary opening key (`Caps Lock`):** Opens `pluripotent` from `idle`. Pressing `a`–`z` enters `caps_lock` and types that letter uppercase.
- **Secondary opening key (solo `Right Alt` tap):** Press and release with no intervening key opens untouched `building` (preserving held `AltGr`). From `caps_lock`, it returns to `caps_lock` on completion or cancel.
- **Sequences *(trial defaults until KT4)*:**
  - Unmodified `Enter` (`Return` or `KP_Enter`) at the untouched composer (`pluripotent` or untouched `building`) enters `sequence` at depth 0.
  - Matching prefix steps advance the sequence and display the next valid keys with their ASCII titles (or the action ID when no font file can be read and the title is not ASCII).
  - Matching prefix-free leaves run immediately and return to `idle` (or `caps_lock`).
  - Unmatched keys are consumed without leaking to the focused application.
  - Unmodified `Backspace` steps up one level; at depth 0 it returns to the untouched composer (`pluripotent` if opened by `Caps Lock`, untouched `building` if opened by `Right Alt`).
  - Unmodified `Escape` or the opening key cancels and returns to `idle` (or `caps_lock`).
  - Held modifier + `Escape` (e.g. `Ctrl+Escape`) exits `sequence` and dispatches or forwards as a chord, never as a sequence cancel.
- **Mouse:** Moving the mouse never closes the composer and never changes the focused window or the display while it is open. Clicking another window closes it.
- **`PrtSc`:** Without a modifier it takes a screenshot at once, with the composer in the picture, and leaves the composer as it was. While you pick the area, the keys go to the picker. With a modifier built or held it is a chord like any other.
- **Context resets:** Focus change, screen lock, keymap/layout change, and config/actions reload cancel any active composer state immediately without running an action.
