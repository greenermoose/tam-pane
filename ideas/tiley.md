# tiley

*Notes from repository/docs checked via web search (2026-12-19). Repository appears public on GitHub, though detailed README/license text was not fully returned in search snippets; unconfirmed items are noted honestly.*

## What it is

- **Protocol & tiling style:** Wayland; tiling (exact tiling algorithms not confirmed from search results).
- **Language / config / size:** C++ (using Louvre's object-oriented C++ API). Config format and exact LOC/size not confirmed from search results.
- **License & status:** License not confirmed from search results. On hold / maintenance pause awaiting upstream Louvre v3 and companion libraries (`Cuarzo`, `Ream`, `Kay`) before active development resumes.
- **Foundation / base:** Louvre (`LScene`, `LView`, `LSurfaceView` scene-graph/compositor library by Cuarzo Software).
- **Repository:** https://github.com/creamIcec/tiley
- **Scope:** A customizable tiling Wayland desktop manager built on the Louvre C++ library, with custom vertex/fragment shader experiments for window styling (rounded corners and borders).

## Ideas worth taking

- **Custom shaders isolated for border/corner styling.** `consider`
  - Isolating simple border/corner shading inside the renderer rather than modifying layout logic aligns with `tam-pane 0.8.42`'s narrow effects interface—provided idle frames are never redrawn.
- **Cautionary lesson on upstream framework churn.** `adopt` (design lesson)
  - `tiley` paused waiting on Louvre v3 and companion rewrites (`Cuarzo`, `Ream`, `Kay`). `tam-pane` avoids this dependency risk by owning a compact Wayland server directly on `libtam` + Mesa + direct `libinput` instead of building on a young third-party compositor framework.

## Things to avoid

- **C++ object-oriented framework hierarchies (`LScene` / `LView` / `LSurfaceView`).** Heavy OOP abstractions and external framework lifecycles conflict with `tam-pane`'s C17, plain Make, zero global state, and small single-purpose module discipline (<= ~800 lines).
- **Stalling compositor work on external v3 rewrites.** Small, owned interfaces age far better than betting the compositor on a fast-moving third-party framework.

## Where to look

- https://github.com/creamIcec/tiley (check README, `LICENSE`, and shader code directly before acting on any notes)
