# WMFS / WMFS2

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling in v1, modular manual tiling in WMFS2.
- **Language / config / size:** C; plain-text `wmfsrc` (`~/.config/wmfs/wmfsrc`).
- **License & status:** BSD 3-Clause License; archived/defunct (last updates ~2013).
- **Foundation / base:** Standalone Xlib window manager ("Window Manager From Scratch").
- **Repository:** <https://github.com/xorg62/wmfs>
- **Scope:** Full WM with built-in status bars (`[bars]`), system tray, themes, and key/mouse bindings in one file.

## Ideas worth taking

- **Structured, readable section-based config.** `consider` as UX inspiration only (`tam-pane` uses Lua 5.5). Clear sections for bindings, rules, and layout settings keep configs easy to audit.
- **Modular split between core and layout policy (WMFS2 rewrite).** `adopt` (already reflected in `tam-pane 0.8.42`'s small C17 modules). Keeping layout math isolated from protocol/input plumbing prevents v1-style rigidity.

## Things to avoid

- **Built-in status bars and system tray.** Directly contradicts `tam-pane`'s separation of `tam-pane` (compositor) and `tam-dock` (bar/panel/tray).
- **Rewriting from dynamic to manual tiling mid-life.** Breaking a project's mental model across v1→v2 strands configs and scripts; `tam-pane` commits to its 4 layouts (`dwindle`/`master`/`scroller`/`monocle`).
- **Xlib rendering stack.** Not applicable to `tam-pane`'s `libtam` + Mesa + direct `libinput` stack.

## Where to look

- <https://github.com/xorg62/wmfs>
