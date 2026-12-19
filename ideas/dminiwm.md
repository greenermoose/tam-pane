# dminiwm

*Starter notes from known design and CSV metadata; no verified public repository (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; dynamic tiling.
- **Language / config / size:** C (uncertain); compile-time recompile config (uncertain); aimed at under 1000 SLOC.
- **License & status:** Unknown / unverified; dormant (c. 2013 per CSV metadata).
- **Foundation / base:** XCB port of `catwm`, by the author of `snapwm` (`moetunes`).
- **Repository:** None verified.
- **Scope:** Ultra-minimalist `catwm`-derived tiling WM that later served as `snapwm`'s base.

## Ideas worth taking

- **Hard SLOC budget discipline.** `adopt` in spirit (matches `tam-pane 0.8.42`'s small-module C17 discipline). Holding modules to a tight line budget exposes accidental complexity early.
- **Clean async protocol boundary.** `reject` directly (XCB is X11-only), though keeping protocol I/O non-blocking and minimal remains a core `tam-pane` principle.

## Things to avoid

- **Under-1000-SLOC as a dogma.** `dminiwm` itself was extended into `snapwm` because users inevitably needed reloadable config and status integration; cutting features below the usable floor just pushes complexity into fragile patches.
- **Unverified / abandoned code.** Historical reference only; never borrow code without verified license and source.

## Where to look

- Historical; no verified public repository. (See lineage siblings [catwm.md](catwm.md) and [snapwm.md](snapwm.md).)
