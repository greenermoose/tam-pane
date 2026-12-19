# Bluetile

*Starter notes from known design, CSV metadata, and historical summary check (2026-12-19); darcs repo not cloned.*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling (GNOME-integrated, mouse-friendly `xmonad` preset).
- **Language / config / size:** Haskell; plain text rc configuration; size not measured.
- **License & status:** BSD-3-Clause; historical (0.6, 2011; ideas merged into `xmonad-contrib` as `XMonad.Config.Bluetile`).
- **Foundation / base:** Xlib via `xmonad`.
- **Repository:** Historical darcs URL `http://code.haskell.org/~jav/bluetile/` (likely dead); preserved concepts in `xmonad-contrib`.
- **Scope:** Jan Vornberger's attempt to make `xmonad` approachable for newcomers migrating from floating desktops via sensible defaults, mouse drag/drop integration, a floating layout, and GNOME session compatibility.

## Ideas worth taking

- **Sensible zero-config defaults with discoverable controls.** `consider` New users should not need to read a language manual before moving, resizing, or switching layouts; `tam-pane 0.8.42` benefits from keeping default bindings, chord hints, and `tam-dock` affordances welcoming without sacrificing keyboard speed.
- **Full GNOME desktop-environment coupling.** `reject` `tam-pane` targets a lean, independent Tamlinux desktop (`tam-dock`, direct `libtam`), not legacy GNOME session APIs.

## Things to avoid

- **Heavy Haskell toolchain and runtime dependency.** `xmonad`-style compile-on-config workflows slow iteration and bloat system footprint compared to C17 + sandboxed Lua 5.5.

## Where to look

- `http://code.haskell.org/~jav/bluetile/` (historical darcs URL, likely offline) and `XMonad.Config.Bluetile` in `xmonad-contrib`.
