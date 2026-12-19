# larswm

*Starter notes from known design and CSV metadata; no verified public Git repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic "two-track" tiling plus untiled (floating) windows.
- **Language / config / size:** C; size not measured.
- **License & status:** Derived from `9wm` (renamed out of respect for David Hogan's original `9wm` terms; distro specs commonly classify `larswm` 7.5.3 as GPL or permissive — exact original license file not read); archived (7.5.3, 2004; first release 2000).
- **Foundation / base:** `9wm` / Xlib.
- **Repository:** None verified (project page `http://porneia.free.fr/larswm/larswm.html`).
- **Scope:** Early dynamic tiler dividing the screen into two vertical tracks — a primary left track (typically ~2/3 width for the active window) and a stacked right track for all other tiled windows — with automatic promotion and explicit untiled/floating exceptions.

## Ideas worth taking

- **Two-track primary + stacked secondary column.** `adopt` (direct ancestor of the `master` layout already in `tam-pane 0.8.42`).
- **Explicit opt-out untiled/floating rule for dialogs and awkward apps.** `adopt` (standard rule/floating support and scratchpad already present in `tam-pane 0.8.42`).
- **Auto-promote focused secondary window into the primary track.** `reject` Surprising layout jumps on simple focus change disrupt spatial memory; `tam-pane` keeps focus movement and swap/promote explicit.

## Things to avoid

- **Implicit focus-triggers-re-layout jumps.** Automatically swapping a focused window out of the stack into the master track breaks muscle memory during rapid reading or copying between panes.

## Where to look

- `http://porneia.free.fr/larswm/larswm.html` (historical project page; no verified canonical Git repository).
