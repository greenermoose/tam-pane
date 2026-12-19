# dwl-guile

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland, dynamic tiling (`dwl` lineage; master-stack, monocle, floating, tags).
- **Language, config & size:** C + GNU Guile Scheme (`libguile`); configured in Guile Scheme with live REPL evaluation. Exact line count not confirmed via web search.
- **License & status:** GPL (inherits `dwl` GPLv3 + CC0 TinyWL portions); niche/active Guix-oriented fork.
- **Foundation/base:** `dwl` / `wlroots`.
- **Repository:** `https://github.com/engstrand-config/dwl-guile`
- **Scope:** Programmable `dwl` fork tailored to GNU Guix System (`home-service-dwl-guile`), replacing `config.h` recompilation with Guile Scheme startup config, `-e "<sexp>"` CLI evaluation, and an optional Unix-socket REPL server (e.g. Geiser in Emacs).

## Ideas worth taking

- **Evaluating expressions against a running compositor (`dwl-guile -e` / live socket).** `consider` *(evaluate carefully alongside `tam-pane`'s watchdog and non-blocking Lua policy)*.
  - Being able to inspect or tweak live state from a CLI saves restart cycles, though `tam-pane` prefers explicit line-based IPC commands (`tam-pane msg`) and live config reload rather than exposing an unrestricted eval socket.
- **Declarative, reproducible config-to-compositor integration.** `adopt` *(already achieved in Tamlinux with Lua 5.5 config + live reload, without needing Guix)*.

## Things to avoid

- **Unbounded in-process REPL server.** An interactive `libguile` REPL socket inside the compositor has no instruction budget, wall-clock deadline, or memory cap; a blocking or runaway expression stalls the entire display server. `tam-pane` sandboxes Lua 5.5 with an instruction budget, wall-clock deadline (including pattern matching), memory cap, and non-blocking calls only.
- **Guile/Scheme runtime weight and Guix coupling.** Bringing in `libguile` (plus Boehm GC) adds substantial runtime complexity compared to Lua 5.5.
- **Global state inherited from `dwl` and `wlroots` coupling.** `tam-pane` keeps zero global state on its own `libtam` Wayland server.

## Where to look

- `https://github.com/engstrand-config/dwl-guile` (README, Guile API docs, REPL server usage)
- `https://github.com/engstrand-config/home-service-dwl-guile` (companion Guix Home service, for context on declarative session setup)
