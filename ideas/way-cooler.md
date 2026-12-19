# Way Cooler

*Notes from repository/docs and published postmortem checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling compositor originally aiming to bring `awesome`'s Lua extensibility and workflow to Wayland.
- **Language, config & size:** Rust (with C interop for `wlroots-rs`); Lua and YAML configuration in earlier versions, later experimenting with running a patched `awesome` client as the UI/bar layer.
- **License & status:** MIT License; archived / discontinued (postmortem published January 2020).
- **Foundation / base:** Initially `wlc`, then attempted a major rewrite onto `wlroots` via custom Rust bindings (`wlroots-rs`).
- **Repository:** `https://github.com/way-cooler/way-cooler`
- **Scope:** Ambitious attempt to recreate `awesome`'s full API, object model, and signals on Wayland; best studied today for its candid postmortem.

## Ideas worth taking

- **The lesson of why it stalled: do not copy another WM's entire API at once.** `adopt` *(lesson applied throughout `tam-pane`; originally noted for P2)*.
  - Ship a small, versioned `tp` Lua API and grow it only for real needs. Trying to mirror `awesome`'s full object model, signals, and patched client layer led to burnout and unmaintainable scope creep.
- **Separate the bar/panel layer from the compositor core.** `adopt` *(already implemented in Tamlinux with `tam-dock`; Quickshell retired under D287)*.
  - Way Cooler's late pivot toward running `awesome` as a separate client UI recognized the right split, though coupling it via custom `awesome`-specific protocols added too much maintenance weight.
- **Direct language ergonomics matter.** `consider` *(validates `tam-pane 0.8.42`'s C17 + `libtam` choice)*.
  - Way Cooler's postmortem noted that wrapping callback-heavy C lifecycle code (`wlroots`) in strict Rust ownership idioms (`wlroots-rs`) consumed thousands of commits, especially for hotplugging dynamic objects like outputs. Writing `tam-pane` directly in C17 against its own `libtam` avoids both wrapper friction and upstream `wlroots` churn.

## Things to avoid

- **Copying another project's API wholesale.** Scope explodes and locks you into someone else's X11-era assumptions.
- **Chasing a moving third-party wrapper framework (`wlc` → `wlroots` → `wlroots-rs`).** Mid-project foundation rewrites drain solo/small teams; `tam-pane 0.8.42` builds directly on `libtam` + Mesa + `libinput`.
- **Single-maintainer scope far beyond core tiling.** Even with ~2,000 GitHub stars, Way Cooler lacked core contributors to carry the complexity; keep `tam-pane` small (modules <= ~800 lines, zero global state, plain Make).

## Where to look

- `https://github.com/way-cooler/way-cooler` (archived README)
- Project postmortem (January 2020) and `wlroots-rs` retrospective posts linked from the archived repository / `way-cooler.org`
