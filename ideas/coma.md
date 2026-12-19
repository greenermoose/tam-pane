# coma

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** Originally an X11 keyboard-driven tiling WM; **later converted by its author into an SDL2-backed tiling terminal emulator** running across macOS, Linux (X11/Wayland), and other platforms.
- **Language / config / size:** C; config format unverified.
- **License & status:** ISC License; pivoted away from being an X11 WM.
- **Foundation / base:** Originally X11; current repo uses SDL2.
- **Repository:** <https://github.com/jorisvink/coma>
- **Scope:** Minimalistic keyboard-driven tiling terminal (historically X11 tiling WM).

## Ideas worth taking

- **Keyboard-driven minimalism.** `adopt` in spirit (already central to `tam-pane 0.8.42`).
- **Recognizing when a "WM" is really a multiplexer.** `consider` as scope check: workflows that only tile terminals often belong in a terminal multiplexer or `tam-pane`'s `scroller` layout rather than adding special-case WM modes.

## Things to avoid

- **Conflating WM and terminal emulator.** `tam-pane` manages arbitrary Wayland clients cleanly; keep terminal emulation out of the compositor.
- **SDL2 abstraction layer.** `tam-pane` talks directly to `libtam` + Mesa + `libinput` without an extra cross-platform toolkit.

## Where to look

- <https://github.com/jorisvink/coma>
