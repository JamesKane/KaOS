<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Times on QEMU

What the `INFO` lines of the QEMU tests said, for trends (HLD-12 §4.11). TCG translates; it judges
no budget. The budgets are the board's, in `tests/board/RESULTS.md` when there is one.

## Round trips between two domains: `trips.qtest` (M7.timing, 2026-12-22)

Debug kernel (`-O1`, checks on), QEMU `virt` with TCG, one test at a time or two. Median of 8 runs in
ns, each of 10 000 trips (100 000 calls for `null_syscall`, 1 000 trips for `8w3c`). `cross_core` is
the control's kernel, which ignores `Sync`.

| Name | Target on a board | virt-plic-1 | virt-plic-4 | virt-aia-8 | virt-sv48-4 |
|---|---|---|---|---|---|
| `null_syscall` | 150 | 1 075 | 1 025 | 1 045 | 1 053 |
| `ipc_rt_same_core` | 2 000 | 26 149 | 27 260 | 27 623 | 30 783 |
| `ipc_rt_same_core_8w3c` | — | 33 165 | 40 905 | 33 509 | 38 953 |
| `ipc_rt_cross_core` | 2 000 | — | 21 801 | 21 950 | 21 643 |
| `ipc_rt_cross_core_8w3c` | — | — | 26 434 | 27 222 | 27 466 |

A trip on one core is two entries and two switches on all four, exactly. Across two cores it is two
entries and no switch, and here the faster. Likely why: a change of `satp` flushes TCG's whole TLB, which a
switch pays for twice, while an IPI between two host threads is cheap. A board has neither.
