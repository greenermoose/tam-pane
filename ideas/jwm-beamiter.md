# JWM (beamiter)

*Notes from CSV metadata and limited web search (2026-12-19). The repository README, license, and source tree could not be retrieved through web search; treat details below as unverified starter notes.*

## What it is

- **Protocol & tiling style:** Both (Wayland + X11), tag-based tiling (per CSV metadata).
- **Language / config / size:** Rust (confirmed via GitHub profile listing `beamiter/jwm` alongside GTK4 terminal `forge` and other Rust tools); config format and codebase size unknown.
- **License & status:** License unknown (not exposed in search metadata); no stable release (per CSV metadata).
- **Foundation / base:** Own DRM/KMS backend on Wayland + `x11rb`/XCB on X11 (per CSV metadata; related repo `forge` references X11/Wayland session coordination with stricter Wayland input authorization).
- **Repository:** https://github.com/beamiter/jwm
- **Scope:** Obscure dual-protocol tag-based window manager whose name collides with the longstanding C-based Joe's Window Manager.

## Ideas worth taking

- **Direct DRM/KMS backend ownership without a compositor framework.** `adopt` (already in `tam-pane 0.8.42`).
  - Both projects avoid wlroots-style meta-frameworks in favor of talking directly to kernel/display primitives; `tam-pane` uses its own Wayland server on `libtam` + Mesa (EGL, GLES2, GBM) + direct `libinput`.
- **Explicit separation of X11 vs. Wayland input authorization.** `consider`.
  - Search snippets for the author's companion terminal (`forge`) mention stricter input authorization on Wayland than X11. Worth checking if this repo is ever cloned directly, though `tam-pane` does not ship XWayland or an X11 backend.
- **Tag-based tiling.** `adopt` (already in `tam-pane 0.8.42`).
  - CSV metadata lists tag-based tiling; `tam-pane` already implements 9 tags with Set/Mirror/Omarchy multi-display modes.

## Things to avoid

- **Name collision with Joe's Window Manager.** Confuses search, packaging, and user documentation.
- **Dual X11 + Wayland backend maintenance.** Doubles platform surface area; `tam-pane` is Wayland-only and XWayland is retired.
- **Unverified, pre-release obscurity.** With no stable release or indexed docs, nothing here should be relied upon without reading the actual repository first.

## Where to look

- https://github.com/beamiter/jwm (verify README, `LICENSE`, and layout/DRM code directly before acting on any detail)
