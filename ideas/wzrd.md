# wzrd

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic reparenting window manager (Rust counterpart to kranewm).
- **Language, config & size:** Rust; config mechanism and codebase size not verified.
- **License & status:** License not verified in public summary; public GitHub repository, maintenance status not verified.
- **Foundation/base:** X11 reparenting (exact X11 binding crate not verified), ICCCM & EWMH compliant.
- **Repository:** `https://github.com/deurzen/wzrd`
- **Scope:** Standalone X11 dynamic window manager.

## Ideas worth taking

- **Explicit protocol-compliance framing (ICCCM/EWMH analogue).** `consider` — in Wayland, the equivalent is rigorous xdg-shell/layer-shell correctness and predictable focus/geometry invariants inside `libtam`.
- **Clean state separation between WM logic and protocol layer.** `adopt` — matches `tam-pane 0.8.42`'s small C17 modules and zero global state.
- **X11 reparenting architecture.** `reject` — Wayland compositors render client surfaces directly via Mesa without reparenting frame windows.

## Things to avoid

- **Rust/Cargo dependency graph.** Conflicts with `tam-pane`'s C17 + plain Make requirement.
- **Unclear license.** Do not borrow code without confirming an explicit license file in the repository.

## Where to look

- `https://github.com/deurzen/wzrd` — repository README and license check before any closer review.
