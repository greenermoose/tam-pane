# PeachWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic (`dwindle`, `master`, `monocle`, and floating).
- **Language / config / size:** C23 (Clang 18+ default or GCC 14+, LLD); Lua configuration. Exact LOC/size not confirmed from search results.
- **License & status:** GPL-3.0 (reported via secondary indexing; confirm directly in repo `COPYING`/`LICENSE` before reusing ideas requiring legal check). Forked from `swindle`, designed to resemble MangoWC; exact recent commit cadence not confirmed.
- **Foundation / base:** wlroots (0.20) + SceneFX (`scenefx-0.5`).
- **Repository:** https://github.com/HuntedByTheIRS/peachwm
- **Scope:** A lightweight independent Wayland compositor in modern C with Lua config, IPC, animations, and SceneFX visual effects (rounded corners, shadows, blur).

## Ideas worth taking

- **Core layout trio (`dwindle`, `master`, `monocle`) + floating.** `adopt` (already in `tam-pane 0.8.42`, plus `scroller`)
  - Matches `tam-pane`'s compact dynamic layout set; `tam-pane` adds `scroller` and remembers layout per tag across 9 tags.
- **Lua configuration in a C compositor.** `adopt` (already in `tam-pane 0.8.42` with Lua 5.5 sandbox)
  - Validates pairing a small C compositor with Lua scripting; `tam-pane` goes further with instruction budget, wall-clock deadline, memory cap, and non-blocking-only APIs.
- **Compositor IPC for external status bars.** `adopt` (already in `tam-pane 0.8.42` via `tam-pane msg`)
  - Keeps bar and panels decoupled (`tam-dock` in Tamlinux).

## Things to avoid

- **Requiring C23 + Clang 18+ / LLD.** `tam-pane` targets portable C17 and plain Make without demanding bleeding-edge toolchain defaults.
- **wlroots + SceneFX coupling.** SceneFX tracks a specific wlroots branch/ABI (e.g., 0.20 / `scenefx-0.5`), creating fragile upgrade coupling. `tam-pane` owns its Wayland server on `libtam` + Mesa/GLES2 and keeps visual effects behind a narrow interface.
- **XWayland support.** PeachWM includes XWayland; `tam-pane` intentionally omits it.
- **Unbounded Lua execution.** Any embedded Lua config must enforce `tam-pane`'s budget, deadline, and memory limits so config mistakes cannot stall the compositor.

## Where to look

- https://github.com/HuntedByTheIRS/peachwm (README and Lua/layout documentation)
- Upstream lineage: `swindle` (`https://scm.hgdump.net/aw/swindle`) and `mangowm.md` in this directory
