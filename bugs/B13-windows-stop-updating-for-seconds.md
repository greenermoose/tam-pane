# B13: Windows stop updating for about ten seconds

- **Status:** Instrumented, cause unknown
- **Severity:** major
- **Affected versions:** 0.4.14 seen; earlier versions unknown
- **Fixed in:** not fixed
- **Reported:** 2026-12-06, by Fred ("It froze up"; "It has happened
  twice now")
- **Found by:** Fred, on bosgame

## What happens

Terminal windows stop updating. The pointer keeps moving. A new tam-last
window opens and paints, but stays blank for about ten seconds before
its shell prompt appears. Then everything recovers without help.

## What should happen

Windows keep updating, and a new terminal shows its prompt at once.

## Evidence so far

Journal: bosgame, boot d881cd60, 2026-12-06 about 20:41 to 20:42:15.

- No kernel, GPU, out-of-memory or core-dump messages. Timer jobs ran
  on time, and the dock refreshed its widgets throughout.
- The new tam-last and its tam-clam shell both started at 20:42:04. The
  shell had read nothing from disk; a fresh tam-clam prints its prompt
  in 0.06 s. So the prompt was ready, and the window was not redrawn.
- tam-last draws again only after the compositor sends frame done and
  has handed back a buffer. Either one held back by tam-pane leaves
  exactly a painted, blank window. A stalled tam-last would look the
  same, but the agy session's terminal froze too.
- tam-pane wrote its messages to tty2 only. The screen kept there shows
  HDMI-A-1 removed and returning and full modesets of all three outputs,
  undated, some time after 11:16. Its last lines are Fred's VT switches
  at 20:42:24, :28 and :33.

## Instrumentation (0.4.15 with tam-last 0.3.12)

The session launcher now sends tam-pane's stderr, and that of programs
it starts, to the journal (tam-stem session-owner.py). tam-pane logs:

- `main loop: one pass took N ms` at 250 ms or more;
- `output X: frame took N ms to draw and commit` at 100 ms or more;
- `output X: frame reached the screen N ms after commit` (or
  `discarded`) at 250 ms or more;
- `output X: frame commit failed`, at most every 10 s per output.

tam-last logs `waited N ms for frame done from the compositor` and
`had no free buffer for N ms` at 1 s or more, counting only time its
window was on an output.

Correction, 2026-12-25: tam-last 0.3.12 to 0.3.26 could never log these.
It did not bind the outputs, so it never learned that its window was on
one. Their absence from an older journal shows nothing. tam-last 0.3.27
logs them (tried with a frozen headless tam-pane).

Next time: `journalctl -b --since <time> -t tam-pane`. Lines from
tam-last without tam-pane lines point at frame scheduling in the scene
(frame done never sent although frames run); tam-pane lines point at
the main loop, a slow commit or a page flip that did not complete.
