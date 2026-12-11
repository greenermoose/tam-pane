# PR16 — Headless presentation after backend dispatch moved to tam_loop

- **Date** 2026-12-11
- **Builds** tam-pane 0.8.13 at `2c3b7e8` and the backend dispatch
  changes in this commit. Both use wlroots 0.20.2, the same installed
  libtam archives, and the default optimized flags.
- **Method** Build the baseline in a separate source directory. In this
  checkout run `make build/tam-pane build/tests/bench_present`, then
  `python3 tests/bench-headless-present.py /path/to/baseline build/tam-pane`.

One 1280×720 headless output served a client that alternated pixels in
a reused 64×64 SHM buffer. It waited for feedback and buffer release
before the next commit. The second workload commits the buffer on a
synchronized child and applies it with a parent commit. Each workload
warms up for 30 frames and measures 300. Compositor CPU comes from
Linux process ticks over all 330 frames plus client setup.

| Workload | Baseline median / p95 | Backend dispatch median / p95 | Baseline / backend dispatch CPU per frame |
| --- | ---: | ---: | ---: |
| SHM | 16.324 / 16.620 ms | 15.902 / 16.806 ms | 0.45 / 0.45 ms |
| Synchronized child | 16.320 / 16.674 ms | 15.822 / 16.812 ms | 0.45 / 0.48 ms |

Both builds completed all frames. These are single runs, paced by
the headless timer. The CPU difference for the child workload is one
process tick. The public Wayland server was still the wlroots path in
both builds.

## Native protocol and region comparisons

`make bench-wire-surface bench-wire-seat bench-region` reran the isolated
comparisons from PR15 while verifying this work. Each wire workload
uses 2,000 samples.

| Workload | Native / wlroots median server time | Native / wlroots p95 batch latency |
| --- | ---: | ---: |
| SHM commits | 353.5 / 1103.6 ns | 35.24 / 62.23 µs |
| Synchronized child commits | 311.6 / 1008.6 ns | 37.06 / 68.03 µs |
| Pointer motion | 131.8 / 303.4 ns | 21.56 / 28.64 µs |
| Pointer motion, buttons, and wheel | 298.4 / 921.4 ns | 74.67 / 95.80 µs |

| Workload | Native median [range] | Pixman median [range] |
| --- | ---: | ---: |
| Single-box damage union | 7.4 [7.1–8.7] ns | 30.4 [28.3–31.9] ns |
| Scene occlusion subtraction | 14.2 [13.7–16.7] ns | 30.0 [29.3–31.7] ns |
| Fragmented clip intersection | 477.9 [473.5–504.0] ns | 253.8 [251.5–267.2] ns |

Region results use 11 rounds of 150,000 operations. The headless
comparison needs another run once the public socket uses the native
server.
