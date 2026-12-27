# B60: The composer's text is distorted

- **Status:** Fix available
- **Severity:** low
- **Affected versions:** 0.2.7 to 0.9.10
- **Fixed in:** 0.9.11; Fred has not tried it yet
- **Reported:** 2026-12-27, Fred: "the fonts are weird"

## What happens

The composer's letters are tall, narrow and jagged, and uneven on a display
with a scale of 1.25. A letter with an accent shows as a question mark.

## What should happen

The composer's text looks like the text in the terminal.

## Cause

The panel used a built-in 8x8 bitmap font with every row drawn twice. It was
drawn at scale 1, so a scaled display enlarged the result again.

## Fix and verification

The panel is drawn with the monospace font that `tam-last` uses, through
`libtam-vte`, at the display's own pixel size and on whole pixels. The bitmap
font remains for a machine where no font file can be read.

Pictures at scales 1 and 1.25, with and without a font file, look right.
`test_composer` checks that the panel starts on a whole pixel.
