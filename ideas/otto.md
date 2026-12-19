# Otto

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; hybrid (stacking/floating by default with optional per-workspace tiling).
- **Language / config / size:** Rust; structured config files (e.g., TOML) for shortcuts, themes, and layered settings. Exact LOC/size not confirmed from search results.
- **License & status:** MIT License for compositor code (some bundled assets use GPL-3.0 / CC BY 4.0). Active status not confirmed beyond public GitHub repository.
- **Foundation / base:** Smithay + Skia renderer with a retained scene graph (`lay-rs`).
- **Repository:** https://github.com/nongio/otto
- **Scope:** A gesture- and animation-driven Wayland compositor and full desktop environment (includes dock, top bar, file manager, launcher, lock screen, and greeter).

## Ideas worth taking

- **Per-workspace mode switch between tiling and floating.** `consider`
  - `tam-pane 0.8.42` already remembers layout (`dwindle`, `master`, `scroller`, `monocle`) per tag and has a floating scratchpad; treating floating mode as an optional tag-level mode is worth weighing only if a real workflow needs it.
- **Clear separation of retained scene state from rendering.** `consider`
  - Otto's `lay-rs` separates hierarchical layer state (position, opacity, effects) from the renderer pass. `tam-pane` should keep a similar narrow boundary between pure layout geometry and its GLES2 renderer/effects interface—without importing a heavy scene-graph framework.
- **Scriptable IPC CLI (`otto-msg`).** `adopt` (already in `tam-pane 0.8.42` via `tam-pane msg`)
  - Otto exposes compositor control over IPC; `tam-pane` already has a simpler line-based Unix-socket IPC (`tam-pane msg`) without adopting i3's complex command grammar.
- **Exposé / live window preview overview.** `consider`
  - Useful for visual window discovery, though only behind `tam-pane`'s narrow effects interface and idle-safe (no frames drawn once settled).

## Things to avoid

- **Bundling a full desktop shell inside the compositor repo.** Including a dock, top bar, file manager, launcher, lock screen, and greeter bloats scope and couples UI to display server stability. `tam-pane` keeps bar/menu/panels in separate `tam-dock`.
- **Skia and Rust/Smithay dependency stack.** Heavy rendering libraries and framework churn conflict with `tam-pane`'s C17 + plain Make + `libtam` + Mesa/GLES2 design.
- **Elaborate decorative animations (e.g., genie minimize effects).** Continuous warp/mesh effects increase GPU wakeups and code complexity relative to `tam-pane`'s energy-first design and narrow effects interface.
- **i3-style IPC command language.** Adds parser and compatibility surface beyond `tam-pane`'s concise line-based IPC.

## Where to look

- https://github.com/nongio/otto (README, `otto-msg` IPC design, and `lay-rs` retained scene graph references)
