# pudu

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** Wayland; dynamic tiling (master-stack layout).
- **Language / config / size:** C; plain text config (`~/.config/pudu/config`) with hot reload. Exact LOC/size not confirmed from search results.
- **License & status:** GPL-3.0. Early-stage solo hobby project; exact commit activity not confirmed.
- **Foundation / base:** wlroots (pure Wayland; intentionally no XWayland).
- **Repository:** https://github.com/vodkanull/pudu
- **Scope:** A minimal, single-process tiling Wayland compositor with a "dash of eye candy" (sliding workspace transitions, Kawase blur, "jelly snap" animation).

## Ideas worth taking

- **Intentionally pure Wayland (no XWayland).** `adopt` (already in `tam-pane 0.8.42`)
  - Drops substantial protocol, window-lifecycle, and security surface cleanly.
- **Simple, hot-reloadable configuration.** `adopt` (already in `tam-pane 0.8.42` via live Lua 5.5 reload)
  - Reinforces fast iteration without restarting the session.

## Things to avoid

- **Killing and re-running autostart processes on config reload.** `pudu`'s reload flow kills and restarts autostarted apps; reloading compositor config should update state in place without tearing down user processes.
- **Always-on decorative physics ("jelly snap") and Kawase blur.** Springy bounce effects and multi-pass blur increase GPU activity and wakeups; if `tam-pane` ever offers visual polish, it belongs strictly behind its narrow optional effects interface and must stop drawing when idle.
- **wlroots dependency.** `tam-pane` uses its own Wayland server on `libtam` + Mesa + direct `libinput`.

## Where to look

- https://github.com/vodkanull/pudu (README and `src/` directory)
