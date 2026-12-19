# 2wm

*Starter notes from known design, CSV metadata, and suckless summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; ultra-minimal dynamic tiling ("stereo window manager", single view, no tags).
- **Language / config / size:** C; configured by editing `config.h` and recompiling; size not measured.
- **License & status:** MIT / X Consortium License; historical (2010).
- **Foundation / base:** Xlib (`dwm` stripped-down sibling).
- **Repository:** `https://oldgit.suckless.org/2wm/log.html` (historical suckless archive).
- **Scope:** Stripped-down `dwm` experiment removing tags altogether to provide a single minimal view for dual/stereo-monitor setups.

## Ideas worth taking

- **Stripping out unused state for extreme simplicity.** `consider` A useful reminder to keep `tam-pane 0.8.42`'s module interfaces tight, though removing tags entirely goes too far for daily multitasking.
- **Tagless single-view-only model.** `reject` `tam-pane`'s 9 tags (Set/Mirror/Omarchy) are a core productivity primitive; dropping them forces everything into one crowded layout.

## Things to avoid

- **Over-minimalism that removes essential organization.** Stripping tags just to shave LOC hurts real desktop workflows.
- **Compile-time `config.h` only.** `tam-pane` keeps live configuration safe and flexible via sandboxed Lua 5.5 and `tam-pane msg`.

## Where to look

- `https://oldgit.suckless.org/2wm/log.html` (historical suckless archive).
