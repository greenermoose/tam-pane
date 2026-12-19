# ratpoison

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; manual frame splitting (GNU Screen-style), zero decorations.
- **Language / config / size:** C; configured via plain text rc file; size not measured.
- **License & status:** GPL-2.0-or-later; dormant (1.4.9, 2017; ArchWiki still lists Active).
- **Foundation / base:** Xlib.
- **Repository:** `https://git.savannah.nongnu.org/cgit/ratpoison.git`
- **Scope:** Strictly keyboard-driven manual tiler modeled on GNU Screen with a prefix key (`C-t`), no window decorations, no mouse dependency, and external command control (`ratpoison -c`).

## Ideas worth taking

- **Single prefix key / chord model for zero keybinding collisions.** `adopt` (already in `tam-pane 0.8.42`'s chord composer).
- **Stateless CLI control command (`ratpoison -c`).** `adopt` (already in `tam-pane 0.8.42` as `tam-pane msg` line-based IPC).
- **Zero-decoration, keyboard-complete baseline.** `adopt` (matches `tam-pane`'s minimal chrome philosophy while retaining clean mouse/touchpad support).
- **Forcing manual frame splitting for every new window.** `reject` `tam-pane`'s 4 dynamic layouts (`dwindle`/`master`/`scroller`/`monocle`) eliminate repetitive split housekeeping.

## Things to avoid

- **Hostile/zero-mouse UX dogma.** Complete keyboard usability should not preclude smooth mouse/touchpad resizing, scrolling, or floating-window dragging.
- **Requiring a prefix chord for every single action.** Single-key `Super+...` bindings remain far faster for frequent focus/tag switches; reserve chords for secondary groups.

## Where to look

- `https://git.savannah.nongnu.org/cgit/ratpoison.git` (official GNU Savannah repo).
