# miquland

*Starter notes from batch/CSV metadata (2026-12-19); the repository (`https://github.com/miqu-project/miqu.git`) was not indexed or reachable via web search. Verify license, language, size, status, and implementation directly before acting on any idea.*

## What it is

- **Protocol & tiling style:** Wayland, dynamic tiling (Hyprland/Sway-inspired — per CSV metadata; unverified against source).
- **Language, config & size:** Unknown language; text config with hot-reload (per CSV metadata). Size not confirmed.
- **License & status:** Unknown (not indexed via web search).
- **Foundation/base:** `wlroots` + `SceneFX` (per CSV metadata).
- **Repository:** `https://github.com/miqu-project/miqu.git` (monorepo for the `miqu` desktop project, per CSV metadata).
- **Scope:** Compositor component inside the `miqu` desktop monorepo.

## Ideas worth taking

- **Hot-reloadable configuration.** `adopt` *(already in `tam-pane`, live Lua 5.5 reload since 0.1.4)*.
- **None uniquely verified yet.** Inspect the repository directly before evaluating any architecture or layout claims.

## Things to avoid

- **Desktop monorepo coupling.** `tam-pane` stays cleanly separated from `tam-dock` (bar/menu/panels) and other Tamlinux components so each repository remains small, testable, and independently deployable.
- **`wlroots` + `SceneFX` dependency.** `tam-pane` runs its own Wayland server on `libtam` + Mesa + direct `libinput`, with effects isolated behind a narrow interface.
- **Assuming unverified details.** Because `miqu-project/miqu` returned no search hits, treat all CSV metadata as unverified until checked directly.

## Where to look

- `https://github.com/miqu-project/miqu.git` (not indexed by web search; inspect directly if Fred wants a closer look)
