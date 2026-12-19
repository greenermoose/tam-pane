# tileWin

*Notes from limited public web search (2026-12-19). No public index entries for `github.com/KsmBl/tileWin` were returned by web search (the repository may be private, renamed, deleted, or unindexed). Details below rely strictly on catalog metadata and must be checked directly against the repo before acting.*

## What it is

- **Protocol & tiling style:** Wayland; hybrid (Sway-like tile mode plus Windows-like floating mode, per catalog).
- **Language / config / size:** C; Sway-compatible config in tile mode (per catalog). Exact LOC/size not confirmed.
- **License & status:** License and current status unknown / unconfirmed. (Author `KsmBl` has other public GitHub repos including a Linux/OS project referencing Wayland/Sway, but `KsmBl/tileWin` itself did not appear in search results.)
- **Foundation / base:** Sway-based, wlroots (per catalog).
- **Repository:** https://github.com/KsmBl/tileWin (not publicly indexed in web search as of 2026-12-19)
- **Scope:** A Sway-based Wayland compositor offering a Sway-like tiling mode alongside a traditional floating desktop mode (unverified beyond catalog summary).

## Ideas worth taking

- **Clear, explicit mode switching between tiling and floating.** `consider`
  - Unverified in source, but the high-level concept—keeping floating behavior predictable for users who want a conventional desktop mode—is worth noting against `tam-pane 0.8.42`'s per-tag layout memory and floating scratchpad.

## Things to avoid

- **Forking Sway / wlroots to bolt on a second floating desktop paradigm.** Maintaining Sway's nested container tree plus a separate floating window-management UX doubles edge cases in focus, stacking, resize handles, and IPC. `tam-pane` keeps a pure C17 server on `libtam` with 4 tiling layouts and a simple floating scratchpad.
- **Depending on unverified/vanished upstream forks.** Since `KsmBl/tileWin` is unreachable/unindexed in public search, treat it purely as a design pointer until a live repo is verified.

## Where to look

- https://github.com/KsmBl/tileWin (verify availability, README, and license directly)
- See also `sway.md` in this directory for verified Sway design notes.
