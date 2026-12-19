# Vivarium

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling with `xmonad`-inspired desktop semantics and per-output workspaces.
- **Language, config & size:** C; relatively small codebase (a few thousand lines, exact count not verified). Configured via TOML (`config.toml`) for normal settings/keybindings/layouts, with optional compile-time C header (`viv_config.h`) for programmatic actions.
- **License & status:** GPL-3.0; unmaintained / dormant (development stalled around late 2021 / early 2022).
- **Foundation / base:** `wlroots`.
- **Repository:** `https://github.com/inclement/vivarium`
- **Scope:** Built to provide `xmonad`-like tiling semantics on Wayland without requiring Haskell configuration.

## Ideas worth taking

- **`xmonad`-inspired layout semantics without a compiler toolchain.** `adopt` *(spirit already in `tam-pane 0.8.42`)*.
  - Keeping predictable dynamic tiling rules accessible via a runtime config file rather than recompiling the WM is the right trade-off; `tam-pane` uses budgeted Lua 5.5 instead of TOML.
- **Per-output workspace semantics.** `consider` *(compare with `tam-pane 0.8.42` Set/Mirror/Omarchy multi-display modes)*.
  - Worth comparing how `vivarium` models workspace visibility and switching across multiple monitors versus `tam-pane`'s 9 tags and three display modes.

## Things to avoid

- **Split config model (TOML + compile-time C header `viv_config.h`).** Two config mechanisms create friction whenever users outgrow static options. `tam-pane 0.8.42` uses one live-reloading Lua 5.5 configuration with safety caps.
- **`wlroots` dependency.** Ties the compositor to `wlroots` release churn (one reason older small compositors go unmaintained). `tam-pane` runs directly on `libtam` + Mesa + `libinput`.
- **Relying on an unmaintained codebase.** Last substantial commits are from ~2021–2022, so treat Vivarium as a historical design note only.

## Where to look

- `https://github.com/inclement/vivarium` (repository README and config documentation)
