# awesome

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling framework with `dwm`-style tags, layouts, bar, tray, and widgets built in Lua.
- **Language, config & size:** C core with embedded Lua (`>= 5.1` or LuaJIT; supports standard Lua including newer branches up to 5.5); configured via `~/.config/awesome/rc.lua`. Exact line count not verified via search.
- **License & status:** GPL-2.0-or-later; active.
- **Foundation / base:** XCB (X11), with Lua namespaces split across `gears` (utilities), `awful` (WM/tags/layouts/bindings), `ruled` (declarative rules, evolved from `awful.rules`), and `wibox` (widget/bar framework).
- **Repository:** `https://github.com/awesomeWM/awesome`
- **Scope:** A full window-management framework where almost all user-facing behavior, layouts, rules, and bars are scripted in Lua.

## Ideas worth taking

- **The closest model for `tam-pane`'s Lua side: tags, clients, and screens exposed as Lua objects with signals.** `adopt` *(verdict preserved from starter notes; `tam-pane 0.8.42` embeds Lua 5.5 with instruction budget, wall-clock deadline, memory cap, and non-blocking calls only)*.
  - Keep the exposed `tp` surface small and versioned (see `way-cooler.md` for what happens when you mirror all of `awesome`'s API at once).
- **`rc.lua` with sane defaults shipped as a file the user copies and edits.** `adopt` *(in `tam-pane`, 0.1.0; live reload in `0.8.42`)*.
  - A readable starter script lowers onboarding cost while keeping configuration pure Lua.
- **Rules as a Lua table matched on properties.** `adopt` *(in `tam-pane`, 0.1.3)*.
  - Awesome's progression from `awful.rules` to the dedicated `ruled` module confirms declarative property-matching tables scale well for assigning tags, floating state, and overrides.

## Things to avoid

- **Drawing the bar inside the window manager (`wibox`/`wibar`).** Our bar, menu, and panels live in `tam-dock`, a separate program (Quickshell is retired under D287). Keeping UI rendering out of `tam-pane` prevents compositor stalls and keeps idle redraws at zero.
- **Lua API churn between major versions.** Awesome's API evolved substantially (e.g., `awful.rules` → `ruled`). Version the `tp` API and grow it deliberately.
- **Unbounded Lua scripts inside the compositor.** Unlike `awesome`, `tam-pane 0.8.42` enforces an instruction budget, wall-clock deadline (covering pattern matching), memory cap, and non-blocking calls only so a misbehaving config cannot wedge input or rendering.

## Where to look

- `https://github.com/awesomeWM/awesome` (repository README, docs, and `rc.lua` defaults)
- Core Lua libraries documented at `awesomewm.org`: `gears`, `awful`, `ruled` / `awful.rules`, `wibox`
- `lib/awful/` and `objects/` (from starter notes; verify exact tree layout directly before acting)
