# Matchbox

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — single-fullscreen embedded X11 window manager (one-window kiosk/deck, not multi-window tiling).
- **Language, config & size:** C; lightweight embedded footprint, exact config format and LOC not verified.
- **License & status:** GPL-2.0-or-later (`GPLv2+`); maintained within Yocto Project / Poky embedded ecosystem (`REQUIRED_DISTRO_FEATURES = "x11"`).
- **Foundation/base:** X11 (`libx11`, `libxext`, `libxrender`).
- **Repository:** `https://git.yoctoproject.org/matchbox-window-manager/`
- **Scope:** Embedded single-window X11 kiosk/handheld window manager (historical core of Yocto's Sato desktop).

## Ideas worth taking

- **Clean single-fullscreen focus mode for constrained displays.** `adopt` — already covered in `tam-pane 0.8.42` via the `monocle` layout.
- **Low-resource discipline suited to battery-powered devices.** `adopt` — matches `tam-pane 0.8.42`'s energy-first idle goal and minimal C17 runtime.
- **Single-window-only policy.** `reject` — `tam-pane` is a full multi-window tiling compositor.

## Things to avoid

- **X11/XRender embedded stack.** Superseded by Wayland / `libtam` + Mesa + direct `libinput`.
- **GPL-2.0-or-later code reuse.** Consult design concepts only.

## Where to look

- `https://git.yoctoproject.org/matchbox-window-manager/` — project overview and embedded single-window policy.
