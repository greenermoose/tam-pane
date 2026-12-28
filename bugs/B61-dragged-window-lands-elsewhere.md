# B61: A dragged window lands where the indicator did not show it

- **Status:** Fix available
- **Severity:** medium
- **Affected versions:** 0.9.12 and earlier; seen on 0.9.11
- **Fixed in:** 0.9.13; Fred has not tried it yet
- **Reported:** 2026-12-27, Fred: "the indicator showed that the window would
  be placed to the left of the existing window. But when I released the
  button, the window was actually placed to the right."

## What happens

Drag a tiled window with Meta+left. The green indicator shows where it will
go. Usually it goes there, but sometimes it lands on the other side of the
window under the pointer, or above or below it.

## What should happen

The window lands exactly where the indicator was.

## Steps to reproduce

1. Put one window on each of two displays. Click the one on the second.
2. Drag the window of the first display onto the left part of the other,
   about halfway down. The indicator shows the left half.
3. Release. On 0.9.12 the window takes the right half.

## Cause

There were two, and both come from working out the indicator and the drop
separately.

1. Between displays, the window was first moved to the new display and then
   dropped. The move changes the focus. When the display had a focused window
   of its own and anything listens for focus changes, as the desktop session
   does, the windows are arranged at once. That already gave the dragged
   window a place beside the target. The drop then took the two for old
   neighbours, for which the middle third means "change places", so left
   became right. In the outer thirds it became above or below.
2. On one display, taking the window out of its old place can give the target
   another shape. The split was then turned to suit the new shape, so left
   became above. The indicator did not allow for this.

## Fix and verification

The window takes its place in the new display's layout before it moves there.
The indicator now comes from making the same drop on a copy of the layout, so
the two cannot differ. A drop keeps the side the pointer chose.

`test_tiled_drop` (`make test-input`, suite `--tiled-drop`) drags a window as
Fred did, then makes 300 drops on and between two displays, and compares the
indicator with the result. `test_layouts` does the same for 518,400 drops
without a display. Both fail on 0.9.12 and pass on 0.9.13.
