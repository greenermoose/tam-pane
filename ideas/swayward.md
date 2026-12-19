# swayward

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; manual tiling (i3/Sway nested container tree: splits inside splits, tabbed/stacked containers, marks, criteria, and scratchpad; explicitly no scrolling mode).
- **Language / config / size:** Rust (inherited from `niri`); Sway-compatible config and IPC (`SWAYSOCK`). Exact LOC/size not confirmed from search results.
- **License & status:** GPL-3.0. Exact recent commit cadence not confirmed from search results.
- **Foundation / base:** Smithay (fork of `niri` retaining rendering engine, backends, protocols, and portal integration while replacing the scrolling layout with a nested container tree).
- **Repository:** https://github.com/swayward-wm/swayward
- **Scope:** An i3/Sway-compatible tiling Wayland compositor speaking `SWAYSOCK` IPC so existing tools (`swaymsg`, `i3ipc-python`, autotiling scripts, Waybar sway modules) work unmodified.

## Ideas worth taking

- **Reusing proven backend/protocol layers while swapping only layout logic.** `adopt` (matches `tam-pane 0.8.42`'s pure layout modules)
  - swayward demonstrates that a clean seam between compositor core (display/input/protocols) and layout policy lets you replace the entire tiling model cleanly. `tam-pane` enforces this with pure C17 layout modules.
- **Explicit non-goal discipline ("no scroll" rule).** `adopt` (design lesson)
  - Being clear about which layouts belong avoids bloated half-baked modes. `tam-pane` intentionally freezes its compact core set (`dwindle`, `master`, `scroller`, `monocle`) and avoids nested manual container trees.
- **Window marks / criteria targeting.** `consider`
  - Lightweight string labels/rules on windows make Lua scripts and `tam-pane msg` commands expressive without copying Sway's full criteria parser.

## Things to avoid

- **Forking a large compositor (`niri`) just to replace its layout.** Carrying a huge Rust/Smithay fork inherits unrelated complexity and upstream merge burden.
- **Full `SWAYSOCK` / i3 IPC protocol compatibility.** Mimicking Sway/i3's binary/JSON IPC grammar pulls in historical quirks; `tam-pane` uses a clean, tiny line-based Unix-socket IPC (`tam-pane msg`) paired with native `tam-dock`.
- **Nested container trees with tabbed and stacked containers.** Much higher state and edge-case complexity than `tam-pane`'s 4 pure layouts + floating scratchpad.
- **Rust / Smithay stack.** Outside `tam-pane`'s C17 + plain Make + `libtam` architecture.

## Where to look

- https://github.com/swayward-wm/swayward (README and `SWAYSOCK` compatibility notes)
- See also `niri.md` and `sway.md` in this directory.
