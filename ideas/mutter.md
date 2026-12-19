# Mutter

*Starter notes from public repository overview and web search (2026-12-19); source not read.*

## What it is

- **Protocol & tiling style:** Borderline — GNOME's desktop/stacking WM and Wayland compositor; built-in tiling is limited to edge/corner snapping (half/quarter).
- **Language, config & size:** C (GLib/GObject, Meson; evolved from Metacity + Clutter); very large codebase, exact size not verified.
- **License & status:** GPL-2.0-or-later; actively maintained core GNOME component.
- **Foundation/base:** Custom Wayland/X11 compositor stack (GLib, GObject, Clutter/Cogl ancestry).
- **Repository:** `https://gitlab.gnome.org/GNOME/mutter`
- **Scope:** Full desktop Wayland compositor and X11 WM; not a dedicated tiling WM.

## Ideas worth taking

- **Clean edge/corner snap affordance for floating windows.** `consider` — low priority while `tam-pane 0.8.42` is tiling-first, but simple pointer-to-edge snapping for floating windows could be considered if ever needed.
- **Mature Wayland protocol/multi-monitor edge-case knowledge.** `consider` — Mutter is a useful reference when checking tricky xdg-shell, scaling, or multi-output invariants (design/spec lessons only, not code).
- **Desktop/stacking-first model with external tiling extensions.** `reject` — pushes real tiling out to fragile GNOME Shell extensions instead of owning layouts natively.

## Things to avoid

- **GLib/GObject/Clutter/Cogl complexity and global singleton sprawl.** Directly conflicts with `tam-pane`'s C17, plain Make, zero-global-state, small-module rules.
- **GPL-2.0-or-later code reuse.** Consult behavior only; keep `tam-pane` independent.
- **X11 legacy burden inside the compositor.** `tam-pane 0.8.42` omits XWayland entirely.

## Where to look

- `https://gitlab.gnome.org/GNOME/mutter` — Wayland/output design docs and edge-tiling discussions.
