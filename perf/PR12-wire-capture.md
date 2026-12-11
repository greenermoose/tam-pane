# PR12 — Native capture

Run `make bench-wire-capture` for sealed SHM and
`make bench-wire-capture CAPTURE_DRM=/dev/dri/renderD128` for linear
DMA-BUF. The GPU run recorded here used Mesa 26.2.5 on AMD Renoir.
The reference was wlroots 0.20.2 with libwayland 1.26.0.

Both servers receive ext-image-copy-capture requests over private Unix
connections and reuse 1280×720 XRGB8888 destinations. Each source update
changes either the full image or a 16×16 box. The benchmark checks a
changed pixel on every capture and compares the complete RGB image at
the end. The DMA-BUF run also synchronizes each destination for CPU
reading before checking it. Four rounds alternate server order, with
12 warmups and 80 measured captures per server in each round.

Server CPU includes request dispatch, source publication, capture, and
event flushing on the server thread. Read-safe latency starts before
the request flush and ends after the final client can read its image.
Source changes and the final full-image comparison are outside the
timed interval. Times are in µs, tam-pane / wlroots.

| Transport | Clients | Damage | Median server CPU | p95 read-safe latency |
| --- | ---: | --- | ---: | ---: |
| SHM | 1 | Full | 205.53 / 508.33 | 371.69 / 667.67 |
| SHM | 1 | 16×16 | 4.99 / 476.62 | 10.80 / 657.98 |
| SHM | 8 | Full | 1606.22 / 3915.89 | 2540.93 / 4714.02 |
| SHM | 8 | 16×16 | 28.95 / 3784.93 | 77.38 / 4500.91 |
| DMA-BUF | 1 | Full | 660.96 / 608.60 | 1651.36 / 1362.82 |
| DMA-BUF | 1 | 16×16 | 516.15 / 461.67 | 1045.34 / 932.88 |
| DMA-BUF | 8 | Full | 1104.04 / 5021.32 | 3572.51 / 7341.45 |
| DMA-BUF | 8 | 16×16 | 821.80 / 4095.28 | 1751.33 / 6349.27 |

The native SHM path spends less server CPU on all four workloads.
With eight GPU clients it uses 78–80% less server CPU. The
single-client GPU cases use 9–12% more server CPU and have higher
p95 latency. The prototype imports the destination for every copy.
These tests use a synthetic source and a headless reference output.
Live compositor rendering and physical presentation have their own
acceptance milestone.
