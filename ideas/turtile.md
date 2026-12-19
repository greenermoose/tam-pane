# turtile

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; tiling (simple customizable compositor; exact tiling algorithms not confirmed beyond catalog/docs).
- **Language / config / size:** C; `libconfig` configuration file (`-c path/to/config.cfg`) with `autostart`, `workspaces`, and `keybinds` blocks. Exact LOC/size not confirmed from search results.
- **License & status:** GPL-3.0 for code (assets/logos under CC BY-SA). Originated as a bachelor's thesis project by Miguel López López (`migueldeoleiros`) at Universidade da Coruña; recent maintenance cadence not confirmed.
- **Foundation / base:** wlroots, derived from `tinywl`.
- **Repository:** https://github.com/migueldeoleiros/turtile
- **Scope:** A small, readable C Wayland compositor featuring a Unix-socket IPC CLI (`ttcli`) with JSON output, `libconfig` configuration, up to ~50 recommended virtual desktops, and custom keybindings mapped to shell commands.

## Ideas worth taking

- **Clean Unix-socket CLI (`ttcli`) with structured, script-friendly output.** `adopt` (already in `tam-pane 0.8.42` via line-based `tam-pane msg`)
  - Simple commands like `window list`, `window cycle`, and `exit` make shell scripts and panels trivial to integrate. `tam-pane` deliberately uses line-based IPC instead of pulling in JSON parsing/serialization overhead unless needed.
- **Explicit config-file flag (`-c`).** `consider`
  - Passing an explicit config path on startup makes isolated testing, safe trial configs, and automated verification straightforward (useful alongside `tam-pane`'s live Lua 5.5 reload).
- **Readable, bounded core derived from a tiny base.** `adopt` (aligns with `tam-pane`'s <= ~800-line modules)
  - Starting from a minimal, understandable surface lifecycle keeps the C codebase auditable.

## Things to avoid

- **`libconfig` dependency for configuration.** Adding a separate config parser library buys less than `tam-pane`'s already-embedded, sandboxed Lua 5.5 engine, which handles declarative tables, expressions, and live reload cleanly.
- **Keybindings only able to spawn shell commands (`ttcli ...`).** Executing a shell process for every focus cycle or window move adds latency and fork overhead compared to direct in-process compositor actions (with IPC mirroring the same actions).
- **wlroots / `tinywl` base.** `tam-pane` owns its Wayland server on `libtam` + Mesa + direct `libinput` with no wlroots.
- **Virtually unbounded workspaces (~50).** `tam-pane`'s fixed 9 tags with `Set`/`Mirror`/`Omarchy` multi-display modes are predictable, fast to address one-handed, and easy to display in `tam-dock`.

## Where to look

- https://github.com/migueldeoleiros/turtile (README, `ttcli` CLI docs, and `libconfig` example)
