# river-classic

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling with bitmask tags (preserves River 0.2.x / 0.3.x monolithic behavior with external layout generators such as `rivertile`).
- **Language / config / size:** Zig; executable shell script (`~/.config/river/init`) invoking `riverctl`. Exact LOC/size not confirmed from search results.
- **License & status:** GPL-3.0-or-later. Active maintenance on Codeberg for users preferring pre-split River 0.3.x behavior over modern River's `river-window-management-v1` non-monolithic split.
- **Foundation / base:** wlroots via Zig bindings (`zig-wlroots`, `zig-wayland`).
- **Repository:** https://codeberg.org/river/river-classic
- **Scope:** A preserved, all-in-one tag-based dynamic tiling Wayland compositor configured dynamically at runtime through `riverctl`.

## Ideas worth taking

- **Complete CLI control (`riverctl` model).** `adopt` (already in `tam-pane 0.8.42` via `tam-pane msg`)
  - Driving configuration and runtime actions through the same IPC commands ensures the IPC surface is complete and scriptable.
- **Bitmask tags (focused, occupied, urgent) for status protocol mapping.** `adopt` (already in `tam-pane 0.8.42` with 9 tags)
  - Cleanly separates tag membership from monitor display modes (`Set` / `Mirror` / `Omarchy`) and keeps `tam-dock` updates compact.
- **Single-binary predictability over premature compositor/WM split.** `adopt` (design lesson)
  - `river-classic` exists because splitting WM logic into a separate protocol process adds friction and ecosystem fragmentation. `tam-pane` keeps layout pure and in-process (C17 + sandboxed Lua 5.5) instead of spawning external layout daemons.
- **Modal keybindings / pointer mappings.** `consider`
  - `tam-pane 0.8.42` already provides a one-handed chord composer/overlay; compare ergonomics against River's explicit mapping modes only if gaps appear.

## Things to avoid

- **Spawning a shell script that fires dozens of serial IPC processes on startup/reload.** An `init` shell script invoking `riverctl` repeatedly is slower and less atomic than loading a single validated Lua 5.5 config chunk with live reload.
- **External layout-generator processes as the default path.** Adds IPC round-trips, failure modes, and extra protocol maintenance compared to pure C17 layout functions plus sandboxed Lua.
- **Zig + wlroots bindings stack.** `tam-pane` is C17 with plain Make and its own `libtam`-based Wayland server.
- **Custom protocols for every extension.** Prefer standard protocols that `tam-dock` and ordinary Wayland clients already speak.

## Where to look

- https://codeberg.org/river/river-classic
- See also `river.md` in this directory for notes on modern/upstream River.
