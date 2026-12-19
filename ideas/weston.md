# Weston

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — Wayland reference compositor and `libweston` library with basic stacking/kiosk/desktop shells; not a tiling WM.
- **Language, config & size:** C; large reference codebase, exact LOC not verified.
- **License & status:** MIT (Expat); actively maintained upstream reference implementation.
- **Foundation/base:** `libweston`, Mesa, `libinput`, Wayland protocol suite.
- **Repository:** `https://gitlab.freedesktop.org/wayland/weston`
- **Scope:** Wayland protocol reference compositor and embeddable compositor library.

## Ideas worth taking

- **Authoritative Wayland protocol behavior and edge-case semantics.** `consider` — worth consulting as the reference spec realization when verifying `libtam` protocol correctness (damage, subsurface, frame callbacks, output hotplug).
- **Strict damage-driven rendering to stay idle when nothing changes.** `adopt` — aligns directly with `tam-pane 0.8.42`'s energy-first idle goal.
- **Using `libweston` as a base library.** `reject` — `tam-pane 0.8.42` owns its minimal `libtam` + Mesa + direct `libinput` stack instead of taking on `libweston`'s dependency surface and abstractions.

## Things to avoid

- **General-purpose shell plugin framework and multi-backend sprawl.** Unnecessary indirection compared to `tam-pane`'s small, zero-global-state C17 modules.
- **Stacking-first desktop shell assumptions.** `tam-pane` is built around 4 tiling layouts, 9 tags, and a separate `tam-dock`.

## Where to look

- `https://gitlab.freedesktop.org/wayland/weston` — reference protocol behavior, damage tracking, and output lifecycle notes.
