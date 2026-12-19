# wmii

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; dynamic/manual column-based tiling with floating layer and tags.
- **Language / config / size:** C core (`libixp`), configured/scripted via 9P virtual filesystem (`wmiir`); size not measured.
- **License & status:** MIT / X Consortium style; dormant/defunct (canonical repo fragmented).
- **Foundation / base:** Xlib.
- **Repository:** `https://github.com/0intro/wmii` (Kris Maglione's upstream repo).
- **Scope:** Plan 9-inspired tiling WM by Anselm R. Garbe and Kris Maglione introducing dynamic tag strings, vertical columns, and live 9P filesystem IPC. Directly inspired `dwm` and `i3`.

## Ideas worth taking

- **Dynamic tags instead of rigid single-home workspaces.** `adopt` (already in `tam-pane 0.8.42` via 9 tags with Set/Mirror/Omarchy semantics).
- **Column-based tiling.** `adopt` (reflected in `tam-pane 0.8.42`'s `scroller` layout, without requiring manual column creation/destruction).
- **Uniform scriptable control plane exposing live state & events.** `adopt` (already in `tam-pane 0.8.42` via line-based `tam-pane msg` IPC, avoiding 9P/`libixp` FUSE mount overhead).
- **Plan 9 9P filesystem server in the WM.** `reject` Mounting and serving a virtual filesystem (`libixp` + 9P) adds protocol complexity, blocking-I/O traps, and tooling friction compared to simple line-based Unix socket IPC (`tam-pane msg`).

## Things to avoid

- **Unbounded free-form tag strings in core layout logic.** Arbitrary dynamic tag names complicate bar layout, keybindings, and quick mental recall; `tam-pane`'s fixed 9 tags stay crisp and predictable.
- **Serving FUSE/9P directly from the compositor.** Line-based IPC gives 95% of the scriptability (shell, Lua, `tam-dock`) with a fraction of the attack surface and code.

## Where to look

- `https://github.com/0intro/wmii` (upstream historical repository).
