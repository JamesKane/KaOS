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
release is not showable (load buffering; GenMC shows it, `tests/genmc`, `pins FLAW=1`); one slot, no table or slot generation, at most two
deaths and three threads; rules 4 and 5 are not enforced by a debug check; the locked version
holds its lock across no step; pruning by state hash is sound up to collision.

# The scenarios on the kernel's code (M4.models)

Spec: [LLD-02.3](../../../docs/lld/02.3-objects-and-handles.md) §8.2 (O-1 to O-8) and §5.6;
LLD-02.8 §8.2 (`obj.handle-table`). Source: `objects.cpp`, executable `model_objects`.
Unlike S2 above, these run `kernel.hpp` and `handle_table.hpp` themselves, at the production
layout, with handles in a real table. Same toolchain and host, 2026-12-21, plain build.

## Verdict

**Every scenario passes, and every deliberate flaw is caught for its reason.** The kernel's
paths are much longer than the spike's: an owner's close and create are 56 steps. So the
pass cases that do not end unbounded in seconds carry a preemption bound that keeps each under
15 s (LLD-02.3 §5.6). Within those bounds the searches are exhaustive. Deeper bounds were
measured and dropped: `obj.o1` at 4 (16 M states, 59 s plain, 460 s under ASan), `obj.o6` at
3 (75 M states, 273 s plain, 480 s under ASan), the handle table at 4 (13 M states, 48 s). None
found anything bound 2 does not, and every flaw is caught at bound 2.

## Sound models

| Case | Threads | Bound | Result | States | Seconds |
|---|---|---|---|---|---|
| `obj.o1` | owner (close with DESTROY, create), reader (2 steps), waiter | 3 | pass | 2,092,112 | 7.0 |
| `obj.o2` | two deaths and reuses; the reader tries generations 1 to 3 | 3 | pass | 867,117 | 2.4 |
| `obj.o3.retire` | death into the maximum generation (2) | none | pass | 262,766 | 1.2 |
| `obj.o3.overflow` | two pinners at the limit and an observer | none | pass | 90 | 0.0 |
| `obj.o4.weak` | O-1 without the waiter, weak | none | pass | 3,924 | 0.0 |
| `obj.o4.weak.reader-of-reused` | the reader pins B | none | pass | 4,033 | 0.0 |
| `obj.o5` / `.weak` | last reference against add_ref | none | pass | 78,059 / 1,647 | 0.2 / 0.0 |
| `obj.o6` | three destroyers, two reuses, a late destroyer | 2 | pass | 4,227,530 | 14.2 |
| `obj.o7` / `.weak` | close and reinstall against lookups by both handles | 4 / none | pass | 168,279 / 8,079 | 0.6 / 0.1 |
| `obj.o8` | a close of a handle to a dead incarnation | 4 | pass | 405,246 | 1.2 |
| `obj.o10` / `.weak` | a teardown of three steps: the requester helps while the reclaim thread runs | 3 / none | pass | 765,942 / 106,853 | 3.3 / 1.3 |
| `obj.handle-table` / `.weak` | close and reinstall, cap_copy, lookup | 3 / 3 | pass | 1,368,731 / 1,584,823 | 4.6 / 10.3 |
| `obj.o4.gap.relaxed-unpin-release` | **known gap**, as `s2.gap` | none | passes | 3,924 | 0.0 |

## Deliberate flaws (bound 2; each must fail for its reason)

| Flaw | Case | Caught as | States |
|---|---|---|---|
| `try_pin` checks, then counts | `obj.o1.flaw.check-then-count` | a pinned object scrubbed | 21,547 |
| destroy frees at once | `obj.o1.flaw.free-ignoring-pins` | a pinned object scrubbed | 50,861 |
| waiters drained by part 1 | `obj.o1.flaw.drain-in-part1` | stranded waiter | 58,488 |
| last unpin skips part 2 | `obj.o1.flaw.skip-part2-on-last-unpin` | slot leaked, owner stranded | 24 |
| scrub in part 1 | `obj.o1.flaw.scrub-in-part1` | a pinned object scrubbed | 4,916 |
| step resumes by slot index | `obj.o1.flaw.resume-by-index` | acted on the next occupant | 58 |
| plain claim flag | `obj.o2.flaw.plain-claim-flag` | a pinned object scrubbed | 681 |
| claim by equality | `obj.o2.flaw.equality-claim` | a pinned object scrubbed | 14,015 |
| D8: wraps at max | `obj.o3.retire.flaw.never-retire` | freed for reuse | 38 |
| D8: no pin guard | `obj.o3.overflow.flaw.no-pin-guard` | granted above the limit | 6 |
| D8: short headroom (limit `0xFFFE`) | `obj.o3.overflow.flaw.short-headroom` | a carry set the dead mark | 22 |
| `create` relaxed | `obj.o4.weak.flaw.relaxed-create` | use after free | 63 |
| pin relaxed | `obj.o4.weak.flaw.relaxed-pin-acquire` | use after free | 63 |
| `add_ref` revives | `obj.o5.flaw.add-ref-revives` | the death not after B's reference | 486 |
| `release_ref` relaxed | `obj.o5.weak.flaw.release-ref-relaxed` | the same | 1,217 |
| no `kill_claim` | `obj.o6.flaw.no-kill-claim` | one incarnation ended twice | 31 |
| `kill_claim` by equality | `obj.o6.flaw.equality-kill-claim` | 3 deaths, not 2 (the late destroyer ended C) | 143 |
| claim after the state add | `obj.o6.flaw.kill-claim-after-add` | the generation moved twice for one death | 32 |
| lookup without the re-read | `obj.o7.flaw.lookup-no-reread` | the old handle pinned the new object | 1,835 |
| install publishes `w0` first | `obj.o7.flaw.install-w0-first` | the new handle read the slot torn | 249 |
| no acquire in lookup | `obj.o7.weak.flaw.no-reader-acquire` | the new handle pinned the old object | 63 |
| close releases without a pin | `obj.o8.flaw.close-releases-unpinned` | Y's count touched | 1,098 |
| the helper leaves the object queued | `obj.o10.flaw.help-leaves-queued` | two at one teardown | 107 |
| a torn object pushed twice | `obj.o10.flaw.pushed-twice` | two at one teardown | 146 |
| close keeps the slot generation | `obj.handle-table.flaw.close-keeps-generation` | the stale handle resolved to the new object | 75 |

## Not covered

O-9 is on the kernel's endpoints (`tests/model/ipc`); O-11 to O-13 (reaping) are M11.models. One kind, no counted
right and no domain owner: `side_add`, `cap_attenuate` and `charge` are
not exercised here. `pins_test` covers them on the host. As in S2, load buffering is not
modelled, and pruning by state hash is sound up to collision.
