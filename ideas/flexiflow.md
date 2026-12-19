# FlexiFlow

*Notes from CSV metadata and web search (2026-12-19). The `CreativeCodeCat/FlexiFlow` repository was not indexed by web search (which instead surfaced an unrelated `harvard-edge/FlexiFlow` ML research repo and the `CreativeCodeCat` profile); treat details below as unverified starter notes from CSV metadata.*

## What it is

- **Protocol & tiling style:** Both (X11 + Wayland), dynamic tags with 13 layouts (per CSV metadata).
- **Language / config / size:** Rust / shared Lua config (per CSV metadata); codebase size unknown.
- **License & status:** Unknown (repository unreachable/unindexed in search).
- **Foundation / base:** Own X11 WM; Wayland side runs as a `river` window-manager client rather than its own compositor (per CSV metadata).
- **Repository:** https://github.com/CreativeCodeCat/FlexiFlow
- **Scope:** Borderline entry — on Wayland it delegates compositing, input, and rendering to `river`, focusing only on layout policy and shared Lua configuration across X11 and Wayland.

## Ideas worth taking

- **Shared Lua configuration decoupling layout policy from backend mechanics.** `adopt` (already in `tam-pane 0.8.42`).
  - Keeping layout math and user config separate from backend I/O matches `tam-pane`'s pure layout logic and embedded Lua 5.5 config with live reload.
- **Large catalog of dynamic tag layouts (13 layouts).** `reject`.
  - `tam-pane 0.8.42` intentionally keeps 4 well-tuned layouts (`dwindle`, `master`, `scroller`, `monocle`) remembered per tag. Maintaining 13 built-in layouts bloats layout code without matching our workflow; specialized arrangements can be expressed carefully or skipped.

## Things to avoid

- **Running as a separate WM client on top of another compositor.** Coupling Wayland behavior to `river` adds an external compositor dependency and IPC hop; `tam-pane` owns its own Wayland server on `libtam`.
- **Dual X11 + Wayland WM scope.** XWayland and X11 window management are retired in `tam-pane`.
- **Unverifiable repository state.** Because `CreativeCodeCat/FlexiFlow` did not surface in public search results, verify that the repo still exists and inspect its license before drawing any code or deeper design lessons.

## Where to look

- https://github.com/CreativeCodeCat/FlexiFlow (verify availability, README, and license directly)
