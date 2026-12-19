# plwm

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic tiling with 12 layouts (monocle, vertical/horizontal stacks, grid, left/right/top/bottom/centered master, parametric `nrows(N)` and `ncols(N)`) plus floating windows and animations.
- **Language, config & size:** Prolog (SWI-Prolog, with partial Scryer Prolog porting efforts); Prolog hooks and FIFO control; ~10–15 MB runtime memory reported; exact LOC not verified.
- **License & status:** MIT; public repository, high documentation quality reported, current activity not verified.
- **Foundation/base:** X11 (exact binding library not verified).
- **Repository:** `https://github.com/Seeker04/plwm`
- **Scope:** Standalone declarative X11 dynamic tiling window manager.

## Ideas worth taking

- **Declarative, rule-oriented layout and window policy.** `consider` — keeping layout math pure (inputs → geometry list) echoes Prolog's declarative clarity without needing a logic engine, and fits `tam-pane 0.8.42`'s zero-global-state C17 modules.
- **Parametric `nrows(N)` / `ncols(N)` layouts.** `consider` — interesting for ultrawide monitors, though `tam-pane 0.8.42`'s `scroller` layout already covers wide displays without adding to its 4 layouts.
- **FIFO/text-oriented control channel.** `adopt` — already in `tam-pane 0.8.42` as line-based IPC (`tam-pane msg`), which avoids FIFO concurrency quirks.

## Things to avoid

- **SWI-Prolog runtime and 12-layout sprawl.** Heavy runtime/memory footprint and too many overlapping layouts compared to `tam-pane`'s C17 binary and 4 focused layouts.
- **Gratuitous animations.** Work against `tam-pane`'s energy-first idle goal.
- **FIFO-only IPC.** Unix domain sockets (`tam-pane msg`) give clean bidirectional request/reply semantics without stale-pipe edge cases.

## Where to look

- `https://github.com/Seeker04/plwm` — README and layout definitions (`nrows(N)`, `ncols(N)`, master variants).
