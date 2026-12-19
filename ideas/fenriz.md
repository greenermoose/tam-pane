# fenriz

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic + scrolling (dwindle BSP layout, floating, fullscreen, pinned windows, per-window rules; batch notes also mention scrolling and paired/flippable windows, though web snippets focused mainly on dwindle BSP).
- **Language, config & size:** C++23; plain-text Hyprland-like config (`~/.config/fenriz/fenriz.conf`). Exact line count not confirmed via web search.
- **License & status:** MIT License; active.
- **Foundation/base:** `wlroots` + `SceneFX`.
- **Repository:** `https://github.com/zackb/fenriz`
- **Scope:** Lightweight daily-driver tiling compositor targeting low resource use and stability, with 10 workspaces, automatic multi-monitor and laptop clamshell handling, dual Unix sockets, `fenrizctl` CLI, and optional `fenriz-desktop` companion shell (wallpaper, lock screen with PAM/biometrics, launcher, idle, notifications, OSD, polkit agent).

## Ideas worth taking

- **Separate command/state socket and read-only event socket (`FENRIZ_SOCKET` + `FENRIZ_EVENT_SOCKET`).** `adopt` *(already conceptually in `tam-pane 0.8.42` via line-based `tam-pane msg` IPC; event-stream separation keeps bars/panels decoupled)*.
  - A dedicated read-only event socket for watchers (such as bell or workspace changes) avoids polling from status bars and keeps state queries clean.
- **Automatic laptop clamshell mode.** `consider` *(check current lid-switch/output-disable handling in `tam-pane` on `slowhp`/`toughbook`)*.
  - Automatically disabling the internal panel when the lid closes with an external display attached is high-value daily-driver behavior.
- **Optional companion shell kept separate from the compositor (`fenriz-desktop`).** `adopt` *(already Tamlinux's architecture: `tam-dock` handles bar, menu, and panels outside `tam-pane`)*.
- **Paired/flippable windows (per batch metadata; unverified in returned snippets).** `consider` *(verify in repo before evaluating)*.

## Things to avoid

- **Newline-delimited JSON IPC.** `tam-pane` intentionally uses a line-based text protocol (`tam-pane msg`) so no JSON parser/encoder dependency is needed.
- **`SceneFX` woven into the compositor stack.** `tam-pane` keeps effects behind a narrow interface and draws no frames when idle.
- **C++23 + `wlroots` + Hyprland-style custom config syntax.** `tam-pane` uses C17, plain Make, zero global state, embedded Lua 5.5, and its own `libtam` Wayland server.
- **Defaulting to Quickshell / external ad-hoc bar stacks.** Tamlinux retired Quickshell under D287 in favor of native `tam-dock`.

## Where to look

- `https://github.com/zackb/fenriz` (README, `fenrizctl` IPC docs, clamshell mode and `fenriz-desktop` overview)
