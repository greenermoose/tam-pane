# Enlightenment

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both (mature X11 WM + experimental/integrated Wayland compositor); desktop shell-first with an optional column-based `tiling` module (1–8 vertical columns per virtual desktop, excess windows packed into the last column, hybrid with floating windows).
- **Language / config / size:** C on EFL (Enlightenment Foundation Libraries); large full-desktop codebase (exact SLOC not verified via search).
- **License & status:** Primarily 2-Clause BSD (some components/legacy files under compatible permissive terms); active longstanding project.
- **Foundation / base:** EFL (its own toolkit, rendering canvas, data structures, and X11/Wayland/DRM-KMS backends).
- **Repository:** https://git.enlightenment.org/enlightenment/enlightenment
- **Scope:** Full desktop shell and window manager where tiling is an optional module (`src/modules/tiling`, evolved from *E-Tiling* / *Tiling2*) rather than the core paradigm.

## Ideas worth taking

- **Hybrid floating + per-desktop tiling module coexistence.** `consider`.
  - Allowing regular floating windows to coexist cleanly with automatic column tiling per virtual desktop matches the practical goal behind `tam-pane`'s floating scratchpad and per-tag layout memory.
- **Direct ownership of the rendering/display stack instead of wrapping wlroots.** `adopt` the principle (already in `tam-pane 0.8.42`).
  - Like Enlightenment's own EFL/DRM-KMS path, `tam-pane` owns its Wayland server directly on `libtam` + Mesa (EGL, GLES2, GBM) + direct `libinput`.

## Things to avoid

- **Bundled full desktop shell and custom toolkit monolith (EFL).** Violates `tam-pane`'s separation from `tam-dock` and small single-purpose C17 module budget (<= ~800 lines).
- **Dual X11 + Wayland maintenance.** XWayland and X11 WM support are retired in `tam-pane`.
- **Unrestricted loadable C modules.** Same ABI/crash-surface drawbacks as dynamic compositor plugins.

## Where to look

- https://git.enlightenment.org/enlightenment/enlightenment
- `src/modules/tiling` (official merged tiling module)
