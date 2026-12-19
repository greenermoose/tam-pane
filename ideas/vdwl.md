# vdwl

*Notes from web search (2026-12-19): `https://codeberg.org/ionnix/vdwl` was not indexed or reachable via web search. Entry below records only the batch metadata and general context; check the repository directly before acting on anything here.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling (listed as a minimalist `dwl`-derived compositor).
- **Language, config & size:** Unknown (not verified; repository could not be retrieved via web search).
- **License & status:** Unknown (check repository `LICENSE` and commit history directly; `dwl` itself is GPL-3.0).
- **Foundation / base:** `wlroots`, `dwl` fork (from batch notes; exact `wlroots` version and extra dependencies unverified).
- **Repository:** `https://codeberg.org/ionnix/vdwl` *(unreachable / unindexed on 2026-12-19)*
- **Scope:** Listed as a minimalist `dwl`-derived compositor. No README, docs, or source tree could be inspected.

## Ideas worth taking

- **No project-specific ideas verified yet.** `consider` *(pending direct inspection)*.
  - Because `https://codeberg.org/ionnix/vdwl` returned no search hits, no claims about its specific patches, IPC, or layout changes can be made honestly. See `dwl.md` for verified ideas from the upstream `dwl` lineage that `tam-pane 0.8.42` already evaluated (bitmask tags, small C core).

## Things to avoid

- **`wlroots` dependency lineage.** Assumed from batch metadata (`wlroots`, `dwl` fork); `tam-pane 0.8.42` runs its own Wayland server directly on `libtam`, Mesa (EGL/GLES2/GBM), and `libinput` with no `wlroots`, `pixman`, `xkbcommon`, or XWayland.
- **Unverified assumptions.** Do not treat `vdwl` as an active upstream reference or copy design claims until the repository URL is confirmed live and read directly.

## Where to look

- `https://codeberg.org/ionnix/vdwl` (repository URL from batch list; verify availability directly)
- `https://codeberg.org/dwl/dwl` (upstream `dwl` repository for the lineage baseline)
