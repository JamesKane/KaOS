<!-- SPDX-License-Identifier: BSD-2-Clause -->
# S6, S8 and S9 in C++: quarantine, supplies and the stop of a domain

Specs: [LLD-02.6](../../../docs/lld/02.6-hardware-objects.md) §4.8, §4.9, §8.2 (H-1, H-2) and
[LLD-02.7](../../../docs/lld/02.7-debug.md) §4.11, §8 (S9's M3 to M5). Ports Athanor's `lib/stream`
and `lib/supply` to `lib/hwlife`; S9 runs on the kernel's own scheduler, threads and debug code
(`tests/model/dbg/dbg.cpp`).
Run: `ctest` in the host tree, `-R 'hw.quarantine|hw.supply|dbg.'`, or one case with
`model_quarantine [--bound k] <case>`. Host AMD Ryzen 7 9700X. Date: 2026-12-23.

## Verdict

**The designs hold in C++, but for one fault in LLD-02.6 §4.9, now corrected.** Every sound case
passes up to the preemption bound below, and every deliberate flaw is caught for its reason. The
unbounded runs of the sound cases are for a release candidate and **have not been made**.

**The fault.** A supply took its stop token when its end *began*. A lease that the end itself severs at
the deadline quarantines its streams after that, so their records were newer than the token, and
`DONE` never freed their frames. The token is now taken when the supply becomes `Clear`: the provider
cuts only after that. `hw.supply.flaw.stop-at-end` keeps the old rule and is caught ("a frame is lost
after DONE").

## Sound cases

| Case | Bound | States |
|---|---|---|
| `hw.quarantine` / `.sc` | 3 | 5,712 / 24,743 |
| `hw.quarantine.never`: the device does not stop | 3 | 997 |
| `hw.quarantine.anytime`: a stop at any time | 3 | 83,245 |
| `hw.quarantine.early-and-after`: a stop before the death and one after it | 3 | 1,382,280 |
| `hw.quarantine.two`: two proofs at once | 3 | 836,781 |
| `hw.quarantine.end-races` / `.sc`: the driver ends as it is killed | 3 | 14,612 / 24,407 |
| `hw.supply.two-enders` (S8 M1) | 3 | 118,897 |
| `hw.supply.deadline` (M1b) | 3 | 1,092,385 |
| `hw.supply.late-bind` (M1c) | 3 | 138,995 |
| `hw.supply.dependent` (M2) | 3 | 66,167 |
| `hw.supply.diamond` (M3) | 3 | 577,052 |
| `hw.supply.pinned` (M4) | 3 | 1,015 |
| `hw.supply.bind-races` (M5) | 3 | 3,987 |
| `hw.supply.cut-proves` / `.dies`: a cut as the proof of a stop | 3 | 1,795 / 29,995 |
| `dbg.domain-stop` (S9 M3) | 2 | 2,554,154 |
| `dbg.born-stopped` (S9 M4) | 2 | 720,051 |
| `dbg.debugger-dies` (S9 M5) | 2 | 105,354 |

`ctest`'s short tier runs the four largest cases of `hw.*` at bound 2. The counts are not Athanor's:
its steps are whole critical sections, these are single accesses, and the threads differ.

## Deliberate flaws

| Flaw | Caught as |
|---|---|
| `hw.quarantine.flaw.free-at-death`, `.stale-stop`, `.begun-ignored`, `.unacknowledged` | the device wrote to a frame that is another's |
| `hw.quarantine.flaw.taken-twice` | freed twice |
| `hw.quarantine.flaw.end-ignored` | the frames of a stream that its driver had ended are lost |
| `hw.supply.flaw.take-unwaited`, `.over-before-take` | a supply is over, and a lease of its is not Clear |
| `hw.supply.flaw.dependents-skipped`, `.dependent-unwaited` | a supply is over, and a dependent is not |
| the same with `.bus`, and `.severed-refused` | a load from a device whose supply is cut |
| `hw.supply.flaw.binds-ending` | a supply took a binding as it ended |
| `hw.supply.flaw.cut-pinned` | a foreign processor lost its supply |
| `hw.supply.flaw.token-late` | an end that is never over |
| `hw.supply.flaw.stop-at-end` | a frame is lost after `DONE` |
| `dbg.domain-stop.flaw.resume-alone` | a stopped thread runs |
| `dbg.born-stopped.flaw.stop-early` | a thread escaped its domain's stop |
| `dbg.debugger-dies.flaw.record-late` | a dead debugger's hold is left |

## Not here

- S9's M7 and M8 with F7 to F10, and F13: with the code they check, in `P2.stop` (D-137).
- The board legs of S6 and S8, on the K1: `P2.board`.

## Since `P2.hw`

The kernel's own leases, streams and supplies use this code (LLD-02.6 §5.10). `supply.hpp` gained
`forget` and `abandon`, for a supply or a lease that goes before the other; they have host tests
(`hwlife_test`, `hw_share_test`) and no model case. The table's counts are of the code before that. The cases
were run again at bound 3 after it, and all passed, as did the flaws.

`hw.lease-end.child` (`tests/model/hw/hw.cpp`): a lease ends as its child does. Bound 2, 476,321 states.
Its flaw `parent-first` is caught as a parent that is `Clear` before its child.
