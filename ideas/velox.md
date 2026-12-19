# Velox

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling, `dwm`/`xmonad`-inspired and tag-based.
- **Language, config & size:** C; plain-text configuration file (`${HOME}/.velox.conf`, falling back to `/etc/velox.conf`) using hierarchical `set`, `action`, `key`, `button`, and `rule` directives. Exact line count not checked.
- **License & status:** MIT License; largely dormant (very sparse maintenance—only occasional build/protocol compatibility fixes, such as linking `swc` protocols).
- **Foundation / base:** `swc` (Michael Forney's small Wayland compositor library), using `xkbcommon` keysyms in bindings.
- **Repository:** `https://github.com/michaelforney/velox`
- **Scope:** Small, lightweight tag-based tiling window manager where tags work across outputs in an `xmonad`-inspired way (windows are not bound to one screen; selecting a tag active on another screen moves/deselects it from the original screen).

## Ideas worth taking

- **Shared tags across monitors (`xmonad`-style steal-on-select).** `consider` *(compare against `tam-pane 0.8.42` Set/Mirror/Omarchy multi-display modes)*.
  - Instead of locking each window to one output, a window displays on whichever output currently selects its tag; selecting a tag already shown on another monitor moves it there so there is no ambiguity.
- **Single-tag-per-window simplification.** `reject` *(in favor of `tam-pane 0.8.42`'s bitmask model)*.
  - Velox restricts each window to exactly one tag to avoid multi-monitor ambiguity. `tam-pane` deliberately keeps `dwm`-style multi-tag bitmasks across its 9 tags.
- **Unified declarative rule syntax (`rule <type> <identifier> <action>`).** `consider` *(already covered more flexibly by Lua rules in `tam-pane 0.8.42`)*.
  - Matching `app_id` or `title` directly to an action (such as assigning a tag) is clean and easy to read. `tam-pane` handles this via Lua tables with live reload.

## Things to avoid

- **Building on a dormant single-author compositor library (`swc`).** `swc` never reached broad ecosystem maintenance; `tam-pane 0.8.42` owns its Wayland server directly on `libtam` + Mesa + direct `libinput`.
- **`xkbcommon` keysym coupling in config.** `velox` uses `xkbcommon` keysyms; `tam-pane` omits `xkbcommon` from its stack.
- **Custom flat text config DSL without programmability.** Plain `set`/`action`/`key` files hit a ceiling quickly for dynamic layouts and rules; `tam-pane` uses budgeted, live-reloading Lua 5.5.

## Where to look

- `https://github.com/michaelforney/velox` (repository README and config documentation)
- `https://github.com/michaelforney/swc` (underlying compositor library)
