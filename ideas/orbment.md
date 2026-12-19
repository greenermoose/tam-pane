# orbment

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic, plugin-based compositor.
- **Language / config / size:** C; configured via plugins; size not measured.
- **License & status:** GPL-3.0; historical (2016).
- **Foundation / base:** `wlc` (`loliwm` lineage).
- **Repository:** `https://github.com/Cloudef/orbment`
- **Scope:** Modular Wayland compositor by Cloudef built on `wlc` to explore loading WM behavior as dynamically linked plugins.

## Ideas worth taking

- **Dynamic native C plugin architecture.** `reject` Loading arbitrary shared-object plugins in-process risks ABI churn, crashes, and global-state leakage — directly violating `tam-pane 0.8.42`'s zero-global-state small-module C17 discipline. `tam-pane` uses sandboxed Lua 5.5 and line-based IPC (`tam-pane msg`) for safe extensibility instead.

## Things to avoid

- **In-process native plugin loading.** Shared-library plugins give untrusted or stale modules full memory access to the compositor.
- **Deprecated `wlc` backend.** Replaced long ago; incompatible with `tam-pane`'s direct `libtam` + Mesa + `libinput` stack.

## Where to look

- `https://github.com/Cloudef/orbment` (historical repository).
