# PR14 — Native region algebra

- **Date** 2026-12-11
- **Builds** tam-pane 0.8.13 with `-O2` and Pixman 0.46.4, the region
  implementation used by wlroots 0.20.2.
- **Method** `make bench-region` checks exact result boxes and compares
  wall time per operation over 11 rounds of 150,000 operations each.
  It warms both implementations and alternates timing order.

| Workload | tam-pane median [range], ns/op | Pixman median [range], ns/op |
| --- | ---: | ---: |
| Overlapping single-box damage union | 7.0 [6.9–7.5] | 27.1 [27.1–27.8] |
| Two-box scene occlusion subtraction | 13.6 [13.5–13.8] | 28.0 [28.0–29.9] |
| Fragmented intersection, 32 boxes per operand | 475.4 [471.9–512.8] | 250.2 [247.8–260.4] |

The single-box union and two-box subtraction take dedicated paths.
The fragmented case exercises the general band sweep and result
assembly. These timings cover region operations in isolation. Desktop
frame time and GPU behavior require separate measurements.
