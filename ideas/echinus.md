# echinus

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling and floating with optional configurable titlebars.
- **Language / config / size:** C; runtime text configuration in Xresources format (`~/.echinus/echinusrc`), no recompile needed.
- **License & status:** MIT / X Consortium License; archived/defunct (CSV notes).
- **Foundation / base:** Started as a `dwm` fork, evolved into a reparenting EWMH-compliant window manager using Xlib and Xft.
- **Repository:** <https://github.com/polachok/echinus>
- **Scope:** Window manager only; pairs with the companion EWMH taskbar/panel `ourico`.

## Ideas worth taking

- **Runtime text configuration without recompiling.** `adopt` (already in `tam-pane 0.8.42` via sandboxed Lua 5.5). Moving away from `dwm`'s compile-time `config.h` makes iteration immediate and keeps user edits outside the build tree.
- **Separate companion bar/panel process.** `adopt` (already in `tam-pane 0.8.42` via `tam-dock`). echinus kept panel chrome in `ourico`, communicating through standard hints rather than bloating the WM binary.
- **Optional per-window titlebars on floating windows.** `consider`. Clean server-side titlebars only where needed (or omitted when tiled) are easier to scan than permanent frames, though `tam-pane` keeps decoration minimal and direct via Mesa.

## Things to avoid

- **Xresources parsing syntax.** `tam-pane` uses sandboxed Lua 5.5 rather than ad-hoc X11 resource databases.
- **Reparenting window-frame architecture and EWMH coupling.** X11-specific mechanics that do not map to `tam-pane`'s Wayland/direct-scene model.
- **Xft / Xlib rendering dependencies.** `tam-pane` stays strictly on `libtam` + Mesa + direct `libinput`.

## Where to look

- <https://github.com/polachok/echinus>
- ArchWiki entry for echinus (documents `~/.echinus/echinusrc` and `ourico` pairing)
