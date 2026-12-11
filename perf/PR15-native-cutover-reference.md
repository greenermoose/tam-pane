# PR15 — Reference measurements during the native cutover

- **Date** 2026-12-11
- **Builds** tam-pane 0.8.13 with the initial 0.8.14 changes, wlroots
  0.20.2, and Pixman 0.46.4. Optimized builds.
- **Method** `make bench-wire-surface bench-wire-seat bench-region`.

| Workload | Native median server ns/op | Reference median server ns/op | Native / reference p95 batch µs |
| --- | ---: | ---: | ---: |
| SHM commits | 340.3 | 1041.9 | 38.69 / 63.60 |
| Synchronized child commits | 298.6 | 951.5 | 40.51 / 68.89 |
| Pointer motion | 123.3 | 289.3 | 20.37 / 31.47 |
| Pointer motion, buttons, and wheel | 288.7 | 910.5 | 76.33 / 96.92 |

Each wire workload uses 2,000 samples with wlroots as the reference.

| Region workload | Native median [range] ns/op | Pixman median [range] ns/op |
| --- | ---: | ---: |
| Single-box damage union | 6.9 [6.9–7.0] | 27.1 [27.1–29.0] |
| Scene occlusion subtraction | 13.6 [13.5–13.9] | 28.0 [28.0–28.6] |
| Fragmented clip intersection | 474.9 [473.6–517.4] | 250.8 [248.8–252.8] |

Each region benchmark uses 11 rounds of 150,000 operations. These
measurements cover protocol dispatch and region algebra in isolation.
The headless frame comparison against the 0.8.13 compositor awaits the
live cutover.
