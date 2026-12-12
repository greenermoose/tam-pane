# B19: Chromium and Cursor paint small, then at the correct size

- **Status:** Confirmed
- **Severity:** low
- **Affected versions:** through 0.8.14 (show-order work in 0.7.35–0.7.40
  did not clear it; seen again on 0.8.14, see below)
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

### 2026-12-11 occurrence on 0.8.14

One warning in the `tam-pane` 0.8.14 run started 2026-12-11 08:12:30 EST
(system journal, boot `d881cd60-9245-4ff5-910c-e8ff8ea84dee`, window
08:12:30–08:13:32 EST; no journal entries at error priority for that run):
`show: content after ack still smaller than window`, from
`tp_client_set_scene_enabled` in `src/client.c`. The Chromium window was
tiled at content 1898x1024 on a scale 1.00 output; its pre-tile buffer was
1536x864 while awaiting configure serial 330, and at ack its buffer was
1918x1044, so content was shown with a size mismatch. Note the buffer was
larger, not smaller, than the content area: the warning text assumes a
direction, but `client_buffer_matches_place` (`src/client.c`) only tests
inequality against `content_geom`.

Root cause is still open. Investigate, in order:

1. Whether the ack that cleared the wait was the tiled-size configure or a
   later superseding configure: `on_commit` clears `await_configure` for any
   serial at or after the awaited one, and then promotes any-buffer content
   without requiring a size match.
2. Whether Chromium's buffer legitimately differs from the toplevel content
   geometry (shadow or geometry offset, viewport, buffer scale), so the
   comparison itself needs the geometry-adjusted size.
3. Whether content should wait for a matching buffer instead of being shown
   on mismatch, without reintroducing the blank-content hang the deferred
   frame callbacks in 0.7.40 fixed.

## Fix and verification

None yet. Track here; do not block remaining P6 node work. To close:
reproduce the 0.8.14 sequence, name which of the causes above applies, fix
it, and verify first show of Chromium and Cursor at scale 1.00 and 1.25 with
no small-then-expand paint and no size-mismatch warning.

### 2026-12-12: separate regression on 0.8.29 (B50)

On 0.8.29, Cursor stayed on the empty fill instead of painting small and
then large. That was a different defect: the 0.8.29 build stopped sending
the 0.7.40 frame callbacks to deferred content. It is tracked and fixed as
[B50](B50-electron-blank-on-native-frame-gap.md) in 0.8.30. B19 itself
is unchanged.
