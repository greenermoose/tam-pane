# COSMIC comp

*Notes updated from starter notes and repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; optional per-workspace auto-tiling, floating, and tabbed window stacks (borderline entry: desktop compositor where tiling is a mode).
- **Language / config / size:** Rust; RON config files via `cosmic-config` under `~/.config/cosmic/com.system76.CosmicComp/v1/`. Codebase size not verified via search.
- **License & status:** GPL-3.0-only; actively developed as the compositor of System76's COSMIC desktop.
- **Foundation / base:** Smithay (`pop-os/smithay` fork), Rust/libcosmic ecosystem.
- **Repository:** https://github.com/pop-os/cosmic-comp
- **Scope:** Full desktop compositor for COSMIC, closest borderline case to standalone Wayland tilers; supports both floating and auto-tiling per workspace with drag-and-drop and OS-level window stacking.

## Ideas worth taking

- **Tiling and floating as a per-workspace toggle,** with windows dragged between tiles. `consider` (originally noted at P1, 0.0.4).
  - `tam-pane 0.8.42` already remembers its 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) per tag and supports a floating scratchpad; a pure floating mode toggle per tag remains worth evaluating.
- **Window stacks (tabs) inside the tiling tree.** `consider` (originally noted after P3).
  - Grouping multiple unrelated apps behind one tiled slot's header strip (`Super+S`, drag-to-stack, launcher routing into active stack) conserves space without deep recursive splits, though it adds SSD tab-bar rendering complexity that `tam-pane` must keep minimal.
- **Explicit focus-follows-mouse, cursor-follows-focus and similar as simple settings.** `adopt` (originally noted at P2).
  - `cosmic-comp` exposes straightforward flat knobs (`focus_follows_cursor`, `focus_follows_cursor_delay`, `cursor_follows_focus`) in its config. Preserving those as clean, explicit Lua-configurable settings fits `tam-pane` well.

## Things to avoid

- **Tight coupling to its own desktop shell.** Our shell is `tam-dock` (Quickshell and Hyprland are retired under D287), and it talks to `tam-pane` through line-based Unix-socket IPC (`tam-pane msg`).
- **Smithay / `libcosmic` stack and RON directory-per-setting config.** `tam-pane` runs its own C17 Wayland server on `libtam` + Mesa + direct `libinput` (no wlroots, pixman, xkbcommon, or XWayland) with a single sandboxed, live-reloaded Lua 5.5 config.

## Where to look

- https://github.com/pop-os/cosmic-comp
- `src/shell/layout/tiling/` (tiling layout engine)
- `src/config/` / `cosmic-comp-config` (RON configuration definitions)
