# vindle

*Notes from repository/docs and maintainer announcements checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling using a recursive dwindle layout alongside floating and fullscreen modes, with 9 bitmask tags.
- **Language, config & size:** C (C11) with Makefile build, roughly 7,700 lines of code; configured via Lua with an inherited/frozen schema and `inotify`-based hot-reloading on save.
- **License & status:** License not directly verified in search results (other `tinyopsec` repositories use MIT; check root `LICENSE` file before reusing any code). Status/commit cadence not verified in search results.
- **Foundation / base:** `wlroots` (targeting 0.20); fork of `darealtanya/swindle` (`dwl` lineage).
- **Repository:** `https://github.com/tinyopsec/vindle`
- **Scope:** Minimalist, zero-bloat dwindle compositor with no built-in bar, widgets, wallpaper daemon, or animations (relies on external tools such as Waybar, `fuzzel`, and `swaybg`). Notable visual touch: double borders (inner and outer rings with gaps configured to read as a single frame).

## Ideas worth taking

- **Dwindle layout with 9 bitmask tags and external shell/bar.** `adopt` *(already in `tam-pane 0.8.42`)*.
  - `vindle` arrives at a very similar shape to `tam-pane`: C + Make, small footprint, 9 bitmask tags, dwindle layout, no built-in bar or wallpaper handler (`tam-dock` fills that role in Tamlinux; Quickshell is retired under D287).
- **Lua config with hot-reload on save.** `adopt` *(already in `tam-pane 0.8.42`)*.
  - Watching the config file via `inotify` and reapplying changes matches `tam-pane`'s live Lua 5.5 reload (with `tam-pane` adding instruction budget, wall-clock deadline, and memory cap).
- **Double border (inner + outer ring).** `consider` *(optional visual polish)*.
  - Rendering distinct inner and outer border rings gives crisp contrast against both dark and light windows. Keep behind `tam-pane`'s narrow effects/rendering interface if ever explored.
- **Zero-animation, minimal-frame design.** `adopt` *(aligns with `tam-pane 0.8.42`'s energy-first goal)*.
  - Omitting always-on animations keeps the compositor predictable and helps the idle desktop draw zero frames.

## Things to avoid

- **`wlroots` dependency.** `vindle` depends on `wlroots` 0.20; `tam-pane 0.8.42` runs its own Wayland server on `libtam` + Mesa + direct `libinput` with no `wlroots`, `pixman`, `xkbcommon`, or XWayland.
- **Dwindle-only tiling.** `tam-pane 0.8.42` intentionally ships 4 layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag, plus a floating scratchpad.
- **Unverified license assumptions.** Do not borrow code without confirming the exact `LICENSE` file in `tinyopsec/vindle` (and `dwl`/`swindle` upstream provenance).

## Where to look

- `https://github.com/tinyopsec/vindle` (repository README, `LICENSE`, and Makefile)
