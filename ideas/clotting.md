# clotting

*Starter notes from batch/CSV metadata (2026-12-19); the self-hosted repository (`https://git.thromb.us/eve/clotting`) was not indexed or reachable via web search. Verify license, size, status, and implementation directly before acting on any idea.*

## What it is

- **Protocol & tiling style:** Wayland, hybrid (binary-tree tiling, floating, infinite canvas, dwm-style tags — per CSV metadata; unverified against source).
- **Language, config & size:** C, JSON config (per CSV metadata). Size not confirmed.
- **License & status:** Unknown (not indexed via web search).
- **Foundation/base:** `wlroots` (per CSV metadata).
- **Repository:** `https://git.thromb.us/eve/clotting`
- **Scope:** Small hybrid compositor combining binary-tree tiling, floating windows, an infinite canvas mode, and dwm-style tags.

## Ideas worth taking

- **Infinite canvas mode alongside tiling.** `consider` *(unverified; check source before evaluating)*.
  - A free-panning 2D canvas differs from `tam-pane`'s 1D `scroller` strip and could be interesting for spatial note/reference workflows, though it adds camera/damage complexity and must preserve idle-frame silence.
- **Combining binary-tree tiling with dwm-style tags.** `adopt` *(already in `tam-pane`, `dwindle` layout and 9 tags since 0.0.1)*.

## Things to avoid

- **JSON configuration.** `tam-pane` uses embedded Lua 5.5 for config and line-based Unix-socket IPC (`tam-pane msg`), specifically avoiding adding a JSON parser library for small jobs.
- **Assuming unverified details.** Because `git.thromb.us` is not indexed, do not rely on unconfirmed claims about its infinite-canvas rendering, damage tracking, or license without inspecting the repo directly.
- **`wlroots` dependency.** `tam-pane` runs its own Wayland server on `libtam` + Mesa + direct `libinput`.

## Where to look

- `https://git.thromb.us/eve/clotting` (not indexed by web search; inspect directly if Fred wants a closer look)
