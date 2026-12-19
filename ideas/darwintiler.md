# darwintiler

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** Cross-platform dynamic tiling window manager/helper for macOS and X11/Linux.
- **Language / config / size:** Nim and C (no external runtime dependencies beyond Nim/C compilers); config format unverified.
- **License & status:** MIT License (per `darwintiler.nimble`); status unknown.
- **Foundation / base:** Thin native platform helpers for macOS and X11/Linux.
- **Repository:** <https://github.com/veryjos/darwintiler>
- **Scope:** "No-frills, super easy" tiling helper rather than a full compositor.

## Ideas worth taking

- **Zero external dependency builds.** `adopt` (already a core `tam-pane 0.8.42` principle via plain Make and minimal stack: `libtam` + Mesa + direct `libinput`).
- **Tiny surface area for core tiling helpers.** `adopt`. Keeping layout geometry calculation pure and dependency-free makes it easy to test outside the display server.

## Things to avoid

- **Cross-platform OS abstraction layers (macOS + X11).** `tam-pane` targets Tamlinux/Wayland directly; abstracting over macOS window APIs adds dead weight and lowest-common-denominator limits.
- **Adding Nim to the build toolchain.** `tam-pane` stays strictly C17 + plain Make (+ Lua 5.5 for config).

## Where to look

- <https://github.com/veryjos/darwintiler>
