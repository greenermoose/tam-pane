# penrose

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11 only (library, not a standalone WM); workspace-based dynamic tiling inspired by XMonad and `dwm`, with layouts, hooks, actions, scratchpads, and status-bar helpers.
- **Language / config / size:** Rust (Cargo crate); compile-time configuration in `main.rs`; exact SLOC not verified via search.
- **License & status:** MIT; active and well documented.
- **Foundation / base:** `x11rb` / XCB bindings for X11.
- **Repository:** https://github.com/sminez/penrose
- **Scope:** Minimal, hackable Rust library crate for writing your own X11 tiling window manager — notable for cleanly separating pure window-management state from protocol I/O.

## Ideas worth taking

- **Pure state layer with a "diff and render" pass into protocol I/O.** `adopt` (already a core principle in `tam-pane 0.8.42`).
  - Penrose feeds incoming protocol events into a pure logical state machine (workspaces, focus, stacking order, layout calculations) and only then diffs and applies the resulting geometry/state changes to the display server. That makes layout and tag logic deterministic, unit-testable, and free of global state.
- **Small, composable pure layout functions.** `adopt` (already in `tam-pane 0.8.42`).
  - Taking window slices and output dimensions and returning computed rectangles keeps `dwindle`, `master`, `scroller`, and `monocle` easy to reason about and test in isolation.
- **Simple, explicit hook and action primitives.** `consider` (comparable to `tam-pane 0.8.42`'s Lua 5.5 events/IPC).
  - Keeping event hooks narrow and predictable avoids sprawling callback webs.

## Things to avoid

- **Compile-time-only configuration.** Recompiling and restarting the entire session for every keybind or layout tweak conflicts with `tam-pane 0.8.42`'s live-reloaded, sandboxed Lua 5.5 config.
- **X11-only scope and workspace-only model.** `tam-pane` is Wayland-only (no X11/XWayland) and uses 9 tags with Set/Mirror/Omarchy multi-display modes rather than pure single-workspace assignment.
- **Shipping only as a library instead of a ready compositor.** `tam-pane` is a standalone C17 compositor paired with `tam-dock`.

## Where to look

- https://github.com/sminez/penrose
- https://docs.rs/penrose (API documentation and architecture overview; exact internal source file paths not verified via search)
