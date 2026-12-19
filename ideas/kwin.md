# KWin

*Notes updated from starter notes and repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Both (Wayland + X11); desktop/stacking-first with custom snap/tile layouts (e.g., `Meta+T` Tile Layout Editor since Plasma 5.27/6) rather than a full dynamic tiling-WM workflow.
- **Language / config / size:** C++ (with JavaScript/QML scripting API and KConfig); very large codebase (exact SLOC not verified via search).
- **License & status:** GPL-2.0-or-later; actively developed as KDE Plasma's window manager and compositor.
- **Foundation / base:** Own Wayland/DRM/X11 backends built on Qt / KDE Frameworks.
- **Repository:** https://invent.kde.org/plasma/kwin
- **Scope:** Full desktop environment compositor supporting X11 and Wayland, advanced color/HDR/multi-monitor management, KPackage scripting, and extensive window rules.

## Ideas worth taking

- **Scripting window management,** with an API of windows, outputs and signals. `adopt` (originally noted at P2; delivered in `tam-pane 0.8.42` via embedded Lua 5.5 with instruction budget, wall-clock deadline, memory cap, non-blocking calls only, and live reload).
  - Keeping the script surface focused on windows, outputs, and events — without exposing unsafe internals — matches KWin's conceptual model while avoiding QML/JavaScript weight.
- **Mature handling of multi-monitor, HDR and colour management.** `consider` as a reference (originally noted for P3 and later).
  - KWin is a strong protocol and edge-case reference as Wayland multi-output, scaling, and color management evolve on `libtam`.
- **Window rules with an interactive "detect window properties" helper.** `consider` (originally noted at P2, 0.1.3, via IPC).
  - KWin's crosshair property picker populates match criteria from the clicked window's Wayland app ID/title; `tam-pane` can expose an equivalent query cleanly via `tam-pane msg` / `tam-dock` without baking a settings UI into the compositor.

## Things to avoid

- **Size and the Qt / KDE Frameworks dependency.** Directly contradicts `tam-pane`'s C17, plain Make, zero-global-state, small single-purpose module (<= ~800 lines) design on `libtam`.
- **Dual X11 + Wayland architecture and stacking-first tile compromises.** XWayland is retired in `tam-pane`, and KWin's native tiling is explicitly designed for snap zones rather than keyboard-first dynamic tiling.
- **Unbounded script runtime.** KWin scripts run JavaScript/QML inside the compositor; `tam-pane`'s Lua 5.5 sandbox enforces instruction budgets, wall-clock deadlines, memory caps, and non-blocking calls.

## Where to look

- https://invent.kde.org/plasma/kwin
- `src/scripting/` (JS/QML scripting API)
- `src/rules.cpp` and `src/rules.h` (window rule matching engine)
- `src/kcms/rules/` (Window Rules UI / property-detection frontend)
