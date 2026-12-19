# Softcore

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; scrolling (horizontal and vertical strips) + floating windows, tab-stacked windows, and scratchpads.
- **Language / config / size:** Rust; plain-text `key=value` configuration with rule syntax (e.g., `rule.notes=title="* - Notes" width=30% border=off`). Exact LOC/size not confirmed from search results.
- **License & status:** Dual-licensed MIT OR Apache-2.0 (matching the `rivetsoft/apps` monorepo). Pre-release / early development status.
- **Foundation / base:** Smithay (part of the Rivet desktop environment monorepo alongside Rivet Shell built with `egui`).
- **Repository:** https://github.com/rivetsoft/apps (docs/site: https://rivetsoft.org)
- **Scope:** A Rust/Smithay compositor tightly paired with Rivet Shell (panel, dock, launcher, settings GUI, and built-in screen-sharing picker with live preview cards).

## Ideas worth taking

- **On-screen guide panel for multi-key chords.** `adopt` (already in `tam-pane 0.8.42` via one-handed chord composer/overlay)
  - Softcore shows an indicator panel after a chord prefix (like `Mod+G`); confirms the value of discoverable chord overlays.
- **Compact window-rule matching syntax.** `consider`
  - Softcore's readable `key=value` window rules (matching title, setting width/border/floating) are easy to scan. In `tam-pane`, the same clarity maps cleanly onto declarative Lua 5.5 table rules.
- **Floating scratchpads alongside scrolling layout.** `adopt` (already in `tam-pane 0.8.42`)
  - Validates pairing a scrolling layout with a quick-access floating scratchpad.
- **Tab-stacked windows inside a column/slot.** `consider`
  - Compact alternative to adding a whole separate layout engine when several related windows share one slot; keep deferred unless Fred wants it beyond `monocle`.

## Things to avoid

- **Monorepo coupling with desktop shell and apps.** Bundling the compositor with panel, dock, launcher, and settings GUI in one repo creates coupling that `tam-pane` avoids by keeping UI in `tam-dock`.
- **Rust / Smithay + `egui` stack.** Incompatible with `tam-pane`'s C17, plain Make, `libtam` + Mesa + direct `libinput` architecture.
- **Live preview cards for every window inside the compositor.** Continuous thumbnail capture/rendering works against `tam-pane`'s energy-first goal (no frames drawn when idle).
- **In-compositor screen-share picker UI.** Keep picker UIs out of the compositor process so `tam-pane` stays small and single-purpose.

## Where to look

- https://github.com/rivetsoft/apps
- https://rivetsoft.org (Softcore compositor and rule configuration pages)
