# Fireplace

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic, modular window manager/compositor.
- **Language / config / size:** Rust; size not measured.
- **License & status:** MIT; archived/historical (2017).
- **Foundation / base:** `wlc` (pre-Smithay era).
- **Repository:** `https://github.com/Drakulix/fireplace`
- **Scope:** Modular WM library plus reference compositor built before the Rust `Smithay` ecosystem matured (Drakulix later became a core Smithay maintainer).

## Ideas worth taking

- **Library/policy separation for compositor mechanics.** `reject` `tam-pane 0.8.42` already structures itself as small C17 modules with zero global state over `libtam`; extracting a generic third-party WM library is unnecessary overhead for a single-project compositor.
- **Explicit modularity before heavy frameworks.** `consider` Keeping layout, IPC, and rendering cleanly separated inside `tam-pane` achieves Fireplace's maintainability goal without adopting a Rust/Smithay stack.

## Things to avoid

- **Building on deprecated high-level compositor wrappers (`wlc`).** `wlc` was deprecated in favor of `wlroots`, and `tam-pane` intentionally builds directly on `libtam`, Mesa, and `libinput` with no wlroots/pixman/xkbcommon/XWayland.
- **Framework-first over-abstraction.** Designing a general-purpose WM library before shipping a working desktop slows iteration and adds dead indirection.

## Where to look

- `https://github.com/Drakulix/fireplace` (archived reference repository).
