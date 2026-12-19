# Ragnar

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic stack/preset tiling window manager.
- **Language, config & size:** C (~5,000 LOC); external `libconfig` file (`~/.config/ragnarwm/ragnar.cfg` with `/etc/ragnarwm/ragnar.cfg` fallback) supporting runtime reload.
- **License & status:** GPL-3.0; public repository, current maintenance status not verified.
- **Foundation/base:** XCB (since v2.0) with `xcb-util-keysyms`, `xcb-util-cursor`, `xcb-util-wm`; ICCCM/EWMH compliant.
- **Repository:** `https://github.com/cococry/ragnar`
- **Scope:** Standalone X11 tiling window manager with built-in/integrated bar support, binary-socket IPC, and scratchpads (CSV notes built-in bar/scratchpads; search also highlights external bar integration via IPC/EWMH).

## Ideas worth taking

- **Scratchpads and runtime config reload.** `adopt` — floating scratchpad and sandboxed Lua 5.5 configuration already fit `tam-pane 0.8.42`.
- **Direct low-level protocol binding (XCB over Xlib analogue).** `adopt` — philosophically aligned with `tam-pane 0.8.42` using `libtam` + Mesa + direct `libinput` instead of heavy wrapper frameworks.
- **Binary-socket IPC protocol.** `reject` — `tam-pane 0.8.42` deliberately uses line-based IPC (`tam-pane msg`) for debuggability, shell composability, and stability without binary struct coupling.
- **Built-in status bar.** `reject` — `tam-pane 0.8.42` keeps the panel separate in `tam-dock`.

## Things to avoid

- **`libconfig` external dependency.** Adds another parser library when `tam-pane` already embeds sandboxed Lua 5.5.
- **GPL-3.0 code copying.** Study design ideas only unless license compatibility is explicitly approved.
- **Binary IPC framing.** Harder to inspect from shell scripts and more fragile across versions than `tam-pane msg`.

## Where to look

- `https://github.com/cococry/ragnar` — README, IPC overview, and runtime reload design.
