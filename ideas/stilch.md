# stilch

*Notes from repository/docs checked via web search (2026-12-19). Public search results for `wegel/stilch` are sparse and partially conflated with `wegel/swl` (same author); unconfirmed details are noted honestly.*

## What it is

- **Protocol & tiling style:** Wayland; manual tiling (reported as i3/Sway-compatible in the catalog; related repo `wegel/swl` documents master/slave and tabbed modes—do not assume `stilch` uses identical layouts without inspecting the repo directly).
- **Language / config / size:** Rust (per search results for `wegel/stilch` and `wegel/swl`; config format and exact LOC/size not confirmed from search results).
- **License & status:** License not confirmed from search results. Alpha status per catalog.
- **Foundation / base:** Smithay.
- **Repository:** https://github.com/wegel/stilch (author's related repo seen in search: `wegel/swl`)
- **Scope:** A Rust/Smithay tiling Wayland compositor whose headline feature is configurable virtual outputs—splitting physical monitors (such as ultrawide or 4K displays) into independent virtual screens with their own workspaces.

## Ideas worth taking

- **Virtual outputs (subdividing or spanning physical monitors).** `consider`
  - Splitting a large 4K/ultrawide monitor into independent logical outputs lets each region carry its own active tag/layout cleanly. In `tam-pane 0.8.42`, multi-display logic already supports 9 tags with `Set`/`Mirror`/`Omarchy` modes; virtual output geometry would be a pure layout/output abstraction worth evaluating only if Fred uses ultrawide/4K subdivision workflows.
- **Physical-pixel coordinate definition for output regions.** `consider`
  - Defining split regions in explicit coordinates (as seen in `wegel/swl`'s `SWL_VIRTUAL_OUTPUTS` example: `output:x,y,WxH`) is unambiguous and easy to validate in Lua config—though note that exact env-var naming is confirmed for `swl`, not verified for `stilch` itself.

## Things to avoid

- **Assuming virtual-output splits belong in environment variables.** Static env vars cannot live-reload; if `tam-pane` ever supports virtual outputs, define them in Lua 5.5 config (and/or IPC) so changes reload cleanly.
- **Rust / Smithay stack.** Conflicts with `tam-pane`'s C17 + plain Make + `libtam` stack.
- **Full i3/Sway tree compatibility overhead.** `tam-pane` intentionally uses 4 simple layouts (`dwindle`, `master`, `scroller`, `monocle`) instead of arbitrary nested container trees.

## Where to look

- https://github.com/wegel/stilch (check README, `Cargo.toml`, and `LICENSE` directly before acting on any notes)
- Author's related project surfaced in search: `wegel/swl` (`SWL_VIRTUAL_OUTPUTS` documentation)
