# swindle

*Notes from limited public web search (2026-12-19). The upstream Mercurial repository (`scm.hgdump.net/aw/swindle` / `hg.hgdump.net/swindle`) was not directly readable via search; several details from the catalog (license, exact commit activity, exact C/Lua implementation details) remain unconfirmed and are marked honestly.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling (`dwindle` layout, double borders, tag-based workspace management, floating/fullscreen handling).
- **Language / config / size:** C (unverified in direct source) / Lua config reported in catalog; exact LOC/size not confirmed.
- **License & status:** License not confirmed from search results. Marked active in catalog; created by `tsukasa`, with lineage related to `dwl` and parent/inspiration for forks like `PeachWM` and `vindle`.
- **Foundation / base:** wlroots (dwl-lineage).
- **Repository:** https://scm.hgdump.net/aw/swindle (search results also reference `https://hg.hgdump.net/swindle` — confirm canonical URL directly)
- **Scope:** A minimal "poor man's Hyprland" dynamic tiling Wayland compositor focused on dwindle tiling and zero built-in shell bloat (relying on external bars such as `yambar` or `waybar`).

## Ideas worth taking

- **Zero built-in bar or desktop widgets.** `adopt` (already in `tam-pane 0.8.42` + separate `tam-dock`)
  - Keeps the compositor focused on window placement, input, and rendering while delegating bar/menu/panels to a separate process.
- **Double borders as a clean focus indicator.** `consider`
  - Thin two-tone borders communicate focus state crisply without text titlebars, rounded shaders, or heavy blur—and cost virtually nothing to draw on idle frames.
- **Minimal C + Lua pairing.** `adopt` (already in `tam-pane 0.8.42` with sandboxed Lua 5.5)
  - Same core pairing seen across the `swindle` -> `PeachWM` lineage, though `tam-pane` enforces strict Lua execution budgets.

## Things to avoid

- **Single-layout lock-in (dwindle only).** `tam-pane` deliberately offers 4 compact layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag, because different tasks suit different geometry.
- **wlroots / dwl fork base.** `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput` with no wlroots or XWayland.
- **Compile-time or unsandboxed configuration.** Keep user configuration in live-reloaded, budgeted Lua 5.5 rather than rebuilding or running unbounded scripts.

## Where to look

- https://scm.hgdump.net/aw/swindle (Mercurial repo; verify URL, README, and license directly)
- Search also references `https://hg.hgdump.net/swindle`
- Downstream relative: `peachwm.md` in this directory and `dwl.md` for ancestor context
