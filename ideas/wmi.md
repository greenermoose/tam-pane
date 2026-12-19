# wmi

*Starter notes from known design, CSV metadata, and suckless summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; dynamic/manual tiling with vi-like modes.
- **Language / config / size:** C++ (early Anselm R. Garbe codebase); config details not verified; size not measured.
- **License & status:** MIT; historical (2003–2009).
- **Foundation / base:** Xlib.
- **Repository:** Historical suckless archive reference (`https://oldgit.suckless.org/wmi/file/man/wmi.1.html`; no modern active repo).
- **Scope:** Early minimalist tiling WM combining influences from `TrsWM`, `Ion`, and `larswm`, directly preceding `wmii` and `dwm`.

## Ideas worth taking

- **Modal keyboard ergonomics (`vi`-style modes).** `consider` `tam-pane 0.8.42` uses a chord composer rather than persistent vi-style normal/command modes; modal layers are worth revisiting only if chord sequences ever grow too cramped, since silent mode confusion is a known UX pitfall.

## Things to avoid

- **C++ complexity for a small minimalist WM.** Even its own author abandoned C++ when rewriting into C (`wmii` and `dwm`), matching `tam-pane`'s C17 + plain Make choice.
- **Confusing silent input modes.** If a user forgets which mode is active, normal keystrokes trigger destructive WM actions instead of reaching the focused app.

## Where to look

- `https://oldgit.suckless.org/wmi/file/man/wmi.1.html` (historical suckless manpage).
