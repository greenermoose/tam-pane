# kranewm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling WM.
- **Language / config / size:** C++; config format unverified.
- **License & status:** BSD 3-Clause License (© 2022 Max van Deurzen); status unknown.
- **Foundation / base:** Reparenting X11 WM implementing ICCCM and EWMH standards.
- **Repository:** <https://github.com/deurzen/kranewm>
- **Scope:** Standards-compliant reparenting dynamic X11 WM written in modern C++.

## Ideas worth taking

- **Strict protocol standards compliance.** `adopt` in spirit (for Wayland protocols via `libtam` rather than X11 ICCCM/EWMH). Clean, predictable handling of client states (fullscreen, urgent, resize constraints, transient dialogs) eliminates app-specific hacks.
- **Clean state separation between WM model and display protocol.** `adopt` (matches `tam-pane 0.8.42`'s small C17 module boundaries).

## Things to avoid

- **C++ complexity and compile-time overhead.** `tam-pane` uses C17 + plain Make with zero global state.
- **Reparenting frame hierarchies.** X11-specific workaround with no place in `tam-pane`'s Wayland compositor design.
- **EWMH/ICCCM surface area.** Not applicable without XWayland (which `tam-pane` omits).

## Where to look

- <https://github.com/deurzen/kranewm>
