# zephwm

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, manual tiling (reported as a tiny i3-compatible tiler).
- **Language, config & size:** Zig; config format and codebase size unknown.
- **License & status:** Unknown; no public repository verified.
- **Foundation/base:** Direct XCB (per CSV metadata).
- **Repository:** None verified.
- **Scope:** Standalone minimalist X11 manual tiling window manager.

## Ideas worth taking

- **Direct low-level protocol access without heavy wrapper stacks.** `adopt` — parallels `tam-pane 0.8.42` using `libtam` + Mesa + direct `libinput` (no wlroots, pixman, xkbcommon, or XWayland).
- **Tiny footprint with i3-like predictability.** `consider` — clarity of behavior is good, though `tam-pane 0.8.42` prefers its 4 dynamic layouts over manual i3 containers.
- **i3 compatibility layer.** `reject` — unnecessary complexity and X11-shaped assumptions for `tam-pane`.

## Things to avoid

- **Zig toolchain dependency.** `tam-pane` is strictly C17 with plain Make.
- **Relying on unverified claims.** Without a public source tree, no implementation details should be assumed or reused.

## Where to look

- Historical; no verified public repository.
