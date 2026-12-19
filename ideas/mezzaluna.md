# Mezzaluna

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, programmable dynamic tiling (windowing behavior implemented as Lua plugins; ships a `dwm`-style master-stack plugin `master.lua`).
- **Language, config & size:** Zig (targeting Zig 0.16.x) + Lua. Exact line count not confirmed via web search.
- **License & status:** License file present in repository (exact SPDX identifier not confirmed via web search — verify `LICENSE` directly before citing or reusing code); maintenance status unknown.
- **Foundation/base:** `wlroots` (`wlroots-0.20`), `pixman`, `xkbcommon`.
- **Repository:** `https://github.com/MezzalunaWM/Mezzaluna`
- **Scope:** Wayland compositor adopting a Neovim-inspired Lua plugin API (`init.lua`, `mez.hook`, keymaps, mousemaps, and lifecycle hooks like `ViewMapPre` and `ViewUnmapPost`) so users can author tiling layouts and windowing behavior in Lua.

## Ideas worth taking

- **Neovim-inspired Lua API with explicit pre/post lifecycle hooks (`ViewMapPre`, `ViewUnmapPost`).** `consider` *(compare against `tam-pane`'s existing Lua event hooks introduced in 0.1.2)*.
  - Naming hooks cleanly with `Pre` (policy decision / placement before first frame) and `Post` (notification after commit/unmap) avoids flicker and race conditions when scripts apply window rules or adjust layout state.
- **Structured `keymap` and `mousemap` APIs (press, release, repeat, modifier drags).** `consider` *(check parity with `tam-pane`'s Lua bindings and chord composer)*.
  - Treating keyboard and pointer triggers symmetrically in Lua makes custom drag/resize or chord extensions clean.
- **Layouts as Lua plugins (e.g. `master.lua`).** `consider` *(after 0.8.42; `tam-pane` already has 4 fast pure C layouts, and custom Lua layout providers remain a candidate to evaluate)*.

## Things to avoid

- **Delegating *all* built-in windowing behavior to Lua plugins.** If a plugin errors or hits a watchdog limit, core tiling should remain solid in C17.
- **Zig 0.16 churn, `wlroots-0.20`, `pixman`, and `xkbcommon`.** `tam-pane` builds in C17 with plain Make on `libtam` + Mesa + direct `libinput` (no `wlroots`, `pixman`, or `xkbcommon`).
- **Assuming unverified Lua sandboxing.** Ensure any borrowed hook or plugin idea runs under `tam-pane`'s Lua 5.5 instruction budget, wall-clock deadline, memory cap, and non-blocking rules.

## Where to look

- `https://github.com/MezzalunaWM/Mezzaluna` (README, `LICENSE`, runtime `init.lua`, `master.lua`, hook docs)
