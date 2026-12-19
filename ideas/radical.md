# radical

*Starter notes from known design, CSV metadata, and repository summary check (2026-12-19); source not cloned or read.*

## What it is

- **Protocol & tiling style:** Wayland; scripted tiling compositor.
- **Language / config / size:** Implementation/scripting language not verified from summary (Undesktop guidelines favor C and forbid C++); size not measured.
- **License & status:** Undesktop project code convention is BSD-3-Clause (exact repo LICENSE not verified); GitHub repository archived January 2026.
- **Foundation / base:** Unknown (source not read).
- **Repository:** `https://github.com/undesktop/radical` (archived; CSV listed only `https://undesktop.github.io/` and noted no repo found).
- **Scope:** Experimental scripted tiling Wayland compositor under the Undesktop umbrella aiming to decouple window management from monolithic desktop environments.

## Ideas worth taking

- **Decoupling desktop components from the compositor.** `adopt` (already in `tam-pane 0.8.42`, which splits dock/bar into `tam-dock` and keeps the compositor focused on window management, IPC, and rendering).
- **Scripted tiling policy.** `consider` Keep watching whether specific declarative scripting patterns emerge, though `tam-pane` already pairs 4 fixed C layouts with sandboxed Lua 5.5 rather than delegating core tiling to scripts.

## Things to avoid

- **Unverified/archived scope churn.** Without reading source, avoid importing assumptions about `radical`'s script ABI; `tam-pane`'s plain C17 modules and explicit IPC contract are already proven.

## Where to look

- `https://github.com/undesktop/radical` (archived January 2026) and `https://undesktop.github.io/`.
