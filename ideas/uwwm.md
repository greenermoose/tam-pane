# UWWM

*Notes from limited public web search (2026-12-19). The self-hosted repository (`git.succukitty.com/succucat/UWWM`) was not directly readable via search; exact README, Lua API, license, and commit status remain unconfirmed and are marked honestly.*

## What it is

- **Protocol & tiling style:** Wayland; hybrid infinite-spatial grid / canvas with tiling zones and 2.5D/3D spatial layout concepts (inspired by DriftWM, VXWM, Hevel, and Hall).
- **Language / config / size:** C with Lua shell/scripting (per catalog; search references custom scripting elements). Exact LOC/size not confirmed.
- **License & status:** License and current maintenance status not confirmed from search results.
- **Foundation / base:** wlroots, dwl-based.
- **Repository:** https://git.succukitty.com/succucat/UWWM
- **Scope:** An experimental infinite-spatial grid Wayland window manager combining `dwl`-lineage C compositor code, wlroots, Lua scripting, and tiling zones within an expansive spatial layout.

## Ideas worth taking

- **Pairing small C compositor core with Lua scripting.** `adopt` (already in `tam-pane 0.8.42` via sandboxed Lua 5.5)
  - Reinforces the value of keeping low-level compositor mechanics in C and user policy in Lua—with `tam-pane`'s strict instruction budget, wall-clock deadline, and memory cap.
- **Named tiling zones inside a larger workspace model.** `consider`
  - Grouping windows into explicit rectangular zones can be useful on large screens, though in `tam-pane` it would need to stay a pure geometry calculation inside an existing layout or future Lua layout rather than introducing a 3D camera.

## Things to avoid

- **2.5D / 3D spatial layout inside a general-purpose compositor.** Adds perspective math, input hit-testing distortion, GPU wakeups, and readability penalties (scaled/skewed text), conflicting with `tam-pane`'s crisp 2D geometry, small modules, and energy-first design.
- **Infinite panning canvas complexity.** Harder to navigate one-handed via keyboard chords than 9 fixed tags with `Set`/`Mirror`/`Omarchy` multi-display modes and a floating scratchpad.
- **wlroots / `dwl` fork base.** `tam-pane` builds its own Wayland server on `libtam` + Mesa + direct `libinput` with no wlroots or XWayland.
- **Mixing a Lua "shell" into the compositor.** Keep shell UI (bar, menu, panels) separated in `tam-dock`.

## Where to look

- https://git.succukitty.com/succucat/UWWM (verify accessibility, README, license, and Lua architecture directly before acting on any notes)
- See also `dwl.md` in this directory for ancestor design notes.
