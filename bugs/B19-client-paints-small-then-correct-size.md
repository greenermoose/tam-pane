# B19: Chromium and Cursor paint small, then at the correct size

- **Status:** Confirmed
- **Severity:** low
- **Affected versions:** through 0.7.40 (show-order work in 0.7.35–0.7.40
  did not clear it)
- **Fixed in:**
- **Reported:** 2026-12-08, by Fred ("both chromium and cursor are painting
  small first and then at the correct size")
- **Found by:** Fred, after the 0.7.40 deferred-content frame trial

## What happens

On first show, Chromium and Cursor (Electron) briefly paint a small buffer
in the window, then redraw at the tiled size. The flash is visible and
annoying; the session stays usable.

## What should happen

A new window shows empty chrome at the tiled size, then app content at
that same size — never a small-then-expand paint.

## Steps to reproduce

On a DRM session with default `TAM_PANE_NODES=tam`, log in and start
Chromium or Cursor. Watch the first paint: a small frame appears, then
the correct size.

## Cause

Open. Mitigations tried and still insufficient:

- 0.7.35: sync enter/preferred scale before first present
- 0.7.36: hide until first size configure ack
- 0.7.37: journal `show:` sequence and size-mismatch warn
- 0.7.38: chrome-first show (border + empty fill, defer app content)
- 0.7.39: themeable `window_fill_color`
- 0.7.40: frame callbacks while content waits; ack accepts newer serials

Not pursued further in the 0.7.41 surface-leaf copy slice.

## Fix and verification

None yet. Track here; do not block remaining P6 node work.
