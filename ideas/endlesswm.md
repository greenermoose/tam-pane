# EndlessWM

*Starter notes from project documentation and web sources (2026-12-19).*

## What it is

- **Protocol & tiling style:** **Wayland** (CSV incorrectly listed X11); horizontal scrolling window manager proof of concept from before the `niri` era.
- **Language / config / size:** C; config format unverified.
- **License & status:** GPL-3.0 License; proof-of-concept prototype (not intended as a daily driver).
- **Foundation / base:** Built on the deprecated `wlc` Wayland compositor library.
- **Repository:** <https://github.com/peterfajdiga/EndlessWM>
- **Scope:** Infinitely wide horizontal strip where windows keep preferred widths and fill output height, scrolling horizontally instead of resizing or overlapping.

## Ideas worth taking

- **Preferred-width horizontal strip scrolling.** `adopt` (already realized in `tam-pane 0.8.42`'s `scroller` layout). EndlessWM is an early Wayland precedent confirming the core UX appeal later popularized by `niri`: windows keep readable widths instead of getting crushed as more open.
- **Early proof-of-concept scoping.** Validate layout ergonomics simply before layering animation and complex policies.

## Things to avoid

- **Third-party compositor wrapper libraries (`wlc` / wlroots).** `wlc` was deprecated and abandoned — exactly the dependency risk `tam-pane` avoids by building directly on `libtam` + Mesa + `libinput`.
- **Copying GPL-3.0 code into permissive/differently licensed modules.** Ideas only; verify compatibility before referencing code.
- **Single-mode scrolling only.** `tam-pane 0.8.42` keeps 4 complementary layouts (`dwindle`/`master`/`scroller`/`monocle`) because scrolling alone is not ideal for every tag.

## Where to look

- <https://github.com/peterfajdiga/EndlessWM>
