# StarWM

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; hybrid floating and tiling WM experiment.
- **Language / config / size:** Rust; config format unknown.
- **License & status:** GPL-3.0 License; **discontinued / archived** (2022; README explicitly warns it is "not very usable").
- **Foundation / base:** Experimental extensible X11 window manager by `curlpipe`.
- **Repository:** <https://github.com/StarWM/StarWM>
- **Scope:** Unfinished extensibility experiment rather than a daily-driver WM.

## Ideas worth taking

- **Honest README status signaling.** `adopt` as project hygiene (matches Tamlinux's plain-words honesty): explicitly documenting what works and what is experimental saves readers and contributors wasted effort.

## Things to avoid

- **Over-indexing on "extensibility" before core WM basics are solid.** StarWM stalled as "not very usable." `tam-pane 0.8.42` stays grounded: 4 clean layouts, 9 tags, floating scratchpad, sandboxed Lua 5.5, and line-based IPC.
- **Rust toolchain inside the `tam-pane` compositor.** `tam-pane` is strictly C17 + plain Make.
- **GPL-3.0 code borrowing.** Discontinued prototype; not worth touching.

## Where to look

- <https://github.com/StarWM/StarWM>
