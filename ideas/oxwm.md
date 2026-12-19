# oxwm

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic and scrolling (`master`/stack, grid, monocle, scrolling, dwindle per CSV metadata).
- **Language, config & size:** Zig with embedded Lua configuration; codebase size unknown.
- **License & status:** Unknown; repository unverified.
- **Foundation/base:** Xlib (per CSV metadata).
- **Repository:** None verified.
- **Scope:** Standalone multi-layout X11 tiling window manager.

## Ideas worth taking

- **Embedded Lua configuration.** `adopt` — already in `tam-pane 0.8.42` as sandboxed Lua 5.5.
- **Combining classic dynamic tiling with scrolling layout.** `adopt` — already in `tam-pane 0.8.42` (`dwindle`, `master`, `scroller`, `monocle`).
- **Grid layout as a fifth built-in layout.** `consider` — worth evaluating only if a concrete workflow warrants growing beyond `tam-pane`'s 4 core layouts; otherwise avoid bloat.

## Things to avoid

- **Zig + Xlib stack.** Incompatible with `tam-pane`'s C17 + plain Make + Wayland / `libtam` + Mesa architecture.
- **Unbounded layout count.** Adding overlapping layouts increases state and testing cost.
- **Unsandboxed Lua.** `tam-pane 0.8.42` explicitly sandboxes Lua 5.5; config scripts must not gain unrestricted system access.

## Where to look

- Historical; no verified public repository.
