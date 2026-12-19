# sara

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling with tag-based workspaces.
- **Language / config / size:** C; config format unverified.
- **License & status:** MIT License; status unknown.
- **Foundation / base:** Started as a fork of `catwm`, evolved into a `dwm` offspring, and borrows `bspwm`'s idea of delegating keyboard events to an external hotkey daemon.
- **Repository:** <https://github.com/gitluin/sara>
- **Scope:** Lightweight C tiling WM separating window management from hotkey handling.

## Ideas worth taking

- **External hotkey / command dispatch boundary (`bspwm` idea).** `consider` selectively: `tam-pane 0.8.42` has both a built-in chord composer (good for reliable compositor-level grabs, shortcuts, and latency) and line-based `tam-pane msg` IPC (so external tools/scripts can trigger every action too). Keeping both avoids losing emergency bindings if a daemon dies while still allowing external automation.
- **Tag-based workspaces.** `adopt` (already in `tam-pane 0.8.42` via 9 tags with Set/Mirror/Omarchy).

## Things to avoid

- **No built-in keybindings at all.** Purely relying on a separate hotkey daemon creates a single point of failure on login or crash; `tam-pane`'s built-in chord composer keeps core navigation self-contained.
- **X11-only lineage quirks.** Treat as architectural lineage reference alongside [catwm.md](catwm.md).

## Where to look

- <https://github.com/gitluin/sara>
