# waymonad

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling inspired by `xmonad`'s ideals and workflow (explicitly *not* a drop-in replacement or upgrade path for `xmonad`).
- **Language, config & size:** Haskell, built with Cabal (`cabal new-build`). Exact line count not verified via search.
- **License & status:** LGPL-2.1; effectively abandoned / unmaintained (not officially archived on GitHub, but main development stalled around July 2019).
- **Foundation / base:** `wlroots` (required local installation alongside Cabal build).
- **Repository:** `https://github.com/waymonad/waymonad`
- **Scope:** Experimental work-in-progress Wayland compositor bringing `xmonad`-style dynamic tiling and Haskell ergonomics to Wayland, with no built-in bar and manual configuration.

## Ideas worth taking

- **Honest scoping: inspired by `xmonad`, not a drop-in clone.** `adopt` *(same philosophy as `tam-pane` and the Way Cooler postmortem)*.
  - Borrow the clean tiling concepts without committing to backward compatibility with an X11-era codebase or config ecosystem.
- **Omit built-in status bars.** `adopt` *(already in Tamlinux via separate `tam-dock`; Quickshell retired under D287)*.
  - Keeping UI panels outside the compositor lets both sides stay smaller and easier to replace.

## Things to avoid

- **Haskell + Cabal toolchain for compositor runtime and config.** Heavy build/config toolchain and FFI friction against C display libraries make maintenance fragile—one contributing factor to early stall. `tam-pane 0.8.42` stays in C17 with plain Make and embedded Lua 5.5.
- **Unmaintained `wlroots` binding layer.** Early `wlroots` bindings break quickly as `wlroots` evolves; `tam-pane` owns its Wayland server directly on `libtam` + Mesa + `libinput`.

## Where to look

- `https://github.com/waymonad/waymonad` (repository README and commit history)
- `xmonad.md` (the active X11 ancestor with pure `StackSet` and composable layouts)
