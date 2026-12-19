# Cage

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — single maximized Wayland kiosk compositor (parent of Cagebreak, which is a tiling WM); handles dialogs, multi-output, touch/pointer/keyboard.
- **Language, config & size:** C, built with Meson; small focused codebase, exact LOC not verified.
- **License & status:** MIT; active and stable.
- **Foundation/base:** `wlroots` (optional XWayland).
- **Repository:** `https://github.com/cage-kiosk/cage`
- **Scope:** Single-application Wayland kiosk compositor, not a multi-window tiling WM.

## Ideas worth taking

- **Minimal, readable single-purpose C Wayland compositor.** `adopt` — validates `tam-pane 0.8.42`'s small-module C17 ethos and focused scope.
- **Explicit handling of dialogs alongside a single maximized surface.** `consider` — useful sanity check for `tam-pane 0.8.42`'s `monocle` layout when transient dialogs spawn over a fullscreen/monocle client.
- **`wlroots` + optional XWayland base.** `reject` — `tam-pane 0.8.42` intentionally uses `libtam` + Mesa + direct `libinput` with no `wlroots`, `pixman`, `xkbcommon`, or XWayland.

## Things to avoid

- **Meson + `wlroots` dependency churn.** Tracking `wlroots` breaking releases conflicts with `tam-pane`'s plain Make + `libtam` ownership.
- **Kiosk-only scope.** Insufficient for `tam-pane`'s 4 layouts, 9 tags, and floating scratchpad.

## Where to look

- `https://github.com/cage-kiosk/cage` — README and dialog/multi-output handling (reference only; MIT-licensed).
