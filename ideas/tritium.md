# tritium

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** X11; manual tabbed frame tiling (`Ion`-inspired).
- **Language / config / size:** Python; size not measured.
- **License & status:** GPL-2.0; dormant (2015).
- **Foundation / base:** `PLWM` ("Pointless Window Manager" Python X11 library).
- **Repository:** `https://github.com/stew/tritium`
- **Scope:** From-scratch `Ion3`-inspired tabbed/tiling X11 WM written in Python on top of `PLWM` without sharing Ion code.

## Ideas worth taking

- **None beyond `Ion`/`PWM` tabbed frames.** `reject` All notable UX ideas originate in `PWM`/`Ion` (already assessed separately); rebuilding them in Python adds no new layout or IPC insight for `tam-pane 0.8.42`.

## Things to avoid

- **Python as the core window-manager/compositor runtime.** Unsuitable for predictable frame pacing, low idle wakeups, and minimal dependencies in a Wayland compositor.
- **Unmaintained third-party WM toolkit (`PLWM`).** Coupling core logic to a niche wrapper library leaves the project stranded when the library dies.

## Where to look

- `https://github.com/stew/tritium` (dormant repository).
