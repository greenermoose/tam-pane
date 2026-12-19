# G0wm

*Starter notes checked partially via web search (2026-12-19): search confirmed `frapank` describes `G0wm` as a personal `dwl`-based Wayland WM linked from their dotfiles, but the standalone Codeberg repository (`https://codeberg.org/frapank/G0wm`) itself was not indexed with full README/feature details.*

## What it is

- **Protocol & tiling style:** Wayland, dynamic tiling (`dwl` fork — master-stack, floating, monocle, tags).
- **Language, config & size:** C; exact config mechanism (likely `dwl`-style `config.h` or patched runtime config) and line count not confirmed.
- **License & status:** Likely GPLv3 inherited from `dwl` (unverified on Codeberg directly); maintenance status unknown.
- **Foundation/base:** `dwl` / `wlroots`.
- **Repository:** `https://codeberg.org/frapank/G0wm`
- **Scope:** Personal "full-featured" `dwl` fork (per batch CSV metadata).

## Ideas worth taking

- **Minimal `dwl`-style dynamic tiling and tags.** `adopt` *(already in `tam-pane 0.8.42`: `master`, `monocle`, `dwindle`, `scroller` layouts remembered per tag across 9 tags)*.
- **None uniquely verified yet.** Inspect the Codeberg repo directly before citing specific patches or extensions from `G0wm`.

## Things to avoid

- **Compile-time `config.h` patching culture.** `tam-pane` configures and reloads live via sandboxed Lua 5.5 without recompiling C code or maintaining fragile patch stacks.
- **Global state from `dwl` and `wlroots` coupling.** `tam-pane` enforces zero global state across small C17 modules on its own `libtam` Wayland server.
- **Assuming unverified fork features.** Confirm what patches `G0wm` actually carries before drawing design lessons from it.

## Where to look

- `https://codeberg.org/frapank/G0wm` (inspect directly; not indexed in full by web search)
- `tam-pane/ideas/dwl.md` for upstream `dwl` baseline notes
