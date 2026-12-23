<!-- SPDX-License-Identifier: BSD-2-Clause -->
# S1 in C++: the ring under the checker

Spec: [LLD-02.8](../../../docs/lld/02.8-model-checker.md) §8.1 (litmus), §8.2 (`s1.*`).
Ports Athanor's `spikes/s1-ring` (its `RESULTS.md`, 2026-12-15) to `lib/ring` and `lib/check`.
Run: `ctest --preset host-test` (the short tier: each sound case's `.smoke` at preemption
bound 2, and every flaw; about 1 s) and `ctest --preset host-model-full` (each sound case
unbounded; the counts below), or one case with `build/host-test/model_s1 [--bound k] <case>`. Toolchain: clang 23.1.6 (Fedora), host AMD Ryzen 7 9700X.
Date: 2026-12-21.

## Verdict

**S1's software leg reproduces in C++, state for state.** Every litmus control behaves as
§8.1 requires; every `s1` model passes with Athanor's exact state count; every deliberate break
is caught, for the same reason, after the same number of executions. Under AddressSanitizer
and UBSan (`ctest --preset host-asan`) every case gives the same result and the same counts. The hardware leg (Athanor 02 §9) is not
part of this run and stays open, as in Athanor.

## Step 1: the checker's own controls (litmus, §8.1): 24 of 24

"Found" is the checker reporting the weak outcome (the case exits `FAIL`, as required);
"not found" is a clean pass.

| Test | Required | Got | States |
|---|---|---|---|
| `mp.relaxed` | found | found | 6 |
| `mp.release-relaxed-read` | found | found | 6 |
| `mp.release-acquire` | not found | not found | 8 |
| `mp.relax-releases`, `mp.relax-acquires` | found | found | 6, 6 |
| `sb.no-fences` | found | found | 6 |
| `sb.fences` | not found | not found | 25 |
| `sb.drop-fence-t0`, `sb.drop-fence-t1` | found | found | 8, 8 |
| `co.rr`, `co.wr`, `co.rw`, `co.ww` | not found | not found | 19, 9, 9, 3 |
| `rmw.atomic`, `rmw.fetch-max` | not found | not found | 5, 5 |
| `rmw.release-sequence` | not found | not found | 22 |
| `iriw.acquire` | found (C++ allows it; RVWMO does not) | found | 15 |
| `iriw.fences` | not found | not found | 179 |
| `lb.known-gap` | unreachable: a known gap | unreachable | 13 |
| `r1.writer-rule` | violation | violation | 2 |
| `plain.race` | race reported | race reported | 4 |
| `plain.release-acquire` | no violation | no violation | 8 |
| `wait.stranded` | stranded | stranded | 1 |
| `wait.deadline-rescue` | pass | pass | 2 |

Athanor ran 10 of these; the other 14 (coherence beyond CoRR, the RMWs, IRIW, plain regions,
the wait controls) are LLD-02.8's additions.

## Step 2: the ring

| Case | Model | Result | States | Athanor |
|---|---|---|---|---|
| `s1.full-1slot` | 1 slot, 2 entries, both directions of sleep, no deadline | pass | 7,900 | 7,900 |
| `s1.consumer-only-4slot` | 4 slots, 2 entries, only the consumer sleeps | pass | 3,412 | 3,412 |
| `s1.batch-2slot` | 2 slots, one publish of 2 crossing a threshold | pass | 286 | 286 |
| `s1.wide-16byte` | 16-byte `(seq, ~seq)` slots | pass | 8,812 | 8,812 |
| `s1.wide-16byte-plain` | the same, slots as a plain region (races reported) | pass | 8,812 | new |
| `s1.r7-deadline` | wait for k=2, 3 entries, timed | pass | 8,633 | 8,633 |
| `s1.r7-no-deadline.control` | the same untimed: must fail `stranded` | fails, stranded | 298 | 298 |
| `s1.early-timeouts` | `s1.full-1slot` with a timeout able to fire at any step | pass | 36,329 | new |
| `s1.hostile` | a peer writing a bad cursor: the ring closes (R.8) | pass | n/a | pass |

Deliberate breaks (each must fail, and is asserted to fail for its reason). Executions to the
first failure, as Athanor reports them:

| Break | Model | Caught as | Executions | Athanor |
|---|---|---|---|---|
| no producer fence | 1-slot / consumer-only | stranded | 3 / 5 | 3 / 5 |
| no consumer fence | 1-slot / consumer-only | stranded | 49 / 183 | 49 / 183 |
| no re-check after storing the threshold | 1-slot / consumer-only | stranded | 2 / 6 | 2 / 6 |
| relaxed publish | 1-slot | stale or torn slot | 2 | 2 |
| relaxed cursor load | 1-slot | stale or torn slot | 2 | 2 |
| relaxed publish, relaxed cursor load | 16-byte plain | data race on the slot | 1, 1 | new |
| the `tail - head > count` check removed | hostile | the producer does not close | 1 | new |

## New coverage against Athanor

- **Early timeouts** (`s1.early-timeouts`): Athanor's item 4 of "Not covered". A timeout may fire
  at any step, not only when nothing else can move. The ring passes, 36,329 states. Athanor's
  35,245-state experiment was run without the barrier fix, so the two counts do not compare.
- **Slots as a plain region** (`s1.wide-16byte-plain`): Athanor's item 3. A missing order now
  shows as a reported data race, not only as a wrong payload.
- **The hostile-peer bound as a flaw** (`s1.hostile.flaw.no-bound-check`).

## Not covered

1. **Load buffering**, as in Athanor: `s1.gap.relaxed-head-release` (7,897 states) and
   `s1.gap.relaxed-head-acquire` (9,122) still pass with `head`'s release or acquire relaxed.
   They flip if the model grows load buffering. GenMC shows that both are needed (`tests/genmc`,
   `ring FLAW=1` and `FLAW=2`; LLD-02.8 §4.9).
2. **The hardware leg** of Athanor 02 §9 (threshold line against a shared one): not rerun.
3. Small rings only (1 to 4 slots, 2 or 3 entries, one producer, one consumer); fences dropped
   per thread, not per call site.

## The checker's own tests (§8.3)

`lib/check/tests`, label `check-unit`, in both presets: the fiber switch (a round trip; MXCSR
and the x87 control word kept per context, a new fiber starting from the defaults; 22,500
dropped runs growing the resident set by at most 1 MB under ASan), the visited set against
`std::unordered_set` through 1.5M operations and five growths, replay of a planted failure (as a
final state and as an `expect` violation) giving the same failure and trace, and two runs of
`s1.full-1slot` giving identical counts. Each fiber test was checked against a planted break:
without `Fiber::abandon()` the drop test sees 879 MB of growth; without the MXCSR save the
floating-point test fails.

## Findings

- **ASan fake stacks of dropped runs** (`c68f95b`): the checker drops thousands of runs mid-way,
  and each leaked its fiber's ASan fake stack (one S2 case reached 10 GB; parallel runs exhausted
  the host's memory). Fixed in `lib/check/src/fiber.cpp`; model tests now also run under a
  memory cap (`cmake/KaosModel.cmake`).
- **The checker's current pointer** had to be set for the whole check, not only while a fiber
  runs: `co.rw`'s final check calls `peek()` from outside any fiber. Athanor does the same.
