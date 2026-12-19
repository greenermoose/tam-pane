# Wayfire

*Notes updated from starter notes and repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; stacking/3D-effects compositor (Compiz-like) with optional tiling via plugins such as `simple-tile` (borderline entry: stacking-first, tiling is a plugin).
- **Language / config / size:** C++; INI-style config. Exact SLOC not verified via search.
- **License & status:** MIT; actively developed open-source Wayland compositor.
- **Foundation / base:** wlroots (GLES renderer, plus experimental Vulkan/Pixman backends depending on version).
- **Repository:** https://github.com/WayfireWM/wayfire
- **Scope:** Modular, plugin-driven 3D Wayland compositor where both core desktop behaviors and visual effects (cube, wobbly windows, blur, `simple-tile`) are implemented as plugins in the `wf::` namespace.

## Ideas worth taking

- **Effects as separate units over a stable render interface.** `adopt` the principle (originally noted at P5; `tam-pane 0.8.42` keeps effects behind a narrow interface).
  - Our effects module must remain removable without touching core window management, and idle desktops draw no frames.
- **A "render manager" that owns damage and frame scheduling.** `consider` (originally noted at P5).
  - Centralizing damage tracking and frame pacing (comparable to Wayfire's `render-manager.cpp`) makes it easier to enforce energy-first zero-frame-when-idle behavior and clean DPMS blanking/wake.

## Things to avoid

- **Shared-object plugins.** Dynamic `.so` plugins carry ABI fragility across upgrades (the same pitfall seen in Hyprland, which is retired under D287) and broaden the compositor's crash surface; `tam-pane` uses compiled C17 modules and sandboxed Lua 5.5 instead.
- **wlroots / Pixman / heavy C++ framework stack.** `tam-pane` builds its own Wayland server in C17 on `libtam` + Mesa (EGL, GLES2, GBM) + direct `libinput` with no wlroots, pixman, xkbcommon, or XWayland.
- **Continuous 3D effects.** Eye-candy loops conflict with `tam-pane`'s energy-first design.

## Where to look

- https://github.com/WayfireWM/wayfire
- `src/core/` (including `render-manager.cpp`)
- `src/api/wayfire/` (public plugin interfaces)
- `plugins/tile/` (`simple-tile` plugin)
