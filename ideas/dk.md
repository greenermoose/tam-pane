# dk

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic list-based (multi-stack layouts, gaps/padding, dynamic workspaces usable on any monitor).
- **Language / config / size:** C; compile-time defaults in `config.h` plus runtime executable config script `~/.config/dk/dkrc` driving `dkcmd`; exact line count not checked via web search.
- **License & status:** MIT License; active.
- **Foundation / base:** XCB (`xcb-proto`, `libxcb`, `xcb-util`, `xcb-util-wm`, `xcb-util-cursor`, `xcb-util-keysyms`). Verified XCB from build dependencies.
- **Repository:** https://bitbucket.org/natemaia/dk (mirror references also appear on GitHub)
- **Scope:** Minimalist, scriptable X11 tiling window manager in the `dwm`/`bspwm`/`xmonad` vein with no built-in status bar, font rendering, or hotkey daemon.

## Ideas worth taking

- **Zero built-in UI extras (no bar, no font renderer).** `adopt` (already in `tam-pane 0.8.42` via `tam-dock`, D287).
  - Keeping font rendering and bar chrome out of the WM process reduces attack surface, code size, and idle redraws.
- **Command-and-status CLI IPC (`dkcmd`).** `adopt` (already in `tam-pane 0.8.42`).
  - Both querying state and mutating layout/window settings go through one companion CLI tool (`dkcmd`), matching `tam-pane msg` over its line-based Unix socket.
- **Multi-stack list-based tiling.** `consider`.
  - A list-based layout with multiple adjustable stacks combines `dwm`'s simplicity (no brittle BSP tree invariants) with flexible multi-column splits for wide screens.
- **Workspaces movable to any monitor dynamically.** `consider`.
  - Allowing workspaces/tags to float freely across monitors parallels `tam-pane 0.8.42`'s Set/Mirror/Omarchy multi-display tag modes; worth checking how `dk` handles focus and monitor disconnect edge cases.

## Things to avoid

- **Shell-script runtime config (`dkrc`) as the sole config mechanism.** Executing arbitrary shell commands during reload/startup is unbounded and blocking, whereas `tam-pane` uses embedded Lua 5.5 with instruction budget, wall-clock deadline, memory cap, and non-blocking calls only.
- **Compile-time `config.h` defaults paired with external hotkey daemon (`sxhkd`).** `tam-pane` handles config via live-reloaded Lua and built-in one-handed chord composer/overlay directly over `libinput`.
- **X11/XCB-only architecture.** Incompatible with `tam-pane`'s Wayland-only `libtam` stack.

## Where to look

- Repository: https://bitbucket.org/natemaia/dk
- Config/IPC referenced in docs: `config.h`, `~/.config/dk/dkrc`, `dkcmd`
