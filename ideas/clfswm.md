# CLFSWM

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; recursive fullscreen frame tree (manual and dynamic layouts per frame).
- **Language / config / size:** 100% Common Lisp; configured in Common Lisp; size not measured.
- **License & status:** GPL (typically GPL-3.0-or-later); dormant.
- **Foundation / base:** CLX (Common Lisp X11 library).
- **Repository:** `https://gitlab.common-lisp.net/clfswm/clfswm.git`
- **Scope:** Fullscreen frame-tree WM by Philippe Brochard where users navigate nested frames like directories ("enter" a child frame to make it fullscreen, "leave" back to parent); a single window can appear in multiple frames simultaneously.

## Ideas worth taking

- **Same window visible in multiple logical views.** `adopt` (already in `tam-pane 0.8.42` via 9-tag bitmasks / Set-Mirror-Omarchy semantics, achieving multi-view membership without a recursive frame tree).
- **Nested fullscreen frame-tree navigation ("enter/leave directory").** `reject` Adds deep cognitive nesting and hidden-window confusion compared to flat 9 tags + `monocle` + `scroller`.

## Things to avoid

- **Heavy Lisp runtime as compositor core.** Common Lisp GC/image size and CLX-style dependencies conflict with `tam-pane`'s small C17 + plain Make + zero-global-state architecture.
- **Recursive container trees with arbitrary layouts at every node.** Hard to serialize, inspect via IPC, or explain cleanly in `tam-dock`.

## Where to look

- `https://gitlab.common-lisp.net/clfswm/clfswm.git` (official GitLab repository).
