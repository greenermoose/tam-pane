# PaperWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** GNOME Shell extension (Wayland + X11); scrollable horizontal strip tiling with vertical columns per workspace and per-monitor workspaces.
- **Language / config / size:** JavaScript (GJS) / GNOME Shell extension API + `winprops` config; exact SLOC not verified via search.
- **License & status:** GPL-3.0; active community-maintained GNOME extension.
- **Foundation / base:** GNOME Shell / Mutter (not a standalone compositor).
- **Repository:** https://github.com/paperwm/PaperWM
- **Scope:** Full scrollable-tiling model layered onto GNOME Shell, including per-monitor workspaces, vertical window stacking inside columns, touchpad swipe gestures, a minimap overview, and a floating scratch layer.

## Ideas worth taking

- **Horizontally scrollable strip of variable-width columns.** `adopt` (already in `tam-pane 0.8.42` via the `scroller` layout).
  - PaperWM popularized the "paper notebook" strip model so windows stay readable instead of shrinking into narrow slivers.
- **Floating scratch layer toggled and summoned independently of the tiled strip.** `adopt` (already in `tam-pane 0.8.42` as the floating scratchpad).
  - PaperWM separates toggling the scratch layer, attaching/detaching the active window, summoning the most recent scratch window, and auto-routing utility apps (`winprops`) into the scratch layer — a clean UX checklist to compare against `tam-pane`'s scratchpad rules.
- **Touchpad gesture integration for strip scrolling.** `consider`.
  - 3-finger horizontal swipes map naturally onto the `scroller` layout when using `libinput` gesture events directly.
- **Optional minimap overview for off-screen strip columns.** `consider`.
  - Could be rendered lightly on demand in `tam-dock` or an overlay without keeping idle frames running.

## Things to avoid

- **Coupling tiling to GNOME Shell / Mutter internals.** Extension API churn forces perpetual compatibility workarounds; `tam-pane` owns its Wayland server on `libtam`.
- **Heavy compositor-side overview animations.** Continuous rendering conflicts with `tam-pane`'s energy-first rule that an idle desktop draws no frames.

## Where to look

- https://github.com/paperwm/PaperWM (exact internal file paths not verified; check README/docs for scratch layer and `winprops`)
