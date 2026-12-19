# howm

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** X11; manual/modal tiling WM designed to behave like `vi` (modes, operators, and motions).
- **Language / config / size:** C; config format unverified.
- **License & status:** GPL-2.0 License; status unknown.
- **Foundation / base:** Standalone lightweight X11 window manager.
- **Repository:** <https://github.com/HarveyHunt/howm>
- **Scope:** Keyboard-driven modal window manager applying `vi`-style operator + motion grammar to window management.

## Ideas worth taking

- **Composable operator + motion key grammar (chords/modes).** `consider` alongside `tam-pane 0.8.42`'s chord composer. Expressing actions like `<prefix> <op> <dir>` (e.g., move/resize/focus with a consistent directional set) scales cleanly without inventing dozens of obscure multi-modifier chords.
- **Explicit modal feedback.** `adopt` *if* using transient resize/move modes — any modal state should be clearly visible (e.g., via `tam-dock` or subtle border feedback) so keys never feel "stuck."

## Things to avoid

- **Hidden/unannounced vim modes by default.** Trap for non-vim muscle memory and accidental key swallowing; keep normal typing direct and reserve chords/modes for explicit prefixes.
- **GPL-2.0 code borrowing.** Treat as design inspiration only unless license compatibility is explicitly approved.
- **Over-engineering key grammars.** Simple chord sequences in `tam-pane`'s composer cover everyday use without replicating all of `vi`.

## Where to look

- <https://github.com/HarveyHunt/howm>
- Project site / docs linked from repository README (`github.io` docs)
