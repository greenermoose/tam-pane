# duckwm

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11, graph-based tiling (organizes windows using a graph structure rather than traditional BSP trees or master-stack lists).
- **Language / config / size:** Zig (verified from Arch AUR `duckwm-git` build dependencies); configured in Lua (with optional `lua-language-server` autocompletion); exact line count and internal architecture not checked via web search.
- **License & status:** GPL-3.0-or-later (per Arch AUR metadata); active.
- **Foundation / base:** X11 via Xlib (`libx11`, `libxft`, `libxrandr`, `libxcursor`, `fontconfig` per Arch AUR dependencies).
- **Repository:** https://github.com/DuckTapeMan35/duckwm
- **Scope:** Experimental X11 tiling window manager exploring graph-based window layout structures with Lua configuration.

## Ideas worth taking

- **Graph-based tiling model as a spatial concept.** `consider`.
  - Representing window adjacency directly as a graph (rather than strict binary splits) can make directional focus, edge-resizing, and asymmetric splits more intuitive — though it also complicates invariants and cleanup. Only worth a closer look against the source if `tam-pane` ever outgrows `dwindle`/`master`/`scroller`/`monocle`.
- **Lua configuration with type definitions (`lua-language-server` support).** `consider`.
  - Shipping LuaLS type stubs/annotations for the compositor's Lua API gives editors autocompletion and catches config typos early without adding any runtime overhead to the compositor.

## Things to avoid

- **Arbitrary graph invariants in core layout code.** General graphs risk cycles, orphaned nodes, overlap bugs, and harder proof of termination compared with `tam-pane`'s pure, small (`<= ~800` lines) layout modules.
- **Zig toolchain + Xlib/Xft coupling.** `tam-pane` stays on C17, plain Make, `libtam` + Mesa + direct `libinput` (no X11/XWayland).
- **Unverified runtime details.** Repository internals were not directly readable via search; re-check source before acting on any design idea.

## Where to look

- Repository: https://github.com/DuckTapeMan35/duckwm
- Packaging reference cited in search results: Arch AUR `duckwm-git`
