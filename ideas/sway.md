# sway

*Notes from source: https://github.com/swaywm/sway, read at commit `ad35f34` (2026-12-19). (Updated from starter notes.)*

## What it is

- **Protocol & tiling style:** Wayland, i3-compatible manual tree tiling with containers, horizontal/vertical splits, tabbed and stacked containers.
- **Language, config & size:** C with i3-compatible text config; ~53,578 lines of C/H across `sway/`, `include/`, `common/`, `swaymsg/`, `swaybar/`, and `swaynag/`.
- **License & status:** MIT (`LICENSE`, Drew DeVault 2016–2017); active.
- **Foundation / base:** wlroots 0.21 (`meson.build:49`), Meson build, `json-c`, `pcre2`, `xkbcommon`, `cairo`, `pango`, `pangocairo`, `pixman`, `libevdev`, `libinput`, `libdrm`, `libudev`, optional `xcb`/`xcb-icccm` (XWayland) and `gdk-pixbuf2`.
- **Repository:** https://github.com/swaywm/sway
- **Scope:** A conservative, stable drop-in i3 replacement co-developed with wlroots, keeping protocol and configuration semantics deliberately narrow.

## Ideas worth taking

- **A precise IPC with subscriptions.** `adopt` *(idea in `tam-pane`, P3, 0.2.3)*.
  - The i3 IPC (`swaymsg`, `get_tree`, event subscriptions) is the model bars and scripts expect. `sway/ipc-server.c` (978 lines) and `sway/ipc-json.c` (1,506 lines) show the full event/reply surface; `tam-pane` keeps the idea and uses a simpler line-based Unix-socket format without `json-c`.
  - Source: `sway/ipc-server.c`, `sway/ipc-json.c`.
- **Output and input configuration by name and identifier.** `adopt` *(P2)*.
  - Addressing outputs by connector name (`output DP-2 mode ...`) and inputs by type/identifier (`input type:keyboard ...`) maps cleanly across hotplugs and multi-host setups.
  - Source: `sway/commands/`, `sway/tree/output.c` (450 lines).
- **Criteria-based window rules.** `adopt` *(P2, 0.1.3)*.
  - Matches on `app_id`, `title`, `shell`, `con_mark`, `floating`, `tiling`, `urgent`, `workspace`, `pid`, `sandbox_*`, and `tag`, plus the special `__focused__` token (`PATTERN_FOCUSED`). Maps cleanly onto Lua matching without pulling in `pcre2`.
  - Source: `sway/criteria.c:19-82` (907 lines).
- **Conservative scope.** `consider` *(aligns with `tam-pane` philosophy)*.
  - Sway refuses features outside its remit, keeping the codebase stable and reviewable at ~53k lines.
- **Server-side decorations and titles for tabbed containers.** `consider` *(not in `tam-pane 0.8.42`)*.
  - Builds title bars and borders from non-overlapping scene rects (`title_bar.border` 4 rects, `title_bar.background` 5 rects around text buffers) so partial opacity never double-blends corners or overlaps text.
  - Source: `sway/tree/container.c:66-92`.
- **Rounding-safe fraction normalization in layout arrangement.** `consider` *(verify parity in `tam-pane`'s pure layout modules)*.
  - Normalizes child fractions to sum to `1.0`, clamps total gap so children never collapse below `MIN_SANE_W`, and assigns the last child `parent->x + parent->width - child->pending.x` so integer rounding never leaves a 1 px gap.
  - Source: `sway/tree/arrange.c:15-98`.
- **Atomic configure transactions with timeout fallback.** `consider` *(worth checking for resize smoothness)*.
  - Snapshots pending node state into a transaction referencing each node (`ntxnrefs`) and waits for client configure serials (or a timer expiry) before committing visible geometry, preventing half-resized frames.
  - Source: `sway/desktop/transaction.c:21-89` (1,000 lines).

## Things to avoid

- **Manual tiling as the only mode.**
  - Fred wants dynamic tiling; `tam-pane` provides `dwindle`, `master`, `scroller`, and `monocle` remembered per tag rather than manual split trees alone.
- **i3 config syntax and `pcre2` / `json-c` dependencies.**
  - Sway's text DSL is a tidy model, but `tam-pane` uses embedded Lua 5.5 (no `pcre2` for rules and no `json-c` for IPC).
- **Bundled bar/nag utilities and wlroots-coupled tree.**
  - Sway ships `swaybar` and `swaynag` and ties its tree directly to `wlr_scene_*`, `cairo`/`pango`, and `xkbcommon`. Tamlinux keeps bars/panels in `tam-dock` (D287) and keeps `tam-pane` pure on `libtam` + Mesa + direct `libinput`.
- **Large container and JSON serialization files.**
  - `sway/tree/container.c` (1,950 lines) and `sway/ipc-json.c` (1,506 lines) exceed `tam-pane`'s `<= ~800`-line module target.

## Where to look

- `sway/tree/arrange.c` (fraction normalization and gap/remainder math)
- `sway/tree/container.c` (non-overlapping title-bar/border scene layout)
- `sway/desktop/transaction.c` (atomic configure transaction lifecycle)
- `sway/ipc-server.c` and `sway/ipc-json.c` (IPC server and event schema)
- `sway/criteria.c` (criteria fields and `__focused__` matcher)
- `sway/config.c` (configuration loader)
- `sway/commands/` (output, input, and rule command grammar)
