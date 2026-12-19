# xmonad

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling with pure functional workspace state (`StackSet` zipper) and composable layout algorithms.
- **Language, config & size:** Haskell; configured and extended directly in Haskell (recompiled). Exact line count not verified via search.
- **License & status:** BSD 3-Clause; active (paired with `xmonad-contrib` for layouts, hooks, and extensions).
- **Foundation / base:** Xlib (X11).
- **Repository:** `https://github.com/xmonad/xmonad`
- **Scope:** Minimal, stable core separating pure window-placement logic from IO/X11 side effects, plus a large community ecosystem (`xmonad-contrib`).

## Ideas worth taking

- **Pure layout functions, given a rectangle and windows, returning rectangles.** `adopt` *(already in `tam-pane 0.8.42`; pure layout logic with no global state)*.
  - Keeping layout math completely decoupled from Wayland/protocol/rendering state makes `dwindle`, `master`, `scroller`, and `monocle` easy to reason about and test in isolation.
- **Layouts as composable values (combinators and modifiers such as `smartBorders`).** `consider` *(verdict preserved from starter notes; evaluate against `tam-pane 0.8.42`'s Lua layout hooks)*.
  - Simple layout modifiers (e.g., hiding borders when only one window is visible) compose cleanly without multiplying core layout code.
- **Zipper-style `StackSet` invariants and property-based testing.** `consider` *(good testing model for pure C17 layouts)*.
  - Isolating focus/workspace state in a pure data structure lets randomized tests verify invariants like "no window appears on two workspaces" or "focus stays valid on close" without launching a display server.

## Things to avoid

- **Configuration that needs a compiler toolchain.** Recompiling Haskell to tweak keybinds or gaps raises the barrier dramatically; `tam-pane 0.8.42` uses embedded Lua 5.5 with live reload and strict execution limits.
- **Unbounded extension sprawl.** `xmonad-contrib` is great for exploration, but pulling dozens of layout variants into core conflicts with `tam-pane`'s four-layout focus (`dwindle`, `master`, `scroller`, `monocle`).

## Where to look

- `https://github.com/xmonad/xmonad` (repository README and `XMonad.StackSet` documentation)
- `XMonad/Layout.hs` and `xmonad-contrib` `Layout/` modules (from starter notes; check current layout docs before acting)
