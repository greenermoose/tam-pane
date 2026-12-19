# sdorfehs

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual non-overlapping **frames** (one visible window per frame, cycling through a window list assigned to it), plus virtual screens with independent frame layouts.
- **Language / config / size:** C; plain-text config.
- **License & status:** GPL-2.0 or later (retains `ratpoison`'s license); dormant/unknown.
- **Foundation / base:** Descendant of `ratpoison` (GNU Screen–inspired) using Xlib, adding virtual screens and improved EWMH/compositor hints.
- **Repository:** <https://github.com/jcs/sdorfehs>
- **Scope:** Keyboard-only frame-based WM using prefixed modal bindings (default `Ctrl+a`).

## Ideas worth taking

- **Prefixed/modal chord entry (`Ctrl+a` lineage).** `adopt` (already supported conceptually by `tam-pane 0.8.42`'s chord composer). Prefix chords avoid colliding with app keybindings inside terminals and editors.
- **Independent per-output/virtual-screen layout state.** `adopt` (already aligned with `tam-pane`'s 9-tag Set/Mirror/Omarchy multi-monitor model).
- **One visible window per frame with fast cycling.** `consider` as comparison point for `tam-pane`'s `monocle` layout and floating scratchpad — minimal visual clutter helps deep-focus work.

## Things to avoid

- **Manual-only frame splitting as the sole workflow.** Slow for bursty window creation; `tam-pane` prioritizes automatic tiling (`dwindle`/`master`/`scroller`/`monocle`).
- **Defaulting prefix to `Ctrl+a`.** Collides heavily with GNU Screen, tmux, readline beginning-of-line, and shell habits.
- **GPL-2.0+ code reuse.** Ideas only without explicit license compatibility review.

## Where to look

- <https://github.com/jcs/sdorfehs>
