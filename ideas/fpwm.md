# fpwm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; tiling window manager.
- **Language / config / size:** Python; config format unverified (likely Python).
- **License & status:** **No explicit license file** in repository (standard copyright / all-rights-reserved defaults apply); dormant/unknown.
- **Foundation / base:** Small personal Python X11 project by Stéphane Duverger.
- **Repository:** <https://github.com/sduverger/fpwm>
- **Scope:** Minimalist personal tiling WM experiment.

## Ideas worth taking

- **Rapid prototyping of tiling math in a high-level script.** `reject` for the compositor core; `consider` only as a quick offline test idea (or in Lua 5.5) when checking geometry edge cases.

## Things to avoid

- **Python runtime as the window manager.** High memory/startup overhead and GC pauses compared with C17 + plain Make.
- **Missing license.** Do not borrow or adapt code from an unlicensed repository.
- **Limited public documentation.** Not a reliable reference for edge cases or multi-monitor behavior.

## Where to look

- <https://github.com/sduverger/fpwm>
