# mahogany

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, manual tiling (modeled after StumpWM; frame-based, keyboard-driven).
- **Language, config & size:** Hybrid C backend library (`mahogany-heart`) + Common Lisp frontend (SBCL or CCL) bridged via CFFI; configured and extended in Common Lisp. Exact line count not confirmed via web search.
- **License & status:** GPL-2.0-or-later (matches StumpWM); pre-alpha / early development.
- **Foundation/base:** `wlroots` (targeting `wlroots 0.20.x` in the C backend).
- **Repository:** `https://github.com/stumpwm/mahogany`
- **Scope:** StumpWM's Wayland successor separating low-level Wayland/wlroots plumbing into a reusable C library (`mahogany-heart`) while keeping commands, configuration, and window-management logic in Common Lisp.

## Ideas worth taking

- **Clean C "heart" backend separated from high-level policy.** `adopt` *(conceptually aligned with `tam-pane`'s split between `libtam`/compositor core and Lua 5.5 policy layer)*.
  - Defining a narrow, well-typed C boundary for protocol, output, and input lifecycle keeps higher-level logic decoupled from Wayland/DRM mechanics.
- **StumpWM-style prefix/command orientation.** `consider` *(compare with `tam-pane`'s one-handed chord composer/overlay)*.
  - Predictable chord sequences let users grow muscle memory without exhausting `Super+<key>` bindings.

## Things to avoid

- **Common Lisp runtime (SBCL/CCL) + CFFI boundary.** Great for Lisp enthusiasts, but adds heavy memory/image footprint, GC pauses inside the display-server event path, and FFI complexity compared to C17 + embedded Lua 5.5.
- **Unbounded high-level runtime with no watchdog.** `tam-pane` enforces Lua instruction budget, wall-clock deadline, memory cap, and non-blocking calls only.
- **`wlroots` coupling.** `tam-pane` owns its Wayland server via `libtam` + Mesa + direct `libinput`.

## Where to look

- `https://github.com/stumpwm/mahogany` (README, `mahogany-heart` C backend architecture, Common Lisp frontend)
