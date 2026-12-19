# LeftWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic (tag/workspace model aimed at multi-monitor and ultrawide displays).
- **Language / config / size:** Rust; configured with RON (`~/.config/leftwm/config.ron`, migrated from TOML) plus theme directories (`theme.ron` and helper scripts); exact line count not checked via web search.
- **License & status:** MIT License (some companion tools/themes use BSD-3-Clause); active.
- **Foundation / base:** X11 (Xlib per CSV metadata; exact crate layout not checked in source). Modularized with `leftwm-layouts` and companion hotkey daemon `lefthk`.
- **Repository:** https://github.com/leftwm/leftwm
- **Scope:** Standalone, Unix-philosophy X11 tiling window manager ("not a compositor, not a lock screen, not a bar") focused on themes, ultrawide/multi-monitor ergonomics, and external bar integration.

## Ideas worth taking

- **Display-server-agnostic pure layout library (`leftwm-layouts` pattern).** `adopt` (already in `tam-pane 0.8.42`).
  - Keeping rectangle splitting and layout math completely decoupled from display-server handles makes layouts unit-testable and small. Matches `tam-pane`'s pure layout logic and small single-purpose C17 modules.
- **Strict separation of WM from bar, lock screen, and compositor chrome.** `adopt` (already in `tam-pane 0.8.42` via `tam-dock`, D287).
  - LeftWM's README explicitly leaves bars (Polybar, Eww, Lemonbar) and lock screens outside the WM process, matching Tamlinux's `tam-pane` / `tam-dock` split.
- **Separating personal config from swappable themes.** `consider`.
  - Splitting functional config (keybindings, workspaces, layout defaults) from aesthetic theme files (`theme.ron` colors/borders/gaps) makes switching themes safe without touching keybindings or workspace behavior.
- **External state stream and command IPC (`leftwm-state`, `leftwm-command`).** `adopt` (already in `tam-pane 0.8.42`).
  - Clean separation between sending commands and subscribing to state updates for external bars and scripts mirrors `tam-pane msg` over its line-based Unix socket.
- **Separate external hotkey daemon (`lefthk`).** `reject`.
  - On X11 a separate hotkey daemon is common, but on Wayland input grabbing, security, and chord state belong inside the compositor alongside `libinput` and `tam-pane`'s one-handed chord composer/overlay.

## Things to avoid

- **Rust workspace / heavy crate dependency graph and external config migration churn.** Switching config formats (TOML to RON) breaks user configs, and Rust toolchains conflict with `tam-pane`'s C17 + plain Make simplicity.
- **Theme scripts running arbitrary shell hooks for wallpaper/bars.** Symlinking theme directories that execute startup scripts blurs config and code boundaries; `tam-pane` limits customization to budgeted, non-blocking Lua 5.5 and `tam-dock` styling.
- **X11-only architecture.** Verified X11-only; no Wayland backend.

## Where to look

- Repository: https://github.com/leftwm/leftwm
- Companion crates/repos cited in search results: `leftwm-layouts`, `lefthk`, `leftwm-community-themes`
- Config files: `~/.config/leftwm/config.ron`, `theme.ron`
