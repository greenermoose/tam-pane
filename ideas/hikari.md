# hikari

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, hybrid stacking + tiling (OpenBSD `cwm`/CalmWM-inspired; views, sheets, groups, and explicit layout containers such as `stack`, `queue`, and `grid`).
- **Language, config & size:** C; declarative text config (`hikari.conf`). Exact line count not confirmed via web search.
- **License & status:** BSD 2-Clause ("Simplified") License; active continuation maintained by Thomas Adam on Codeberg after the original ended around 2022.
- **Foundation/base:** `wlroots`.
- **Repository:** `https://codeberg.org/thomasadam/hikari`
- **Scope:** Minimalist keyboard-driven compositor originally focused on FreeBSD (also supports Linux) introducing distinct concepts: **views** (windows with states like tiled, floating, hidden, invisible, maximized, borrowed), **sheets** (1–9 exclusive desktops plus persistent background sheet `0`), **groups** (arbitrary named sets spanning sheets), and **marks** (quick-jump bookmarks that can run commands when unassigned).

## Ideas worth taking

- **Sheet `0` (persistent background layer underneath active sheets).** `consider` *(compare against `tam-pane`'s 9 tags and floating scratchpad)*.
  - A dedicated always-visible background sheet underneath normal workspaces offers a clean mental model for reference windows or pinned utilities without duplicating tag membership.
- **Borrowed views (`x @ y`).** `consider` *(interesting contrast to `tam-pane`'s Set/Mirror/Omarchy multi-display tag modes)*.
  - Temporarily displaying a view on the active sheet while remembering its home sheet (`x @ y` in status indicators) avoids losing track of where a window belongs when pulling it into context.
- **Groups spanning multiple sheets.** `consider` *(not in `tam-pane 0.8.42`)*.
  - Naming arbitrary clusters of related windows lets actions target an entire project/app group even when spread across different workspaces.
- **Marks that jump to a view or launch its command when unassigned.** `consider` *(fits nicely as a small Lua 5.5 helper pattern rather than core C code)*.
  - A single shortcut both focuses an existing marked window and spawns it if missing — very ergonomic for terminals, editors, and reference tools.
- **Parameterized `queue` / `grid` / `stack` container layouts.** `consider` *(interesting reference for future Lua layouts; `tam-pane` already ships `dwindle`, `master`, `scroller`, and `monocle`)*.

## Things to avoid

- **Overloading core C state with overlapping workspace concepts.** Sheets, groups, marks, and borrowed views are thoughtful, but implementing all four in core C adds complexity; in `tam-pane`, marks or cross-tag groups belong in Lua 5.5 scripts unless proven worth core support.
- **`wlroots` coupling.** `tam-pane` runs its own Wayland server on `libtam` + Mesa + direct `libinput`.

## Where to look

- `https://codeberg.org/thomasadam/hikari` (README, continuation notes, docs)
- Hikari manpages (`hikari`, `hikari.conf`) for `sheet`, `group`, `borrowed`, `mark`, and `layout` (`stack`, `queue`, `grid`)
