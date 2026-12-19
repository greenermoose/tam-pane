# Cagebreak

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, manual tiling (ratpoison- and GNU Screen-inspired; windows do not auto-resize on open, user splits frames explicitly).
- **Language, config & size:** C (C11, built with Meson); plain-text command config at `$XDG_CONFIG_HOME/cagebreak/config` (or `~/.config/cagebreak/config`). Exact line count not confirmed via web search.
- **License & status:** MIT License; active, targeting recent stable `wlroots` releases.
- **Foundation/base:** `wlroots` (Cage lineage), with optional XWayland support.
- **Repository:** `https://github.com/project-repo/cagebreak`
- **Scope:** Keyboard-only manual tiling compositor with prefix-key modal commands (default `Ctrl+t`), multi-workspace and multi-monitor support, and Unix-socket IPC (`-e`, `$CAGEBREAK_SOCKET`).

## Ideas worth taking

- **Single command grammar shared by config and IPC.** `adopt` *(already conceptually aligned with `tam-pane 0.8.42`: Lua config dispatchers and line-based `tam-pane msg` IPC share actions)*.
  - Cagebreak's config file and runtime IPC socket accept the exact same command syntax, so anything scriptable over IPC is testable directly in the config file.
- **Explicit modal keymap definition (`definekey <mode> <key> <cmd>`).** `consider` *(compare against `tam-pane`'s one-handed chord composer/overlay)*.
  - Arbitrary named key modes bound to commands keep keyboard-only workflows predictable without proliferating global chords.
- **On-screen message box for config/IPC errors.** `consider` *(useful complement to `tam-pane`'s live Lua reload diagnostics)*.
  - Configurable `configure_message` overlays surface syntax or runtime command failures immediately without requiring a user to hunt through logs.
- **Opt-in privacy flag for window titles in IPC dumps (`--bs`).** `consider` *(not yet in `tam-pane 0.8.42`)*.
  - Cagebreak warns explicitly and disables exposing window titles in dump output unless opted into via `--bs` ("bad security"). Worth checking what `tam-pane msg` exposes if untrusted clients or scripts ever query state.

## Things to avoid

- **`exec <command>` via `sh -c` over IPC/config.** `tam-pane` keeps embedded Lua non-blocking and avoids shell-injection surfaces inside the compositor; launching should stay structured and non-blocking rather than invoking `sh -c` directly on arbitrary strings.
- **Manual-only tiling as the default workflow.** `tam-pane` already covers four dynamic/structured layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag; requiring manual frame splitting for everyday window opening adds friction.
- **`wlroots`, Meson, and optional XWayland.** `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput`, plain Make, and no XWayland.

## Where to look

- `https://github.com/project-repo/cagebreak` (README, releases, docs)
- Cagebreak manpages (`cagebreak`, `cagebreak-config`) for `definekey`, `configure_message`, `--bs`, and IPC socket commands
