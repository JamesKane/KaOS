<!-- SPDX-License-Identifier: BSD-2-Clause -->
# S2 in C++: pins and the two-part destroy under the checker

Spec: [LLD-02.8](../../../docs/lld/02.8-model-checker.md) §8.2 (`s2.*`).
Ports Athanor's `spikes/s2-pins` (its `RESULTS.md`, 2026-12-15 and 2026-12-17) to `lib/object`.
Run: `ctest --preset host-test` (the short tier: each sound case's `.smoke` at preemption
bound 2, and every flaw but `s2.counted.flaw.free-ignoring-pins`) and
`ctest --preset host-model-full` (each sound case unbounded, and that flaw; the counts below;
about 11 s).
Toolchain: clang 23.1.6 (Fedora), host AMD Ryzen 7 9700X. Date: 2026-12-21.

## Verdict

**S2 reproduces in C++, state for state.** Both `try_pin` versions pass with Athanor's exact
state counts, every deliberate flaw is caught for its reason after the same number of states,
and both of Athanor's findings (the ABA of the untagged claim, the equality claim's second
death) are caught again as regression flaws. Under AddressSanitizer and UBSan every short case
gives the same result and counts, and the three full cases pass (`host-asan-model-full`, about
4 minutes; their counts were not compared). The whole S2 set takes about 11 s, where Athanor's took
about 10 minutes.

[KaOS] Generations start at 1 (LLD-02.3 §3.1), so A, B and C are generations 1, 2 and 3 and
the tickets are Athanor's plus one. Nothing else in the model differs.

## Sound models

| Case | Model | Result | States | Athanor |
|---|---|---|---|---|
| `s2.counted` | counted (reference), owner, reader, waiter | pass | 2,780,833 | 2,780,833 |
| `s2.locked` | one object lock | pass | 62,135 | 62,135 |
| `s2.two-deaths` | a second death and reuse, counted | pass | 6,547,736 | 6,547,736 |
| `s2.two-deaths.locked` | the same, locked | pass | 1,786 | 1,786 |
| `s2.d8-retire.counted` / `.locked` | a slot at its maximum generation is retired | pass | 42,246 / 5,974 | 42,246 / 5,974 |
| `s2.d8-overflow` | a 2-bit pin field at its limit | pass | 90 | 90 |
| `s2.scrub` | the scrub runs in part 2, after the last pin | pass | 854 | new |

Peak memory (plain build): `s2.counted` 100 MB in 2.2 s, `s2.two-deaths` 390 MB in 5.2 s.

## Deliberate flaws (each must fail, asserted for its reason)

| Flaw | Case(s) | Caught as | States | Athanor |
|---|---|---|---|---|
| `try_pin` checks, then counts | `s2.counted.flaw.check-then-count` | pinned generation reads another occupant | 923 | 923 |
| destroy frees at once, ignoring pins | `…counted.flaw.free-ignoring-pins` / `…locked…` | the same | 2,249,894 / 806 | 2.25M / 806 |
| pins not counted under the lock | `s2.locked.flaw.uncounted-pins` | the same | 805 | 805 |
| wait queue drained by part 1 | `…counted.flaw.drain-in-part1` / `…locked…` | stranded waiter | 1,140,794 / 2,160 | 1.14M / 2,160 |
| last unpin of a dead object skips part 2 | `s2.counted.flaw.skip-part2-on-last-unpin` | slot leaked, owner stranded | 192,399 | 192,399 |
| step resumes by slot index (rule 3) | `…counted.flaw.resume-by-index` / `…locked…` | acted on the next occupant | 13 / 20 | 13 / 20 (see below) |
| the first design's plain claim flag | `s2.counted.flaw.plain-claim-flag` | the new object's contents destroyed | 2,476 | 2,476 |
| the same, two deaths | `s2.two-deaths.flaw.plain-claim-flag` | use after free | 301 | new |
| claim by equality, not maximum | `s2.two-deaths.flaw.equality-claim` | use after free | 144,605 | 144,605 |
| D8: wraps at max | `s2.d8-retire.flaw.never-retire` | freed for reuse | 17 | 17 |
| D8: no pin guard | `s2.d8-overflow.flaw.no-pin-guard` | granted above the limit | 6 | 6 |
| D8: short headroom | `s2.d8-overflow.flaw.short-headroom` | a carry set the dead mark | 22 | 22 |
| scrub in part 1 | `s2.scrub.flaw.scrub-in-part1` | data already poisoned | 821 | new |

**Resume by index.** Athanor's `RESULTS.md` gives 16 / 24 states. Athanor's current Swift code
(`swift test -c release --filter flawResumeByIndex`, run 2026-12-21) gives 13 / 20, as this port
does: the table there predates a later change to its `lib/object`. Not a divergence.

## Weak models (Q14: the orders the code names)

| Case | Result | States | Athanor |
|---|---|---|---|
| `s2.weak.reader-of-reused` | pass | 265 | 265 |
| `s2.weak.counted` | pass | 10,327 | 10,327 |
| `s2.weak.locked` | pass | 4,814 | 4,814 |
| `s2.weak.two-deaths` | pass | 4,485 | 4,485 |
| `s2.weak.flaw.relaxed-create` | caught (use after free) | 18 | caught |
| `s2.weak.flaw.relaxed-pin-acquire` | caught (use after free) | 18 | caught |
| `s2.gap.relaxed-unpin-release` | passes: **known gap** (load buffering) | 257 | passes |

## Not covered

Athanor's list stands unchanged: the main models are sequentially consistent and `unpin`'s
release is not showable (load buffering); one slot, no table or slot generation, at most two
deaths and three threads; rules 4 and 5 are not enforced by a debug check; the locked version
holds its lock across no step; pruning by state hash is sound up to collision.
