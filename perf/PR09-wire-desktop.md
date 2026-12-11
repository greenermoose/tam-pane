# PR09 — Native desktop shell update cost

- **Date** 2026-12-10
- **Builds** tam-pane 0.8.8 with `-O2`, wlroots 0.20.2, libwayland 1.26.0
- **Reproduce** `make bench-wire-desktop`

One application sends a title change over xdg-shell while the host
toggles window activation and switches between two tags. Each bar
subscribes to both window protocols and ext-workspace. Both servers
publish the same final title, activation state, and active tag. The
benchmark verifies those values on every bar after dispatch.

Ten rounds alternate server order. Each round warms up with 32 changes
and times 200 more. Server CPU covers the host updates and the loop
dispatch and flush. Client latency runs from the title request to
dispatch on the last bar.

| Bars | Server | Median server CPU | p95 client latency |
| ---: | --- | ---: | ---: |
| 1 | wlroots | 5.00 µs | 11.24 µs |
| 1 | tam-pane | 3.76 µs | 9.24 µs |
| 32 | wlroots | 57.54 µs | 190.94 µs |
| 32 | tam-pane | 45.70 µs | 174.55 µs |

Median server CPU fell 25% with one bar and 21% with 32. The p95 client
latency fell 18% and 9%, respectively. This measures protocol work over
socket pairs. Desktop frame measurements follow the native cutover.
