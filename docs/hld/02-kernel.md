<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-02 — Kernel

> **Status:** Accepted (2026-12-21); libsys-host per LLD-12.2 since 2026-12-22; S8's board leg
> is in P3 since 2026-12-23 (LLD-05.1).
> **Implements:** G-2, G-3, G-7, KD-1, KD-3, KD-5, KD-7,
> KD-16. **Depends on:** [00-charter](../00-charter.md), [01-architecture](../01-architecture.md),
> [HLD-01](01-boot-and-platform.md), Athanor draft 4 (all files; cited `Ath-NN §n`).
> **Detailed by:** the LLDs in §9.

## 1. Scope

**In:** what KaOS takes from Athanor, phase by phase; every departure from Athanor and its
reason; the RV64 binding of the ABI; the memory orders on RVWMO; the C++ structure of the
kernel and its shared libraries; which Athanor spikes are re-run and how; how BeOS's Kernel
Kit maps onto the kernel; the kernel's P1 milestones.

**Out:** RV64 mechanics below Crucible ([HLD-01](01-boot-and-platform.md)); the Kernel Kit
library itself, ports and semaphores ([HLD-04](04-messaging.md), [HLD-11](11-api-and-kits.md));
who holds which authority ([HLD-03](03-system-services.md)); drivers and bus managers
([HLD-05](05-drivers.md)). Athanor's text is not repeated: where this HLD is silent, Athanor
draft 4 holds (C-1).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-02.1 | The kernel implements Athanor draft 4's objects, calls and invariants, except where §4.3 records a departure | KD-1, C-1 |
| R-02.2 | Athanor's invariants (Ath-01 §7, 03 §7, 04 §10, 05 §9, 06 §8, 07 §10, 10 §7) each have a test or a model check, or are listed as not yet kept | G-3 |
| R-02.3 | The core is portable C++ that names no architecture and runs in host tests (`K.5`, `K.46`) | KD-5, G-7 |
| R-02.4 | No kernel heap; all objects in boot-sized arenas or frames charged to a domain (`K.1`, `K.40`) | G-3 |
| R-02.5 | No kernel step exceeds `K` units; no lock is held across a step or a block (`K.7`, `K.47`) | G-3, G-4 |
| R-02.6 | The libraries shared with host tests (object, ring, memory, supply, stream, debug) are compiled unchanged into the kernel | G-7 |
| R-02.7 | The ABI is one C header set, `kaos/abi/`, the authority on numbers, kinds, rights, statuses, layouts; at most 64 calls, none reused (Athanor D10) | KD-3 |
| R-02.8 | Everything the Kernel Kit needs is either a kernel call or provably buildable in libroot from calls (§4.8) | G-1 |
| R-02.9 | A debug and a release build from one source (Athanor D14) | G-7 |

## 3. BeOS, and what changes

The BeOS kernel was monolithic: drivers, file systems, the VFS and (after BONE) networking
ran in it. It exported **teams, threads, areas, ports, semaphores and images**, each named by
a global 32-bit id any program could use, and offered no protection between teams beyond
separate address spaces. Scheduling was by 120 fixed priorities with real-time levels at the
top. A kernel debugger ran on the serial port.

| BeOS kernel | KaOS kernel | Charter §5.3 rule |
|---|---|---|
| Global ids for teams, threads, areas, ports, sems | Per-domain capability handles; ids in the Kernel Kit are local names | 1 |
| Kernel ports: queued messages, 32-bit codes | No kernel-queued data; calls, rings, signals (KD-7) | 3, 4 (Quark's port path: 42 calls a round trip, Ath-03 §1) |
| Kernel semaphores | `addr_wait`/`addr_wake`; counting semaphores in libroot (futexes, Franke et al. 2002; BeOS's own benaphore) | 4 |
| Drivers and file systems in the kernel | Leases, supplies, user-space servers | 1 |
| `clone_area` by id | `Memory` capability plus `vm_map` | 1 |
| Strict priorities | Contexts: `Fixed`, `Timeshare`, `Deadline` with budgets (Ath-06) | 2 |
| Kernel debugger | `debug` call and user-space debug server (Ath-10) | 1 |

What stays is BeOS's character: cheap threads, a kernel that never makes a user-interface
thread wait behind bulk work, and an API where a team, thread or area is a small value.

## 4. Design

### 4.1 Objects and phases

Athanor's 14 kinds and 4 auxiliary kinds (Ath-00 §4), with the phase each is built in.
"As built" means Athanor's built behaviour is the starting point; departures are in §4.3.

| Kind | P1 (kernel) | P2 (base system) | P3–P5 |
|---|---|---|---|
| `Domain` | Create, kill, info, reap; authorities `LOG`, `HARDWARE`, `MINT_EXEC` | Budgets (reserve, limit, quanta) | `RESERVE` (only if a consumer appears, Ath-06 §4.1) |
| `Thread` | Create, start, exit, info, fault binding; **name** (§4.3) | — | — |
| `Sched_Context` | `Fixed`, `Timeshare`, budgets **with refill**, `sched` call (D16) | `Deadline`, partitioned admission | Core classes (K3), feedback (`K.10`) |
| `Memory` | `Zero`, `Eager`, `Paged`, `Exec`, resizable, **sealed** | `Contiguous` with reach, attributes (`K.44`), `mem_clone_cow`, `SCAN`, `DISCARD` (LLD-02.4) | `Device` memory |
| `Endpoint`, `ReplyToken` | Call, receive, reply, reply-receive, deadlines | Queue-limit call | — |
| `Badge` | Mint, `BADGE_GONE` | `badge_revoke` | — |
| `Signal` | Bits | **Timeline mode**, poison, `K.42` | — |
| `Wait_Set` | All built sources and `Doorbell` (Q22); **line timestamp in the event** | `Thread` source (`STOPPED`, `EXITED`), `Supply` | — |
| `Doorbell` | **Built**, with `PEER_GONE` (`R.9`) | — | User-interrupt fast path (Q12) |
| `Lease`, `Window`, `Line`, `Stream`, `Trap` | Root lease, window, wired line, Direct stream with **per-frame loans**, trap, `DESTROY_DERIVED`, `STREAM_SYNC` (LLD-02.6) | Spec, division, `Part`, **`DMA_DIRECT` right, `K.49` list, quarantine (`STOP_BEGIN`, `STOP_PROVED`)**, MSI lines (AIA) | Translated streams (K3 IOMMU, P4); slices |
| `Supply` | — | **Built** (clocks, resets, power domains on the K1) | Suspend (`system_sleep`) |
| `Stop` | Count on the thread (as built) | `Stop` capability, interposer (Ath-10 §3, §5) | — |
| `Submit_Ring` | Reserved | Reserved | Reserved (Ath-02 §8) |

### 4.2 Calls

The ABI keeps Athanor's numbers 1–36 (Ath-00 §6, D16) so that its tests and tools map
directly. New calls take the next free numbers. The ceiling stays 64.

| # | Call | Notes |
|---|---|---|
| 1–4 | `cap_close`, `cap_attenuate`, `cap_copy`, `cap_info` | `cap_info` gains koid, seal and `Eager` flags |
| 5–8 | `mem_create`, `vm_map`, `vm_unmap`, `vm_protect` | |
| 9–13 | `sched_create`, `thread_create`, `thread_start`, `thread_exit`, `thread_info` | `thread_info` returns the name |
| 14–15 | `addr_wait`, `addr_wake` | Shared key (memory, offset) in P1 |
| 16–21 | `ipc_call`, `ipc_recv`, `ipc_reply`, `ipc_reply_recv`, `endpoint_create`, `badge_mint` | Short frame on 16, 17, 19 |
| 22–27 | `signal_create`, `signal_raise`, `signal_wait`, `waitset_create`, `waitset_watch`, `waitset_wait` | |
| 28–32 | `domain_create`, `domain_kill`, `fault_bind`, `domain_info`, `log_write` | |
| 33 | `lease(op)` | Athanor's ops 0–13, plus 14 `DESTROY_DERIVED` (D18), 15 `STREAM_SYNC` (kernel-side cache maintenance of an attached range, Athanor `R.11`; LLD-01.3 §4.5), `MSI` (P2), `PART_*` (P2), 24 `STOP_BEGIN` and 25 `STOP_PROVED` (quarantine's proof of stop, P2; LLD-02.6). `Trap` functions add 5 `CLOCK_SET` and 6 `FW_REG` (reserved; K3, Q-01.2). LLD-02.1 numbers them all |
| 34 | `mem(op)` | 0 `RESIZE`, 1 `SUPPLY`, 2 `SCAN`, 3 `DISCARD`, **4 `SEAL`**, **5 `CLONE_COW`**, **6 `SYNC_ICACHE`** (Ath-04 §3), **7 `SLICE`** (a `Memory` for a page range of an `Eager` one; used for `bootfs` files) |
| 35 | `debug(op)` | Athanor's ops 0–7, then `INTERPOSE` (P2) |
| 36 | `sched(op)` | `CONFIGURE`, `INFO`, `BIND`, `YIELD` (D16) |
| **37** | `doorbell(op)` | `CREATE`, `RING` |
| **38** | `supply(op)` | `CREATE`, `BIND`, `END`, `DONE` (P2) |
| **39** | `signal_ctl(op)` | `ADVANCE`, `POISON` (P2) |
| **40** | `badge_revoke` | P2 |
| **41** | `thread_ctl(op)` | `SET_NAME`, `KILL` (needs `DESTROY` on the `Thread`) |
| 42–64 | Free | |

### 4.3 Departures from Athanor

Athanor's own list of build-versus-design departures (Ath-09 §3b) is decided here for KaOS,
with the bugs and the owner's deferrals.

| # | Athanor | KaOS decision | Why |
|---|---|---|---|
| Q22 | `Doorbell` not built; a bell is a counter word plus a `Signal` bit | **Build the `Doorbell` in P1** (call 37) | Message connections ([HLD-04](04-messaging.md)) need `PEER_GONE` to wake a side asleep on a ring when its peer dies; without it every looper needs a second watch |
| Q23 | Kernel log in a second ring format | **Accept two formats**: the log and trace use the overwrite, sequence-word format; everything between domains uses Ath-02 §2. Both in `kaos/abi/ring.h` | The kernel must never wait or read a consumer cursor (Ath-02 §10); the peer ring cannot provide that |
| Q24 | Objects die with their creating domain | **Death at the last reference**, as designed (Ath-01 §5) | BeOS areas and app_server surfaces outlive the team that made them when another holds them; a server crash must not revoke its clients' shared buffers |
| Q25 | `signal_wait` takes and clears bits; direct waiters compete | **Keep as built**; the design's text changes. A `Wait_Set` registration keeps its own copy | Competing waiters are a work queue, which servers want; per-watcher copies remain available |
| Q26 | No `PAGER` authority; supplying pages needs `MANAGE` | **Keep as built**; drop `PAGER` | A capability on the memory is the narrower authority |
| Q27 | Line timestamp read by `lease INFO` | **Carry it in the `Wait_Set` event** (its reserved word) | One wait, no second call on the interrupt path |
| Q28 | `addr_wait` uses one machine-wide pool of 127 records | **Embed the wait record in the thread record** | A thread waits on one thing at a time, so the bound is the thread count, charged to its domain; no domain can exhaust another's |
| Q29 | Child domains killed only 8 levels deep | **A restartable, iterative walk on the reclaim context** (`K.41`) | No recursion depth; no leak |
| Q30 | User window [128 GiB, 512 GiB) | **The lower half**, bounds in the support page and auxiliary vector ([HLD-01](01-boot-and-platform.md) §4.14) | Sv39 |
| Q31 | `Eager` stands in for sealing | **Build `mem_seal` in P1** (`mem` op 4) | Rings between distrusting domains need `K.51` from the first server |
| Ath-04 §4 | A sealed object's charge passes to the dead owner's parent | **The charge stays with the dead owner**, whose record outlives every object charged to it (LLD-02.4, LLD-02.3) | No charge is ever moved, so no ancestor's limit can be exceeded by a death |
| Q32 | Windows mapped lazily; no BAR placement; one holder per line | **Map windows eagerly** (Ath-05 §3); **BARs stay with the user-space PCIe bus manager** (Ath-D18); **one holder per line**, shared lines demultiplexed by the device's driver | A lazy window can fault after its supply ends, the hazard Ath-05 §4 exists to prevent |
| Q33 | `debug MEM_READ` reads windows and creates zero pages | **As designed**: windows `NoRights`; untouched `Zero` pages read as zeros | A read must have no side effects and cost the target nothing (Ath-10 §4) |
| Q34 | ASIDs never recycled | **Generation recycling** ([HLD-01](01-boot-and-platform.md) §4.8) | 255 spaces is not a desktop |
| Q35 | Identity-mapped kernel | **Upper half** ([HLD-01](01-boot-and-platform.md) §4.14) | Sv39 |
| Q36 | `Timeshare` scheduled as `Fixed` | **`Timeshare` is proportional share** within the time-sharing band: each context has a weight from its priority, and each core runs the lowest virtual time, as in stride scheduling (Waldspurger and Weihl) | BeOS's 1–99 priorities must share the CPU, not starve (BeOS chose lower priorities probabilistically, to the same end) |
| Bug | Shrink frees frames a stream holds | **Per-frame `dma_loans`** built with streams (P1); shrink marks loaned frames `Draining` | Ath-04 inv. 2 |
| Bug | Shrink stores the new size before it can fail | Size stored **after** the last step succeeds; a failed step leaves the old size | Retry must finish |
| Bug | No budget refill | **Refill timer in P1**: a period's end is a per-core deadline entry | Ath-06 inv. 5 |
| Bug | Load words written with plain stores | **Sequence written and read with release and acquire** (`K.60`) | RVWMO reorders like arm64 |
| D12 | IOMMUs deferred; every driver unconfined | **Direct-stream rules (reach, `DMA_DIRECT`, `K.49`, quarantine) in P2**, because the K1 has no IOMMU and every K1 driver is Direct; **the K3's RISC-V IOMMU in P4** | The K1 is the first board; trust must at least be explicit |
| D17 | MSI lines | **On AIA machines only** (QEMU `aia`, K3). The K1 PCIe's MSIs arrive on PLIC lines (K1 spec 09) | Hardware |
| Arenas | Every arena 8 frames (511 objects of a kind) | **Arenas sized by a boot profile in P1** (`K.40`), from the RAM size and the devicetree | A desktop has thousands of threads, memories and badges ([HLD-03](03-system-services.md)) |
| Badges | 256 live badge values per endpoint | **Badge values per endpoint sized by the profile** (thousands on the registrar's, fs servers' and app_server's endpoints) | One session per client team ([HLD-04](04-messaging.md), [HLD-06](06-storage.md)) |
| Budgets | Domain budgets not built | **Reserve and limit per domain in P2** (`Ath-01` §4), with object budgets | Without them one team can exhaust frames or objects for all ([HLD-03](03-system-services.md)) |
| Memory ops | `mem_scan`, `mem_discard` reserved | **Built in P2** (`mem` ops 2 and 3), before KFS's page cache relies on them | Dirty tracking and reclaim for mapped files ([HLD-06](06-storage.md)) |
| Destroy claim | Part 1 of destroy is one `fetch_add` by the destroyer | **Part 1 claimed with `fetch_max` (`kill_claim`)**, like part 2 (LLD-02.3) | With last-reference death, three parties can start one destroy; without a claim the generation would move twice |
| Badge counting | The endpoint counts live handles per badge value | **A `Badge` record is one session**, counted per record (LLD-02.3) | Sessions are what servers track; revocation and `BADGE_GONE` act on one record |
| Language | Embedded Swift | **C++23** (KD-3), structure in §4.5 | C-2 |
| `[New]` | Threads have no name | **A 32-byte name in the thread record**, set at creation or by `thread_ctl`, read by `thread_info` with `INSPECT` | BeOS tools (ProcessController, the debugger, the stuck report) show thread names; fixed size, no heap |

### 4.4 The RV64 binding of ABI 1

| Item | Binding |
|---|---|
| Entry | `ecall` from U-mode |
| Call number | `a7` |
| Arguments | `a0`–`a5`; an operation word, where a call has one, is `a0` |
| Status | `a0` (0 = `Ok`; Athanor's statuses, numbered in `kaos/abi/status.h`) |
| Results | `a1`–`a4` |
| Preserved | Every register except `a0`–`a4`; `sepc` advances past the `ecall` |
| Short frame | `ipc_call`, `ipc_recv`, `ipc_reply_recv` restore only `sp`, `gp`, `tp` and `a0`–`a4`; **every other integer register is returned zero** (or the caller's own value), so no other thread's or the kernel's values reach user mode (Ath-D10, S3; LLD-01.2, LLD-02.1 D-3). FP and vector registers are always preserved |
| Message | **All message words** (up to 32) and the handles travel in the thread's **message page**, a page named at `thread_create`; the registers carry only the endpoint or badge handle, tag, meta word, deadline, badge value and reply token (LLD-02.1 D-1) |
| Bounded calls | With `BOUNDED` in the meta word a call's deadline also covers the wait for the answer. Athanor drops it once the call is taken (Ath-D18); KaOS lets the caller choose (2026-12-23, LLD-02.2 §4.14, LLD-04.2 §1) |
| Restart | A restartable wait rewinds `sepc` by 4 (`ecall` is never compressed) |
| Thread pointer | `tp` is the user's in U-mode and is saved in the frame at entry; **in S-mode `tp` holds the current core's record** (`sscratch` holds it while in U-mode). The kernel never interprets the user's `tp` (LLD-01.2) |
| Time | `rdtime` in user mode (`scounteren.TM`); rate and UTC offset in the support page |
| Faults | Athanor's 8-word fault message; the two syndrome words are `scause` and `stval` |

**The support page** (one read-only page at the end of the user window, [HLD-01](01-boot-and-platform.md)
§4.14). Words fixed after boot: ABI version; core count; the core-to-hart table; timer rate;
user window bounds; cache-block sizes and whether user CBOs are allowed; the `dma_fence`
sequence code; feature bits (V, `vlenb` per class, `Zicbom`, `Svpbmt`, ...); credited-entropy
flag. Words that change, each with Athanor's sequence protocol: UTC offset; frames in all and
free (`K.60`); per-core load (up to 64 cores, four words each).

### 4.5 C++ structure

```
lib/sync/     the world concepts, `Order`, atomics wrappers (LLD-02.8)
lib/object/   handle tables, the state word, pins, two-part destroy (Ath-01 §1, §3)
lib/ring/     the ring protocol (Ath-02 §2, §3)
lib/memory/   frame record, page index, clone by index nodes, boot sizing (Ath-04)
lib/supply/   supplies and leases' ordered end (Ath-05 §1, §4)
lib/stream/   loans and quarantine (Ath-05 §5)
lib/debug/    stop, hold, interposer (Ath-10)
kernel/core/  objects, calls, scheduler, IPC, signals and waits (LLD-02.9), fault paths; uses lib/*
              and crucible
kernel/crucible/{rv64,host}/   HLD-01 §4.18
```

- **Generic over a world.** Each `lib/` component is a set of class templates over a
  **world** type, constrained by a C++20 concept (`ObjectWorld`, `MemWorld`, `RingMemory`,
  ...), exactly as Athanor's Swift libraries were generic over `World`. The world supplies
  atomics, locks and memory. The kernel instantiates them with the real world; host tests with
  a plain one; the model checker with an instrumented one whose every atomic is a scheduling
  point. One source, three instantiations: the kernel runs the code that was checked.
- **Atomics** in `lib/` are only those Athanor allows (single AMOs: `fetch_add`, `exchange`,
  `fetch_max`, `load`, `store`). **Compare-exchange** is allowed only where a design names it
  (through the one helper `kstd::cas`, LLD-01.3: the per-core mailbox if built, the ASID fast path of LLD-01.5, and the scheduling context's budget word of LLD-02.5) and compiles to `amocas.d` with `Zacas`, else a constrained
  LR/SC loop as the ISA manual defines it (base instructions only, at most 16 between `lr` and
  `sc`), which guarantees eventual success. Athanor's "no LR/SC loops" rule becomes "no
  unconstrained LR/SC loops".
- **Statuses.** Every fallible function returns `Status` or `Outcome` (Ath-00 §5) marked
  `[[nodiscard]]`. No exceptions.
- **Kernel C++ rules**, each checked in the build ([HLD-12](12-build-and-test.md)):

| Rule | Check |
|---|---|
| `-std=c++23 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdlib -mcmodel=medany`, `-march` without F, D or V | Toolchain file |
| No heap: no `operator new` except placement, no `malloc` | The linked image has no undefined symbol and none of `_Znwm`, `malloc`, `__cxa_*` (a control fixture that allocates must fail) |
| No dynamic initialisation: globals are `constinit` or trivially constructed | `.init_array` and `.ctors` empty in the linked image |
| No `libatomic` calls: every atomic is lock-free | No `__atomic_*` undefined symbols |
| Headers: `<cstdint> <cstddef> <climits> <limits> <type_traits> <concepts> <utility> <bit> <atomic> <array> <span> <optional> <new>` (placement only), plus the kernel's own `kstd/` (intrusive lists, fixed vectors, `Status`, `Outcome`) | An include allow-list scanned by the build |
| The core names no architecture | `kernel/core` and `lib/` build for the host target with Crucible-Host; a symbol from `crucible/rv64` in a core object fails the link |
| No floating point or vector instructions in the image | Disassembly scan of the linked image |

### 4.6 Memory orders on RVWMO

Athanor names orders; [HLD-01](01-boot-and-platform.md) §4.19 gives the instructions. The
points that differ from arm64 and amd64:

- RVWMO allows load-load, load-store and store-store reordering, like arm64. Every order
  Athanor keeps "though the checker cannot show it" (the unpin release, Ath-01 §3; the
  ring's head release and acquire, Ath-02 §9) is kept.
- `fetch_max` is one **unsigned** `amomaxu.d` (Ath-Q16; LLD-01.3), so the signed-tag restriction of Ath-01 §3 does not apply; tags still stay below 2^47 by the state word's width.
- `dma_fence` on non-coherent buses includes cache maintenance: `cbo.clean` of the
  descriptor's blocks, then `fence iorw, iorw`, then the doorbell write; without user CMOs it is
  `lease STREAM_SYNC` then `fence w, o` (LLD-01.3 §4.5, LLD-02.1 §3.8).
- Release and acquire on the AMOs use the `.aq`/`.rl` bits rather than separate fences.

### 4.7 Scheduling on the targets

Athanor 06 holds. KaOS adds:

- **BeOS priority bands** ([01-architecture](../01-architecture.md) §4.2,
  [HLD-03](03-system-services.md) §4.7): 0 idle; `Timeshare` for 1–19; `Fixed` below the
  real-time band for 20–99; real-time `Fixed` (Athanor priorities 192–252) or `Deadline` for
  100–120, which need the kernel's **`REALTIME`** authority (LLD-02.1 D-6).
  Priority lending (`K.48`) is built in P2 because the app_server and media_server are called
  by user-interface and real-time threads.
- **Core classes** arrive with the K3 (P4): two classes once the A100 harts are started, with
  `vector_len` per class (`K.45`); until then every core is one class (KD-19).
- **Idle** is `wfi` with the timer armed only for a deadline (Ath-06 §4).

### 4.8 What the Kernel Kit needs

| Kernel Kit (BeBook) | KaOS | Where |
|---|---|---|
| `spawn_thread`, `resume_thread` (first start) | `thread_create` + `thread_start` | libroot |
| `kill_thread` | `thread_ctl KILL` | Kernel (call 41) |
| `exit_thread`, `wait_for_thread` | `thread_exit`; a `Wait_Set` on the thread's `EXITED` (P2), and before that a word in the thread's control block that libroot clears and wakes at exit, with the kernel waking it if the thread is killed | Kernel + libroot |
| `suspend_thread`, `resume_thread` (later) | `debug STOP` / `RESUME` through the team's own `Domain` handle with `DEBUG` (Ath-10 §1 "Self") | libroot |
| `rename_thread`, `get_thread_info` (name, state, priority, times) | `thread_ctl SET_NAME`; `thread_info` | Kernel |
| `set_thread_priority` | `sched CONFIGURE` on the thread's context | Kernel |
| `snooze`, `snooze_until` | `addr_wait` on a private word with a deadline | libroot |
| `send_data`, `receive_data`, `has_data` | A one-message mailbox per thread in libroot over `addr_wait`; cross-team through the thread's messenger | libroot |
| `find_thread` | Within the team: libroot's thread table. Not across teams | libroot |
| `get_team_info`, `get_next_team_info` | `domain_info` on handles the caller holds; the system-wide list is the registrar's | Kernel + registrar |
| `create_area`, `clone_area`, `delete_area`, `resize_area`, `set_area_protection` | `mem_create` + `vm_map`; `vm_map` of a received `Memory`; `vm_unmap` + `cap_close`; `mem RESIZE`; `vm_protect` | libroot |
| Ports, semaphores | Library objects (KD-7) | libroot ([HLD-04](04-messaging.md)) |
| `load_image`, `load_add_on`, images | runtime_loader | [HLD-03](03-system-services.md) |
| `system_time`, `real_time_clock` | `rdtime` and the support page | libroot |
| `get_system_info` | Support page, `domain_info`, the platform report | libroot |
| `debugger()`, `disable_debugger` | A fault to the domain's fault endpoint (the debug server) | [HLD-03](03-system-services.md) |

Nothing in the Kernel Kit needs a kernel object Athanor lacks; two need small additions
(thread names, `thread_ctl KILL`).

### 4.9 P1 milestones

| M | Milestone | Proven by |
|---|---|---|
| M1 | Boot on QEMU (1 hart): early tables, upper half, console, devicetree facts, frame table | QEMU console assertions |
| M2 | Traps, timer, the host test harness running the same core paths | Host tests + QEMU |
| M3 | SMP: HSM bring-up, per-core records, IPIs, shootdown | 4 and 8 harts |
| M4 | Objects: arenas, handles, pins, two-part destroy (lib/object from C++ S2) | Host model check + QEMU |
| M5 | Domains, threads, `Fixed`/`Timeshare`, U-mode, the support page, the first program from `bootfs` | QEMU |
| M6 | Memory: `Zero`, `Eager`, `Exec`, `Paged`, resize, seal, faults, `vm_*` | Host + QEMU |
| M7 | IPC: endpoints, badges, reply tokens, deadlines, short frame | QEMU; round-trip timing recorded |
| M8 | Signals, wait sets, `addr_wait`, doorbells, rings (lib/ring from C++ S1) between two domains | QEMU |
| M9 | Leases, windows, lines (PLIC and AIA), Direct streams with per-frame loans, traps | A virtio test driver in user space |
| M10 | Debug calls, fault endpoint, panic record, stuck report, log ring | QEMU |
| M11 | Budgets with refill, last-reference death, reclaim context | Host + QEMU |
| M12 | P1 exit: the charter's P1 demonstration (`tests/qemu/demo.qtest`: two domains, a pair of rings, a page fault served by the other, calls on the server's own budget, a fault that ends its domain); call-status table check; release build | QEMU, all variants |

## 5. Interfaces

| With | Interface |
|---|---|
| Crucible ([HLD-01](01-boot-and-platform.md)) | `crucible.hpp`; `enter(core, cause, frame)` |
| libsys ([HLD-03](03-system-services.md), [HLD-04](04-messaging.md)) | `kaos/abi/*.h`: call numbers, kinds, rights, statuses, message page, support page, ring layouts, fault message |
| libsys host implementation (KD-16) | The same headers; a host library hands the calls to `kernel/core` running over Crucible-Host in a process of its own, with one host process per domain ([LLD-12.2](../lld/12.2-libsys-host.md)), so servers run on the host |
| device_manager ([HLD-05](05-drivers.md)) | `lease`, `supply`, `Part`, `Line`, `Stream`, `Trap`; the `K.49` list; the platform report |
| init ([HLD-03](03-system-services.md)) | The first program's handles and authorities (Ath-08 §1), plus the devicetree, the platform report and the entropy seed |

## 6. Targets

| | QEMU | Orange Pi RV2 (K1) | BPI-SM10 (K3) |
|---|---|---|---|
| Streams | Direct, coherent | Direct, **non-coherent**, reach limits per device; every driver in `K.49` | Direct until P4, then Translated through the RISC-V IOMMU |
| Interrupt lines | PLIC or AIA | PLIC only | APLIC-MSI; MSI lines |
| Cores | Any | 8, one class | 8 (one class) until core classes; then 16 in two |
| Kernel milestone | P1 | P2 | P4 |

## 7. Testing

- **Host unit tests** of every core path through Crucible-Host and the libsys host build.
- **Model checks** (§7.1) of the libraries, before the code that uses them is merged.
- **QEMU** integration tests per milestone, every hardware variant of HLD-01 §7.
- **The call-status table** (Ath-D14): the debug build records each call's statuses and a check
  holds them against `kaos/abi/` and a table in the tests.
- **Invariant map**: each Athanor invariant names its test (R-02.2): `tests/invariants.txt`, which
  also says what is not kept yet and the build-order row that brings it.
- **Board**: S3- and S4-style measurements on the RV2 in P2 (§7.1).

### 7.1 Spikes re-run in C++

Athanor's evidence came from Swift on the host and from arm64 hardware. KaOS re-runs:

| Spike | Re-run | Why | When |
|---|---|---|---|
| S1 ring | Host model check of the C++ `lib/ring`; **hardware leg on the K1 and K3** | New language; RVWMO hardware never tested; the threshold-line question is open | Host: P0 exit. Board: P2/P4 |
| S2 pins | Host model check of the C++ `lib/object`, including D8's overflow scenarios | New language; the kernel runs this code | P0 exit |
| S5 clone | Host model check, including the two-domain and shrink-under-clone additions (Ath-Q19) | Not yet shown multi-space | Before `mem_clone_cow` (P2) |
| S6 quarantine | Host leg; board leg on a K1 device with no IOMMU (EMAC or PCIe NVMe) | The K1 makes every driver Direct | P2 |
| S8 supplies | Host leg; **board leg on the K1** (a device behind a clock and a power domain) | Athanor's board leg never ran | P2; board leg P3.display, with the first power domain's driver |
| S9 debug | Host leg against the built stop model | Ath-10 §8: S9 does not model the built stop | P2 |
| S3 call, S4 locks | On the RV2's 8 harts | RISC-V cross-core line cost differs (Ath-07 §9) | P2 |
| S7 sizing | Arithmetic only, at 2, 8 and 16 GiB and Sv39's ceiling | Cheap | P0 |

**The checker.** The primary tool is a **C++ port of Athanor's interleaving checker**: modelled
threads are **stackful fibers** switched by a small assembly routine (not C++20 coroutines,
which would force every function on the path to be rewritten; LLD-02.8), every world operation a scheduling point, the view-based weak memory
model of Ath-02 §9, exhaustive search with state hashing. Porting it keeps the scenarios and the
deliberate flaws, which are the valuable part (Ath-09 risk 5). The litmus controls (message
passing, store buffering, coherence, release with a relaxed read) are run first, as Athanor did.
**Cross-check:** where a library compiles as plain C++ with `std::atomic`, the same scenarios run
under **GenMC** (stateless model checking for C/C++ under RC11 and IMM), which checks the real code and
covers load buffering that the view model cannot. Hardware ordering is checked with **herd7**
litmus tests against the RISC-V memory model and run on the boards.

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-02-D1 | Keep Athanor's call numbers 1–36; new calls from 37 | Renumber | Traceability to Athanor's tests and text |
| HLD-02-D2 | Build `Doorbell`, `mem_seal`, last-reference death, refill in P1 | Follow Athanor's built order | Messaging and rings between distrusting servers need them from the first server |
| HLD-02-D3 | Libraries are templates over a world concept, instantiated by kernel, host tests and checker | Virtual interfaces; macros | Zero cost in the kernel; one source checked and run |
| HLD-02-D4 | Constrained LR/SC loops allowed where compare-exchange is named; `amocas` with `Zacas` | Forbid compare-exchange | The ISA guarantees constrained loops; the mailbox wake needs it |
| HLD-02-D5 | Wait records live in the thread record | Bounded global pool | Ath-Q28: no cross-domain exhaustion |
| HLD-02-D6 | `Timeshare` is proportional share by priority weight | Strict priority | BeOS behaviour; no starvation in the time-sharing band |
| HLD-02-D7 | Threads have fixed 32-byte names | Names only in libroot | Visible to the debug server and the stuck report without reading the target's memory |
| HLD-02-D8 | Direct-stream trust rules in P2, RISC-V IOMMU in P4 | Athanor D12 as is | The K1 has no IOMMU; trust must be explicit there |
| HLD-02-D9 | Model checking by a C++ port of Athanor's checker, cross-checked with GenMC | Only GenMC; only the port | The port keeps the scenarios; GenMC checks the real code under C++'s model |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-02.1 ABI | Every call's registers, operation words, statuses; `kaos/abi/` headers; the support page layout |
| LLD-02.2 IPC path | Message page, register split, short frame, reply tokens, badges, the deadline path; the target of two entries and two switches |
| LLD-02.3 Objects and handles | Arenas, slot layout, state word, profile sizing, the reclaim context, last-reference counting per kind |
| LLD-02.4 Memory | Frame table, page index, `Paged` protocol, seal, clone, resize, loans, the attribute pool, `SLICE` |
| LLD-02.5 Scheduler | Run queues, `Timeshare` virtual time, budgets and refill, deadlines and admission, lending, wake placement |
| LLD-02.6 Hardware objects | Lease spec and division, parts, supplies, streams with reach and quarantine, `K.49`, MSI on AIA |
| LLD-02.7 Debug | Stop, interposer, frame access under the queue lock (`K.59`) |
| LLD-02.8 Model checker | The C++ checker, its memory model, the scenario list, GenMC harnesses |

## 10. Open questions

| # | Question | Settle by |
|---|---|---|
| Q-02.1 | Is the cross-domain call round trip on the X60 within the 2 µs budget with the short frame and `wfi` idle? The X60's cross-core line cost is unmeasured | S3 on the RV2 (P2) |
| Q-02.2 | Does the per-core mailbox (compare-exchange) beat taking the target core's lock on RISC-V? | S4 on the RV2 |
| Q-02.3 | Is `Timeshare`'s proportional share enough for interactive response, or does the app_server need a wake boost? | P3 measurements |
| Q-02.4 | Should the kernel offer `Submit_Ring` before P5, given the toolchain's many small file calls go through servers, not the kernel? | P5 |
| Q-02.5 | Does the K3's RISC-V IOMMU need a supply (it sits in a power domain) before streams can attach through it? | K3 spec work, P4 |

## 11. References

- Athanor design draft 4, files 00–10, and its spike results (S1–S9).
- RISC-V Instruction Set Manual, Volume I (RVWMO; constrained LR/SC; `Zacas`, `Zalasr`) and
  Volume II (privileged).
- H. Franke, R. Russell, M. Kirkwood, "Fuss, Futexes and Furwocks: Fast Userlevel Locking in
  Linux", Ottawa Linux Symposium, 2002.
- C. A. Waldspurger, W. E. Weihl, "Lottery Scheduling: Flexible Proportional-Share Resource
  Management", OSDI 1994; and "Stride Scheduling: Deterministic Proportional-Share Resource
  Management", MIT technical report, 1995.
- M. Kokologiannakis et al., GenMC: a model checker for weak memory models (CAV 2021 tool paper).
- J. Alglave, L. Maranget, M. Tautschnig, "Herding Cats", ACM TOPLAS 2014 (herd7).
- Be Inc., *The Be Book*, Kernel Kit.
