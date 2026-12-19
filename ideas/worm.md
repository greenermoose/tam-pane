# worm

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** X11, dynamic master-stack with a floating mode.
- **Language, config & size:** Nim (rewritten from an earlier Rust version); shell rc script calling `wormc`; small codebase, exact size not verified.
- **License & status:** MIT; reported dormant/unknown maintenance status.
- **Foundation/base:** X11 (exact binding library not verified).
- **Repository:** `https://github.com/codic12/worm`
- **Scope:** Standalone tag-based X11 window manager with gaps/struts and external hotkey daemon (`sxhkd`).

## Ideas worth taking

- **Tag-based workspaces with gaps and struts.** `adopt` — already in `tam-pane 0.8.42` (9 tags with Set/Mirror/Omarchy views, separate `tam-dock` reserving space).
- **External IPC client for runtime scripting.** `adopt` — already in `tam-pane 0.8.42` as line-based IPC (`tam-pane msg`); `wormc` reinforces keeping the control surface scriptable from shell.
- **Delegating hotkeys to an external daemon.** `reject` — `tam-pane 0.8.42` owns its chord composer directly over `libinput` with sandboxed Lua 5.5 bindings, avoiding extra daemon latency and wakeups.

## Things to avoid

- **Requiring a shell rc plus separate hotkey daemon to be usable.** Adds startup fragility, extra processes, and idle overhead incompatible with energy-first design.
- **Nim toolchain dependency.** `tam-pane` stays pure C17 and plain Make.
- **X11 struts assumptions.** Wayland layer-shell / `tam-dock` integration handles panel reservation cleanly without X11 properties.

## Where to look

- `https://github.com/codic12/worm` — README and `wormc` IPC command model.
