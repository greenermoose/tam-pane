# Notion

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual static-frame tabbed tiling (fork/continuation of `Ion3`), where the screen is split into non-overlapping frames that hold windows as tabs and do *not* auto-resize existing tiles when new windows open.
- **Language, config & size:** C core with Lua extensibility and configuration (bindings, styles, layouts, hooks). Exact line count not verified via search.
- **License & status:** LGPL-2.1-or-later; active continuation of `Ion3` (same maintainer, Arnout Engelen / `raboof`, behind the Wayland experiment `volare`).
- **Foundation / base:** Xlib (X11).
- **Repository:** `https://github.com/raboof/notion`
- **Scope:** Predictable, non-jumping static frames with tabs and Lua scripting, built for users who dislike dynamic reshuffling when transient or auxiliary windows appear.

## Ideas worth taking

- **Non-resizing frames / predictable geometry when opening windows.** `consider` *(relates to `tam-pane 0.8.42`'s `scroller` and `monocle` layouts)*.
  - `tam-pane`'s `scroller` layout already shares the core ergonomic benefit: opening a new window does not crush or resize existing columns. Static tabbed frames take this further by keeping every region fixed until the user explicitly resizes or splits.
- **Lua-scripted bindings, styles, and window hooks.** `adopt` *(already in `tam-pane 0.8.42` via budgeted, live-reloading Lua 5.5)*.
  - Long-lived confirmation that C core + Lua configuration ages well across decades.

## Things to avoid

- **Static frames as the primary layout model.** Requires deliberate upfront geometry management and breaks down on mixed laptop/external monitor sizes; `tam-pane 0.8.42` prefers dynamic layouts remembered per tag (`dwindle`, `master`, `scroller`, `monocle`) plus a floating scratchpad.
- **Drawing tab bars inside the compositor core.** Adding text rendering and tab chrome inside `tam-pane` would pull in font/text-layout dependencies (like Pango/Cairo) and raise idle rendering work. Keep chrome minimal and panels inside `tam-dock`.
- **Unbounded Lua hooks.** `tam-pane` caps Lua execution with an instruction budget, wall-clock deadline, memory cap, and non-blocking calls only.

## Where to look

- `https://github.com/raboof/notion` (repository README, `LICENSE`, and Lua configuration docs)
- `volare.md` (Wayland Sway-fork experiment by the same maintainer adapting Notion's tabbed-frame model)
