# bspwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; hybrid manual/automatic binary-space-partitioning (BSP) tree tiling where windows are leaves of a full binary tree and internal nodes split horizontally or vertically by ratio.
- **Language, config & size:** C; configured by an executable shell script (`$XDG_CONFIG_HOME/bspwm/bspwmrc`) invoking `bspc` commands over a dedicated socket. No built-in keybindings (delegated to `sxhkd`). Exact line count not verified via search.
- **License & status:** BSD 2-Clause (Simplified BSD License; Arch Linux and LinuxLinks confirm BSD-2-Clause, matching the starter notes). Active/stable (note: search did not check latest commit date).
- **Foundation / base:** XCB (X11).
- **Repository:** `https://github.com/baskerville/bspwm`
- **Scope:** Focused window-placement engine driven entirely through `bspc` IPC, cleanly separating policy/scripts from core tree management.

## Ideas worth taking

- **Binary space partitioning with "preselection".** `adopt` *(in `tam-pane`, 0.0.4)*.
  - Choose the direction (`west`, `south`, `north`, `east`) or ratio where the next window splits before opening it.
- **Every action available over the socket.** `adopt` *(in `tam-pane`, 0.2.3; line-based Unix-socket IPC via `tam-pane msg` in `0.8.42`)*.
  - The IPC is the API: scripts, `tam-dock`, and external helpers all drive the same compositor actions.
- **Automatic schemes (`longest_side`, `alternate`, `spiral`) as named options.** `adopt` *(verdict preserved from starter notes; `P2 settings`)*.
  - Named insertion rules let users pick how new leaves split without changing the underlying binary tree representation.

## Things to avoid

- **Needing a separate hotkey daemon (`sxhkd`).** Splitting keybindings into a second mandatory daemon complicates session startup, chord overlays, and Wayland input security. `tam-pane 0.8.42` handles bindings and its one-handed chord composer/overlay directly via `libinput` and Lua 5.5.

## Where to look

- `https://github.com/baskerville/bspwm` (repository README and docs)
- `src/tree.c` and `doc/bspwm.1.asciidoc` (from starter notes; verify paths directly if cloning)
