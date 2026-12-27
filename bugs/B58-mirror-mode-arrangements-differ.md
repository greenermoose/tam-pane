# B58: Mirror mode shows a different arrangement on each display

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.7.27 to 0.9.3
- **Fixed in:** 0.9.4; Fred has not tried it yet
- **Reported:** 2026-12-13, Fred, as "an issue with Mirror mode". He did not
  say what he saw, so this may not be all of it.

## What happens

With two or more windows on a tag, each display arranges them its own way. A
window that is wide on one display can be tall on the next, and its copy is
stretched to fit. Resizing a window or changing the layout changes only one
display.

## What should happen

Every display shows the same arrangement, and no window is stretched.

## Steps to reproduce

1. Connect two or more displays. In Set Mode, open three windows on one tag,
   focus the first, and open a fourth.
2. Choose Mirror Mode in the dock.

On 0.9.3 the first display keeps its two by two grid. The others show one
tall window beside three smaller ones.

## Cause

Each display keeps its own layout for every tag. On entering Mirror Mode, a
display that had not shown the tag added the windows in the order they were
opened. Later commands changed only the layout of one display. Sharing the
split tree would not be enough: the dwindle layout picks the direction of a
split from the shape of the display.

## Fix and verification

A tag is now arranged once, on the display that already holds its windows.
The others show that arrangement at one even scale, centered
(`src/mirror.c`). On a display of another shape this leaves a margin, which is
black beside a fullscreen window. Commands and drags on any display act on the
one arrangement. Set Mode and Omarchy Mode are unchanged.

`test_mirror_mode` (`make test-input`, suite `--mirror`) covers two displays,
three with the sizes and scales on `bosgame`, every command above, drags, and
the loss of a display. It fails on 0.9.3 and passes on 0.9.4.
