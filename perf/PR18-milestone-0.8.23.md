# PR18 — Headless presentation on the native public display

**Date** 2026-12-11

Compared 0.8.13 at `2c3b7e8` and the 0.8.23 Develop build in this
commit. Both used wlroots 0.20.2, identical installed libtam archives,
and the default optimized build flags.

Ran `tests/bench-headless-present.py` in baseline, candidate, candidate,
baseline order. The driver discovers the advertised display. The same
client completes the initial map and size negotiation on both builds
before using the [PR16 workloads](PR16-backend-dispatch.md). Each run
completed 30 warm-up and 300 measured frames per workload without
discarded feedback, on one 1280×720 headless output.

| Build and run | SHM median / p95 (ms) | SHM CPU (ms) | Synchronized child median / p95 (ms) | Child CPU (ms) |
| --- | ---: | ---: | ---: | ---: |
| 0.8.13 first | 16.314 / 16.603 | 150 | 16.322 / 16.592 | 160 |
| 0.8.23 first | 15.808 / 16.704 | 150 | 16.320 / 16.700 | 140 |
| 0.8.23 second | 16.326 / 16.640 | 130 | 15.746 / 16.669 | 150 |
| 0.8.13 second | 16.314 / 16.629 | 150 | 16.358 / 16.609 | 160 |

CPU is compositor process time across the 330 frames and client setup,
measured in 10 ms ticks. Mean run p95 increased by 0.056 ms for SHM and
0.084 ms for the synchronized child. Mean run median and CPU decreased
for both. The comparison passed the 1 ms median/p95 and two-tick CPU
limits. The headless backend paces frames with a timer.

The first cutover build exceeded the CPU budget while rebuilding
textures on every SHM attachment. The measured build updates a compatible
cached texture from its retained SHM pixels.
