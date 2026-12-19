# StumpWM

*Notes from repository/docs checked via web search (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual frame-splitting tiling window manager (successor to `ratpoison`), keyboard-driven with no conventional titlebars, buttons, icons, or toolbars.
- **Language, config & size:** Common Lisp (100%, typically run on SBCL); live Lisp reconfiguration. Exact line count not verified via search.
- **License & status:** GPL-2.0-or-later; active (date-based releases `YY.MM`, latest `26.11 Bengal` in November 2026).
- **Foundation / base:** CLX (Common Lisp X interface), plus `cl-ppcre` and `alexandria` (typically via Quicklisp).
- **Repository:** `https://github.com/stumpwm/stumpwm`
- **Scope:** Emacs / GNU Screen-style window manager where every keystroke maps to a named command, with an interactive command prompt and live introspection/reconfiguration.

## Ideas worth taking

- **Every keybinding maps to a named command.** `adopt` *(aligns with `tam-pane 0.8.42` Lua bindings + `tam-pane msg` Unix-socket IPC)*.
  - Naming every action once and calling the same command table from keybindings, chord overlays, and IPC avoids duplicated logic and makes scripting predictable.
- **Prefix-key / chord-driven keyboard workflow (`C-t` model).** `adopt` *(already in `tam-pane 0.8.42` via the one-handed chord composer/overlay)*.
  - StumpWM popularized Screen-style prefix keys so window-manager shortcuts avoid colliding with application bindings. `tam-pane` adapts this cleanly with its chord composer and overlay instead of forcing a single rigid `C-t` chord everywhere.
- **Live reconfiguration without losing window state.** `adopt` *(already in `tam-pane 0.8.42` via live-reloading Lua 5.5)*.
  - StumpWM treats the running WM as live programmable state. `tam-pane` gives similar agility via budgeted Lua reload while keeping core C17 state insulated behind safety limits.
- **Minimal chrome (no built-in buttons, icons, or toolbars).** `adopt` *(already in `tam-pane 0.8.42` + separate `tam-dock` panels)*.

## Things to avoid

- **Unbounded live code execution inside the WM.** Common Lisp's unrestricted live image can hang or corrupt the session if user code loops or blocks. `tam-pane 0.8.42` keeps Lua 5.5 capped with an instruction budget, wall-clock deadline, memory cap, and non-blocking calls only.
- **Heavy runtime / GC dependency (SBCL + Quicklisp + CLX).** Directly conflicts with `tam-pane`'s small C17 + plain Make + `libtam` stack.
- **Manual frame splitting as the only tiling model.** `tam-pane 0.8.42` defaults to dynamic per-tag layouts (`dwindle`, `master`, `scroller`, `monocle`).
- **Interactive prompt UI built directly into the WM.** `tam-pane` delegates launchers, bars, and panels to `tam-dock` and external tools.

## Where to look

- `https://github.com/stumpwm/stumpwm` (repository README, releases, and manual)
- StumpWM manual sections on commands, keymaps, and prefix keys (linked from the repository / `stumpwm.github.io`)
