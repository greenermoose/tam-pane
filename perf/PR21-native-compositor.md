# PR21 — The native compositor at 0.8.29

2026-12-12. Compares the 0.8.29 Develop tree, which links no wlroots,
libwayland-server, Pixman or xkbcommon, with two earlier builds:

- **0.8.13** at `2c3b7e8`, the last build that composited through wlroots
  0.20.2 (the reference also used by [PR20](PR20-native-adapters.md));
- **0.8.28** at `2d8b9b6`, the previous Develop build.

All three were built with the same compiler and default optimization
and ran on one AMD Renoir GPU (radeonsi) while the graphical session was
running. 0.8.29 used libtam 0.29.1; the baselines kept the libtam they
were built with. Codex took a first set of measurements while the work
was in progress; Claude repeated every run on the final tree. The two
sets agree to within about 30 ms of CPU and 0.5 ms of latency.

## Isolated operations

`make bench-region`, `bench-wire-surface` and `bench-wire-seat`, three
runs each. Region figures are medians of 11 rounds of 150,000
operations, with the range over the three runs. Wire figures are the
median server time per event over 2,000 samples; the reference is
libwayland-server with wlroots 0.20.2.

| Operation | tam-pane 0.8.29 | Reference | Ratio |
| --- | ---: | ---: | ---: |
| Single-box damage union | 6.7 ns | Pixman 27.1–28.0 ns | 4.1× faster |
| Scene occlusion subtraction | 13.9–14.0 ns | Pixman 28.1–28.8 ns | 2.0× faster |
| Fragmented clip intersection (32 boxes) | 165.7–166.5 ns | Pixman 250.2–251.3 ns | 1.5× faster |
| Steady SHM commit | 335–339 ns | 1,039–1,057 ns | 3.1× faster |
| Synchronized child commit | 294–298 ns | 957–965 ns | 3.2× faster |
| Pointer motion | 120–124 ns | 289–294 ns | 2.4× faster |
| Motion, buttons and wheel | 293–296 ns | 905–938 ns | 3.1× faster |

The fragmented intersection was 473.5 ns, slower than Pixman, before
the dedicated band sweep ([region.md](../arch/region.md)). Every
measured isolated operation is now faster than the wlroots stack.

## Headless presentation

`tests/bench-headless-present.py` drives each compositor on one
1280×720 headless output at 60 Hz with a libwayland-client program: 30
warm-up and 300 measured frames, no discarded frames in any run. Builds
ran in the order 0.8.13, 0.8.28, 0.8.29, 0.8.29, 0.8.28, 0.8.13; the
table gives both runs. Latency is bound by the 16.7 ms refresh, so the
CPU column carries the result. CPU counts 10 ms process ticks over 330
frames and includes client setup.

**Small window** (64×64, full damage each frame, default workload):

| Build | SHM median / p95 (ms) | CPU (ms) | Child median / p95 (ms) | CPU (ms) |
| --- | --- | --- | --- | --- |
| 0.8.13 | 16.24 / 16.40, 16.25 / 16.40 | 140, 140 | 16.24 / 16.61, 16.23 / 16.37 | 130, 130 |
| 0.8.28 | 16.34 / 16.64, 16.39 / 16.66 | 140, 140 | 16.34 / 16.66, 15.91 / 16.67 | 120, 140 |
| 0.8.29 | 15.89 / 16.71, 16.35 / 16.67 | 150, 140 | 16.35 / 16.68, 16.33 / 16.66 | 140, 140 |

At this size all three builds are equal within one or two ticks.

**Small update in a large window** (`TP_BENCH_PATCH=1`: 1264×704 window,
64×32 damaged area each frame):

| Build | SHM median / p95 (ms) | CPU (ms) | Child median / p95 (ms) | CPU (ms) |
| --- | --- | --- | --- | --- |
| 0.8.13 | 16.37 / 16.65, 16.28 / 16.61 | 300, 290 | 16.37 / 16.72, 16.36 / 16.67 | 300, 290 |
| 0.8.28 | 16.03 / 16.81, 16.06 / 16.74 | 790, 800 | 15.96 / 16.83, 16.14 / 16.66 | 810, 780 |
| 0.8.29 | 15.78 / 16.77, 15.79 / 16.94 | 190, 200 | 15.81 / 16.86, 15.82 / 16.85 | 190, 180 |

This is the common desktop case: a cursor blink, a typed character, a
progress bar. 0.8.29 uses about 35% less compositor CPU than wlroots and
75% less than 0.8.28. Reusing the compositor's SHM storage and uploading
only the damaged rows made the difference. Median latency is 0.5 ms
lower than 0.8.13; p95 is 0.1–0.3 ms higher, within the 1 ms budget.

**Full repaint of a large window** (`TP_BENCH_LARGE=1`: 1264×704 window,
fully damaged each frame):

| Build | SHM median / p95 (ms) | CPU (ms) | Child median / p95 (ms) | CPU (ms) |
| --- | --- | --- | --- | --- |
| 0.8.13 | 15.67 / 15.92, 15.79 / 16.22 | 280, 290 | 15.70 / 15.92, 15.78 / 16.19 | 270, 300 |
| 0.8.28 | 15.43 / 16.19, 15.45 / 16.34 | 790, 770 | 15.44 / 16.35, 15.45 / 16.49 | 770, 740 |
| 0.8.29 | 15.68 / 16.21, 15.75 / 16.25 | 600, 570 | 15.66 / 16.13, 15.70 / 16.19 | 550, 570 |

**wlroots remains faster here.** 0.8.29 cuts 0.8.28's cost by about a
quarter but still uses about twice the CPU of 0.8.13 for full-window
SHM repaints (video, scrolling, animations in software-rendered
programs). tam-pane copies each commit into compositor storage and then
uploads it to the texture; wlroots uploads directly from the client's
mapping and releases the buffer afterwards. Uploading at commit time is
the planned fix for 0.8.30. GPU (DMA-BUF) clients are not affected: they
skip both copies.

## Not measured

Hardware page flips, multi-output composition, capture under load and
idle power were not measured headlessly. They are part of Fred's
hardware acceptance of 0.8.29.
