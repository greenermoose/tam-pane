# Krohnkite

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Runs inside KWin (Wayland + X11 via Plasma 6); `dwm`-like dynamic tiling script (tile/master-stack, monocle, columns, three-column, spread, stair, spiral, stacked, b-tree, floating).
- **Language / config / size:** JavaScript/TypeScript compiled to a KWin script (KPackage); exact repo SLOC not verified via search.
- **License & status:** MIT; actively maintained fork for KWin 6 / KDE Plasma 6.
- **Foundation / base:** KWin 6 scripting API (not a standalone compositor).
- **Repository:** https://codeberg.org/anametologin/Krohnkite
- **Scope:** Dynamic tiling layer hosted inside KDE Plasma's KWin, translating `dwm` concepts into KWin's window/output scripting signals.

## Ideas worth taking

- **Clean layout engine interface decoupled from compositor backends.** `adopt` (already embodied in `tam-pane 0.8.42`'s pure layout logic).
  - Hosting 10 layout algorithms on top of a host compositor's window API forces a narrow geometry-only layout contract — a good sanity check for keeping `tam-pane`'s layout modules pure and independent of Wayland/rendering details.
- **Three-column layout (center master flanked by two stacks) and stair/spread concepts.** `consider`.
  - Krohnkite's `threecolumnlayout` is popular on ultrawides, though `tam-pane 0.8.42` intentionally sticks to 4 core layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag; only consider adding another layout if Fred needs it.
- **Monocle and floating alongside dynamic tiling.** `adopt` (already in `tam-pane 0.8.42`).
  - `tam-pane` includes `monocle` per tag and a floating scratchpad.

## Things to avoid

- **Running as a tiling script inside a stacking compositor.** Fighting a host WM's focus, animation, and placement rules produces edge-case jitter and breaks across KWin upgrades; `tam-pane` owns its Wayland server and tiling state directly.
- **Layout sprawl (10 built-in layouts).** Maintaining stair, spread, spiral, stacked, columns, three-column, b-tree, tile, monocle, and floating inflates testing surface without proportionate daily benefit over `tam-pane`'s 4 layouts.

## Where to look

- https://codeberg.org/anametologin/Krohnkite (exact internal file paths not verified; check layout implementations for `tilelayout`, `threecolumnlayout`, `monoclelayout`, `btreelayout`, `spirallayout`)
