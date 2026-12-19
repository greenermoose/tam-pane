# doors

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid (bspwm-inspired; supports floating, tiling, and scrolling layouts).
- **Language, config & size:** C; Bash rc files plus an `sxhkd`-inspired hotkey config (`doorshkrc`). Exact line count not confirmed via web search.
- **License & status:** GPL-3.0-or-later; active (developed by CreeperFace / `dy-tea`).
- **Foundation/base:** `wlroots`.
- **Repository:** `https://dawn.wine/CreeperFace/doors` (GitHub mirror: `https://github.com/dy-tea/doors`)
- **Scope:** Lightweight keyboard-driven compositor modeled on `bspwm`, pairing a C compositor with the `doorsctl` IPC CLI and a separate hotkey file (`doorshkrc`).

## Ideas worth taking

- **Clean split between compositor actions and CLI control (`doorsctl`).** `adopt` *(already in `tam-pane 0.8.42` via line-based Unix-socket IPC `tam-pane msg`)*.
  - Keeping every action callable over a thin IPC tool makes scripting, debugging, and external bars/menus straightforward.
- **Combining floating, tiling, and scrolling layouts in one small C compositor.** `adopt` *(already in `tam-pane 0.8.42`: `dwindle`, `master`, `scroller`, `monocle`, plus floating scratchpad)*.
- **Dedicated, human-readable hotkey definition surface (`doorshkrc` / `sxhkd`-style).** `consider` *(compare ergonomics against `tam-pane`'s Lua bindings and one-handed chord composer/overlay)*.
  - Separating bindings from window-management policy keeps keybind files concise and easy to audit.

## Things to avoid

- **Bash rc files as the primary configuration language.** Forking Bash scripts and invoking `doorsctl` repeatedly adds startup latency, quoting hazards, and no execution deadline/memory cap — unlike `tam-pane`'s sandboxed in-process Lua 5.5 engine with instruction budget and wall-clock deadline.
- **`wlroots` dependency.** `tam-pane` owns its Wayland server via `libtam` + Mesa + direct `libinput`.

## Where to look

- `https://dawn.wine/CreeperFace/doors` (upstream)
- `https://github.com/dy-tea/doors` (GitHub mirror; `doorsctl` and `doorshkrc` docs)
