# Taiwins

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling + floating, Awesome-inspired.
- **Language / config / size:** C core with Lua configuration/extensibility; size not measured.
- **License & status:** GPL (exact version not verified from summary); historical / unmaintained (2020).
- **Foundation / base:** Originally experimented with `libweston` and later `wlroots`, then moved toward its own internal `libtaiwins` library.
- **Repository:** `https://github.com/taiwins/taiwins`
- **Scope:** Modular Wayland compositor with built-in shell/widgets and Lua-driven customization.

## Ideas worth taking

- **Lua configuration over a C compositor core.** `adopt` (already in `tam-pane 0.8.42`, using sandboxed Lua 5.5).
- **Owning a small internal compositor library instead of chasing `libweston`/`wlroots`.** `adopt` (mirrors `tam-pane 0.8.42`'s choice of `libtam` + Mesa + direct `libinput`). Taiwins' own migration away from heavy external libraries is a useful validation of the trade-off — and a cautionary note about maintenance burden for solo authors.

## Things to avoid

- **Built-in shell widgets and Awesome-style UI chrome inside the compositor.** `tam-pane` keeps bar/dock UI in a separate `tam-dock` process so UI glitches or redraws cannot destabilize window management or wake the GPU unnecessarily.
- **Multiple backend rewrites.** Churning between `libweston`, `wlroots`, and a custom library stalled Taiwins' momentum; keep `tam-pane` committed to one clean stack.

## Where to look

- `https://github.com/taiwins/taiwins` (archived/unmaintained) and project site `https://taiwins.github.io/`.
