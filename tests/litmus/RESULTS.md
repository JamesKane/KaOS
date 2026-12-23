<!-- SPDX-License-Identifier: BSD-2-Clause -->
# The litmus tests on hardware

Spec: [LLD-01.3](../../docs/lld/01.3-barriers-and-cache.md) §8.2. Run by `tests/litmus/runner`, whose code is
made from the `.litmus` files; `litmus.qtest` on QEMU. A forbidden outcome that is seen is a failure. An
allowed one that is not seen says only that this hart does not reorder that way: herd7 is what
shows the fences to be right and needed (`check-litmus`).

## QEMU 11.1.3, TCG, on an AMD Ryzen 7 9700X, 2026-12-22

10^7 runs of each test on every pair of harts at once: 2.0·10^7 on `virt-plic-4`, 4.0·10^7 on
`virt-aia-8`. The host is x86 (TSO) and QEMU keeps its order, so a store may pass a later load and
nothing else is reordered.

| Test | Outcome | Seen, 4 harts | Seen, 8 harts |
|---|---|---|---|
| `MP+rel+acq` | forbidden | 0 | 0 |
| `SB+full` | forbidden | 0 | 0 |
| `LB+rel+acq` | forbidden | 0 | 0 |
| `R6` | forbidden | 0 | 0 |
| `CAS-claim` | forbidden | 0 | 0 |
| `MP+rel+po` | allowed | 0: not observable | 0 |
| `LB` | allowed | 0: not observable | 0 |
| `SB` | allowed | 1,135,870 | 2,546,541 |
| `R6-nofence` | allowed | 170 | 1,509 |

With every fence left out (the control), the forbidden outcomes of `SB+full` and `R6` are seen about
10^6 times each, and the test fails.

## Boards

Not yet: the K1 with D-11 (P2.k1), the K3 with D-83 (P4.k3).
