# nimdow

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, dynamic (`dwm`-inspired tiling layouts).
- **Language / config / size:** Nim; TOML config (`config.default.toml` under `$XDG_CONFIG_HOME/nimdow/` or `~/.config/nimdow/`); exact line count not checked via web search.
- **License & status:** GPL-2.0; active beta (status per CSV; recent commit date not checked).
- **Foundation / base:** Xlib / X11 (via Nim bindings).
- **Repository:** https://github.com/avahe-kellenberger/nimdow
- **Scope:** Dynamic tiling X11 window manager written in Nim as a customizable `dwm` replacement, with a built-in status bar supporting ANSI escape codes.

## Ideas worth taking

- **Shipping a complete documented default config (`config.default.toml`).** `consider`.
  - Providing a self-contained, commented default configuration file that users copy or override lowers friction when upgrading or inspecting defaults. Useful discipline for `tam-pane`'s default Lua config documentation.
- **ANSI escape code parsing in status text (`xsetroot -name` style).** `reject`.
  - Parsing terminal ANSI escape sequences inside a WM bar is unnecessary complexity and belongs out of the compositor. In Tamlinux, `tam-dock` (D287) renders structured status state from `tam-pane msg`.

## Things to avoid

- **Built-in status bar inside the WM process.** `nimdow` renders layouts, focused window title, and status text directly inside the window manager. `tam-pane` delegates all bar, menu, and panel UI to `tam-dock` (D287).
- **Nim compiler / runtime ecosystem.** Introduces a non-standard toolchain and binding layer; `tam-pane` commits to plain C17 + Make with zero external scripting runtime beyond budgeted Lua 5.5.
- **Xlib / X11-only architecture.** Incompatible with `tam-pane`'s Wayland-only `libtam` stack.

## Where to look

- Repository: https://github.com/avahe-kellenberger/nimdow
- Default config cited in search results: `config.default.toml`
