# SwayFX

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; manual tiling (nested container tree, Sway/i3-compatible).
- **Language / config / size:** C; Sway text config format. Exact LOC/size not confirmed from search results.
- **License & status:** MIT License. Active fork tracking upstream Sway releases (affiliated with the `wlrfx` organization).
- **Foundation / base:** wlroots + SceneFX (`wlrfx/scenefx`), which replaces wlroots' standard scene renderer with `fx_renderer` for GLES2 visual effects.
- **Repository:** https://github.com/WillPower3309/swayfx
- **Scope:** "Sway, but with eye candy": preserves Sway/i3 workflow, config syntax, and IPC while adding rounded corners, drop shadows, background blur, unfocused dimming, per-app saturation, and scratchpad minimization hints.

## Ideas worth taking

- **Narrow effects boundary between scene state and GLES2 shaders.** `adopt` (matches `tam-pane 0.8.42`'s effects behind narrow interface)
  - SwayFX isolates visual effects in a dedicated renderer layer (`fx_renderer` / SceneFX) rather than scattering shader logic through window management. `tam-pane` keeps the same separation—without adopting wlroots or SceneFX as external dependencies.
- **Per-app dimming / saturation rules.** `consider`
  - Subtle unfocused dimming or optional per-app shader uniforms are low-cost GLES2 tweaks if kept behind the narrow effects interface, off by default when energy-saving, and triggering zero redraws when idle.
- **Scratchpad minimization signaling for external panels.** `consider`
  - Exposing scratchpad state cleanly to `tam-dock` lets panels show/toggle hidden scratchpad windows without coupling UI into `tam-pane`.

## Things to avoid

- **Forking a large upstream compositor just to add effects.** Tracking upstream Sway plus a separate SceneFX fork creates permanent rebase and ABI-coupling overhead. `tam-pane` owns a small modular C17 codebase directly on `libtam` + Mesa/GLES2.
- **wlroots + SceneFX external dependency chain.** `tam-pane` uses no wlroots, pixman, xkbcommon, or XWayland.
- **Default-on background blur behind transparent surfaces.** Multi-pass blur raises per-frame GPU cost and memory bandwidth; keep it optional, narrow, and idle-safe.
- **Manual nested container tree.** `tam-pane` intentionally uses 4 straightforward layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag.

## Where to look

- https://github.com/WillPower3309/swayfx
- Related renderer project: `wlrfx/scenefx`
- See also `sway.md` in this directory for upstream Sway notes.
