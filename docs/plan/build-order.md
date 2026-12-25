<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Build order: the critical path from P1 to the release candidate

> **Status:** Living document (2026-12-21). Not a design: it orders the work the Accepted
> documents define. **Tool:** `tools/build-order` checks it and finds the critical path.

Every piece of work is one row: an id, what it is, a relative size, what it needs first and the
design it builds. Tick a row (`[x]`) when its work is merged and its tests pass. A row ending
in a gate (`gate`) is done when everything it needs is.

**Sizes are relative effort, not time** (Charter §9 sets no dates): `S` 1 point, `M` 2, `L` 3,
`XL` 5, `gate` 0. They are first estimates (2026-12-21) to rank paths, not promises.
**Critical path:** the longest chain of unfinished points through the `Needs` column. Shortening
the work on it is the only thing that brings the end nearer; work off it has slack.

Order within the plan follows the P1 milestones (HLD-02 §4.9) and the charter's phases (§9),
with two departures the dependencies force:
- **IPC (M7) before `Paged` (M6):** a `Paged` object is served through the kernel-originated
  `PAGE` call (LLD-02.4 depends on LLD-02.2).
- **LLDs for P2 to P5 are written while P1 is built** (Charter §6: no code before its LLD), so
  each phase's code needs its LLDs, not the previous phase's exit.

`tools/build-order` reads the tables below: keep the column order, one item per row, ids
unique, `Needs` a comma-separated list of ids or `—`.

**Deferred work is tracked** in [Deferred work](#deferred-work) at the end: when a finished item
leaves part of its design to a later one, a tracker names the part and the row it lands in.
`tools/build-order --check` fails if a tracker names no row, or stays open after its row is
ticked.

## P0: Design

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | P0.docs | Charter, architecture and HLD-01 to HLD-12 Accepted | L | — | Charter §9 |
| [x] | P0.llds | The 18 P1 LLDs written and Accepted | XL | P0.docs | LLD index |
| [x] | P0.host | P0 host build: `lib/sync`, `lib/ring`, `lib/object`, `lib/check`, presets, memory caps | L | P0.docs | LLD-02.8 |
| [x] | P0.spikes | S1 and S2 re-run in C++, results recorded beside Athanor's | M | P0.host | HLD-02 §7.1 |
| [x] | P0.checker | The checker's own tests (fibers, visited set, replay, determinism) | S | P0.host | LLD-02.8 §8.3 |
| [x] | P0.exit | **P0 exit** | gate | P0.llds, P0.spikes, P0.checker | Charter §9 |

## P1: Kernel

### Build and test infrastructure

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | B.super | Superbuild: host and kernel sub-builds, RV64 cross toolchain, `tools/versions.txt` check | M | P0.exit | LLD-12.6 §2–3 |
| [x] | B.qemu | `tools/qemu-run`, machine configurations, `ktest` line matching | M | B.super | LLD-12.6 |
| [x] | B.abi | `kaos/abi/` headers and the golden-file check | M | P0.exit | LLD-02.1 |
| [x] | B.checks | Text checks: `check-spdx`, regime rules, format, tidy | S | B.super | LLD-12.6, LLD-01.3 |
| [x] | B.ci | `tools/ci`: check, then H1, H2, QEMU | S | B.qemu, B.checks | HLD-12 §4 |
| [x] | B.model | `kaos_add_model` as LLD-02.8 §5.4 specifies: `.smoke` runs at bound 2, `FLAWS`, `TIMEOUT` | S | P0.exit | LLD-02.8 §5.4, §8.4 |
| [x] | B.genmc | GenMC cross-check harness for the libraries | M | B.model | HLD-02-D9, LLD-02.8 §4.9 |

### M1: Boot on QEMU, one hart

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M1.entry | Entry assembly, linker script, early tables, the upper half | L | B.super | LLD-01.1 |
| [x] | M1.console | Early console and boot lines; `kernel_main`'s steps 1–3 (banner, devicetree through the early window, command line) | S | M1.entry | LLD-01.1 |
| [x] | M1.dt | Devicetree reader, boot facts, the platform report | M | B.super | LLD-01.6 |
| [x] | M1.frames | Frame table | M | M1.dt | LLD-02.4 |
| [x] | M1.ktables | Permanent kernel page tables and the direct map | M | M1.entry, M1.frames | LLD-01.5 |
| [x] | M1.bootfs | `bootfs` format and its builder (`mkimage bootfs`) | M | B.super | LLD-01.7 |
| [x] | M1.qtest | `boot-qemu-1` and its `KAOS E3` control through `tools/qemu-run`, retiring `kernel.entry-qemu.*` | S | M1.console, M1.ktables, B.qemu | LLD-01.1 §8 |
| [x] | M1.done | **M1: boots on QEMU (1 hart)** | gate | M1.console, M1.ktables, M1.qtest | HLD-02 §4.9 |

### M2: Traps, timer, the host harness

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M2.barriers | Barriers, atomics and cache maintenance on RVWMO | M | B.super | LLD-01.3 |
| [x] | M2.trap | Trap entry and exit, the saved frame, FP and vector state | L | M1.entry, M2.barriers | LLD-01.2 |
| [x] | M2.timer | The timer and the kernel clock | S | M2.trap | LLD-01.2, LLD-02.5 |
| [x] | M2.host | Crucible-Host: fixtures, virtual clock, software page table, TLB recorder | L | M2.barriers, M1.dt | LLD-01.8 |
| [x] | M2.done | **M2: traps and timer; host tests run the same core paths** | gate | M1.done, M2.timer, M2.host, B.ci | HLD-02 §4.9 |

### M3: SMP

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M3.tables | Sv39/48 table code, `PBMT`, A/D, ASID generations | L | M1.ktables, M2.host | LLD-01.5 |
| [x] | M3.harts | HSM bring-up of the secondary harts, per-core records | M | M2.trap, M1.dt | LLD-01.1 |
| [x] | M3.plic | PLIC and IPIs | M | M2.trap, M1.dt, M3.harts | LLD-01.4 |
| [x] | M3.shoot | TLB shootdown; `tlb.order` and `asid.fastpath` models | M | M3.tables, M3.plic, B.model, M3.harts | LLD-01.5, LLD-02.8 |
| [x] | M3.done | **M3: SMP on 4 and 8 harts** | gate | M2.done, M3.harts, M3.shoot | HLD-02 §4.9 |

### M4: Objects

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M4.arenas | Arenas, slot layout, handles and handle tables | L | B.abi, M2.barriers | LLD-02.3 |
| [x] | M4.pins | Pins and the two-part destroy in the kernel, over `NativeWorld` | M | M4.arenas | LLD-02.3 |
| [x] | M4.models | `obj.handle-table`; `s2.*` at the production layout | S | M4.pins, B.model | LLD-02.8 §8.2 |
| [x] | M4.boot | The kernel's object bring-up (arenas committed from the boot profile, its checks and report lines, per-core koid blocks), the debug-build checks, and the M4 boot self-test on 4 harts | L | M4.models, M3.harts, M1.ktables | LLD-02.3 §4.15, §4.16, §8.3 |
| [x] | M4.done | **M4: objects (host model check and QEMU)** | gate | M4.models, M2.done, M4.boot | HLD-02 §4.9 |

### M5: Domains, threads, the first program

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M5.threads | Domains and threads; U-mode entry and exit | L | M3.done, M4.done | LLD-01.2, LLD-02.5 |
| [x] | M5.sched | Scheduler: run queues, `Fixed` and `Timeshare`, block, wake, placement | L | M5.threads, M3.plic, M2.timer, M3.harts | LLD-02.5 |
| [x] | M5.reclaim | The per-core reclaim queue and reclaim thread (on a `Fixed` context); scenario O-10, reclaim with a helper | M | M5.sched, M4.done, B.model | LLD-02.3 §4.7, LLD-02.5 §4.8 |
| [x] | M5.calls | Call dispatch and the support page | M | B.abi, M5.threads, M5.sched, M3.harts | LLD-02.1 |
| [x] | M5.initspec | Reconcile how the kernel finds `init`: LLD-02.1 §4.8 loads the entry LLD-01.7 marks as the init program; LLD-01.7 §4.1 says the kernel reads no entry and links only `validate_header` and `xxh64` | S | P0.exit | LLD-02.1 §4.8, LLD-01.7 §4.1 |
| [x] | M5.first | The first program from `bootfs`, with its start handles | M | M1.bootfs, M5.calls, M5.sched, M5.initspec, M6.objects, M6.faults, M6.slice | LLD-01.7, LLD-02.1 |
| [x] | M5.models | `sched.load-words`, `sched.timer-cancel`, `sched.early-wake` | S | M5.sched, B.model | LLD-02.5 §8 |
| [x] | M5.done | **M5: the first program runs in U-mode** | gate | M3.done, M5.sched, M5.first, M5.models, M4.done, M5.reclaim | HLD-02 §4.9 |

### M7: IPC (before `Paged`)

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M7.call | Endpoints, call and reply, the message page, the short frame | L | M5.done, M6.objects, M6.spawn, M5.reclaim | LLD-02.2 |
| [x] | M7.tokens | Badges, reply tokens, the deadline path (`K.59`) | L | M7.call | LLD-02.2 |
| [x] | M7.models | `ipc.*` models (not `ipc.k59-read`, M10, or `ipc.readable-lost`, M8), `wait.deadline-vs-wake`, `obj.badge-last-close`, O-9 (the endpoint cycle) | M | M7.call, B.model, M7.tokens | LLD-02.2 §8 |
| [x] | M7.timing | Round-trip timing recorded on QEMU | S | M7.tokens | HLD-02 §4.9 |
| [x] | M7.done | **M7: IPC** | gate | M7.tokens, M7.models, M7.timing | HLD-02 §4.9 |

### M6: Memory

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M6.objects | `Zero`, `Eager`, `Exec` objects; mappings; `vm_*`; the plain fault path | L | M3.shoot, M5.threads, M5.calls, M5.reclaim | LLD-02.4 |
| [x] | M6.faults | Resize, seal, prefill, the mapping walk, `SYNC_ICACHE` | M | M6.objects | LLD-02.4 |
| [x] | M6.slice | `mem SLICE` (bootfs files as bounded `Memory`) | S | M6.objects, M1.bootfs | LLD-02.4 §4.9, LLD-01.7 |
| [x] | M6.spawn | A user-side loader: `domain_create`, a sliced ELF mapped into the child, its stack, data and message page, `thread_create`/`thread_start`, start handles; every two-domain test needs it | M | M6.faults, M5.first | LLD-01.7 §4.5 |
| [x] | M6.tlbstress | `tlb_stress_qemu`: threads of one domain on every core map, write, unmap and remap (Sv39 and Sv48, Svinval on and off) | S | M6.faults, M3.done, M5.sched | LLD-01.5 §8 |
| [x] | M6.paged | `Paged` objects, served through the kernel-originated `PAGE` call | M | M6.faults, M7.call, M7.tokens | LLD-02.4, LLD-02.2 |
| [x] | M6.models | Memory models M-5 to M-10, smallest shapes (M-1 to M-4 are P2's, with `CLONE_COW`) | M | M6.faults, B.model, M6.paged | LLD-02.4 §8.2 |
| [x] | M6.done | **M6: memory** | gate | M6.paged, M6.models, M6.spawn, M6.tlbstress | HLD-02 §4.9 |

### M8: Signals, waits, doorbells, rings

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M8.signals | Signals and wait sets | L | M7.call, M5.sched, M5.reclaim | LLD-02.9 |
| [x] | M8.addr | `addr_wait` | M | M8.signals, M6.objects, M6.faults, M6.spawn | LLD-02.9 |
| [x] | M8.rings | Doorbells, and `lib/ring` between two domains | M | M8.signals, M6.objects, M6.faults, M6.spawn | LLD-02.9 |
| [x] | M8.models | `sig.*`, `ws.*`, `db.*`, `aw.*`; `s1.*` with the bell as a sticky bit; `ipc.readable-lost`, `ring.peer-death`, `obj.doorbell-last-ringer` | M | M8.rings, M8.addr, B.model | LLD-02.9 §8 |
| [x] | M8.done | **M8: rings between two domains** | gate | M8.models | HLD-02 §4.9 |

### M9: Hardware objects

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M9.facts | Boot facts for hardware objects: the kernel-owned range list, firmware-mediated ranges, the "SRST broken" quirk (an LLD-01.6 revision, then the code) | M | M1.dt | LLD-02.6 §9.1, LLD-01.6 |
| [x] | M9.leases | Leases, windows, lines on the PLIC | L | M6.done, M3.plic, M8.signals, M9.facts, M10.panic | LLD-02.6 |
| [x] | M9.aia | AIA: APLIC, IMSIC, MSI lines | M | M9.leases | LLD-01.4 |
| [x] | M9.streams | Direct streams, per-frame loans, the DMA handover | L | M9.leases, M6.faults | LLD-02.6, LLD-01.3 |
| [x] | M9.traps | Hardware traps | S | M9.leases, M9.facts, M10.panic | LLD-02.6 |
| [x] | M9.models | `hw.*` models H-3 to H-6 | M | M9.leases, B.model, M9.streams | LLD-02.6 §8.2 |
| [x] | M9.virtio | A virtio test driver in user space | M | M9.streams, M8.rings, M9.aia | HLD-02 §4.9 |
| [x] | M9.done | **M9: a user-space driver works** | gate | M9.aia, M9.traps, M9.models, M9.virtio | HLD-02 §4.9 |

### M10: Debug

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M10.panic | Panic record, stuck report, log ring | M | M1.console, M5.done, M6.objects, M7.call | LLD-02.7 |
| [x] | M10.debug | Fault endpoint and debug calls: stop, interposer, frame access | L | M7.done, M6.faults, M8.addr, M9.leases, M10.panic, M11.death | LLD-02.7 |
| [x] | M10.models | `dbg.*` models | M | M10.debug, B.model | LLD-02.7 §8 |
| [x] | M10.done | **M10: debug** | gate | M10.panic, M10.models | HLD-02 §4.9 |

### M11: Budgets and death

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M11.budgets | Budgets with refill | M | M5.sched, M2.timer | LLD-02.5 |
| [x] | M11.death | Last-reference death, domain kill and reap | L | M4.pins, M7.done, M8.rings, M5.reclaim | LLD-02.3 |
| [x] | M11.models | O-11 (reap against create), O-12 (the owner record), O-13 (reap against kick), `sched.slice-budget`, `sched.refill-vs-throttle` | M | M11.budgets, M11.death, B.model | LLD-02.8 §8.2 |
| [x] | M11.done | **M11: budgets and death** | gate | M11.models | HLD-02 §4.9 |

### M12: P1 exit

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | M12.status | The call-status table check (Ath-D14) | S | M6.done, M8.done, M9.done, M10.done, M11.done | HLD-02 §7 |
| [x] | M12.invariants | The invariant map: each Athanor invariant names its test | M | M6.done, M8.done, M9.done, M10.done, M11.done | HLD-02 §7 |
| [x] | M12.variants | Release build; every QEMU variant (PLIC and AIA, Sv39 and Sv48, 1, 4 and 8 harts) | M | M9.done, M3.done, M6.done, M7.done, M8.done, M10.done, M11.done | HLD-01 §7 |
| [x] | M12.demo | The P1 demonstration: calls, rings and faults across domains | M | M8.done, M10.done, M6.done | Charter §9 |
| [x] | M12.litmus | The litmus runner as a test domain on QEMU, 4 and 8 harts; `tests/litmus/RESULTS.md` | S | M5.done | LLD-01.3 §8.2 |
| [x] | P1.exit | **P1 exit** | gate | M12.status, M12.invariants, M12.variants, M12.demo, M12.litmus, B.genmc | Charter §9 |

## P2: Base system

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [x] | P2.llds.tools | LLDs Accepted: the Clang and LLD port (10.5), libsys-host (12.2) | M | P0.exit | Charter §6, HLD-10, HLD-12 |
| [x] | P2.llds.load | LLDs Accepted: the startup block (03.1), the loader service (03.3) | M | P0.exit | Charter §6, HLD-03 |
| [x] | P2.llds.start | LLDs Accepted: the rest of the HLD-03 set (`init`, registrar, policy, priorities, crash report) | L | P2.llds.load | Charter §6, HLD-03 |
| [x] | P2.llds.boards | LLDs Accepted: SD images (12.3), the board harness (12.4) | M | P0.exit | Charter §6, HLD-12 |
| [x] | P2.llds.drivers | LLDs Accepted: the HLD-05 set for P2 | L | P0.exit | Charter §6, HLD-05 |
| [x] | P2.llds.messaging | LLDs Accepted: the HLD-04 set but the transport; the C++ ABI (11.1) | L | P0.exit | Charter §6, HLD-04, HLD-11 |
| [x] | P2.llds.transport | LLD Accepted: the libbe transport, one connection per (team, looper), with the choice of ring behind one interface | M | P2.llds.messaging | HLD-04 §4.12 |
| [x] | P2.llds.storage | LLDs Accepted: the HLD-06 set, 12.5 | L | P0.exit | Charter §6, HLD-06 |
| [x] | P2.llds.libroot | LLDs Accepted: libroot (10.1 to 10.4) | L | P0.exit | Charter §6, HLD-10 |
| [ ] | P2.m1 | Spike M-1 on the RV2: the built libbe transport measured against HLD-04 §4.12's pass rule | M | P2.k1, P2.messaging | HLD-04 |
| [x] | P2.llvm | Clang and LLD for `riscv64-unknown-kaos`: the patch series but LLVM libc's part, `tools/llvm-kaos` and its cache | M | P2.llds.tools | HLD-10, LLD-10.5 §4.1, §4.2 |
| [x] | P2.toolchain | The sysroot, stages 0–1: crt, LLVM libc's patch, the `sysroot` and `system` sub-builds, `lib/elf`, `runtime_loader` | L | P2.llvm, P2.llds.load, P2.llds.libroot | HLD-10, HLD-12, LLD-10.5 |
| [x] | P2.hw | Hardware objects' P2 half: spec, division, `Part`, `DMA_DIRECT` with `K.49` and quarantine, `Supply`, `LINE_MASK`/`MODERATE` | L | P1.exit, P2.spikes | LLD-02.6, HLD-02 §4.1 |
| [x] | P2.reach | `Contiguous` with reach, the contiguous pool, `WITHIN_REACH`, the attribute pool (`WC`, `Uncached`) | M | P1.exit | LLD-02.4 |
| [x] | P2.memops | `mem SCAN` with the object's references, `DISCARD`, `sv::clear_ad` | M | P1.exit | HLD-02 §4.3, LLD-02.4 §4.19, LLD-06.8 §4.7 |
| [x] | P2.revoke | `badge_revoke` (call 40), with the endpoint's list of its badges; `cap_info` on a `Badge` (D-159) | S | P1.exit | LLD-02.1, HLD-04, LLD-04.3 §3.1 |
| [x] | P2.boundcall | `BOUNDED` calls: the deadline covers the answer too (D-163), with its model | S | P1.exit | LLD-02.2 §4.14, LLD-04.2 §4.1 |
| [ ] | P2.timelines | Timeline-mode `Signal`, `signal_ctl` `ADVANCE`/`POISON` | M | P1.exit | LLD-02.9 §4.3 |
| [ ] | P2.deadline | `Deadline` contexts and lending | M | P1.exit | LLD-02.5 |
| [ ] | P2.budgets | Object budgets enforced; pressure | M | P1.exit | LLD-02.3 §4.13, LLD-02.4 |
| [ ] | P2.stop | The `Stop` capability, the interposer, FP and vector register ops | M | P1.exit, P2.spikes | LLD-02.7 |
| [ ] | P2.s5 | S5 clone: host model with the two-domain and shrink additions | M | M6.done | HLD-02 §7.1; LLD-02.4 §8.2 M-1 to M-4 |
| [ ] | P2.clone | `mem_clone_cow` | M | P2.s5, M9.streams | LLD-02.4 |
| [x] | P2.spikes | S6, S8, S9 host legs | M | M9.done, M10.done | HLD-02 §7.1 |
| [x] | P2.libsys | libsys-host: servers run on the host | L | P2.llds.tools, P2.llds.load, M8.done, M6.done, M7.done, M10.done, M11.done | LLD-12.2 |
| [x] | P2.init | `init`, the loader, syslog_daemon, debug_server | L | P2.llds.start, P1.exit, P2.toolchain, P2.libsys | HLD-03 |
| [x] | P2.messaging | `BMessage`, the libbe transport, loopers, locks and ports, scripting; `tools/kit-abi` with libbe as the first kit | XL | P2.llds.messaging, P2.llds.transport, P2.libsys, P2.revoke, P2.boundcall, P2.toolchain | HLD-04, LLD-04.1 to 04.5, LLD-11.1 |
| [ ] | P2.libroot | libroot's OS layer, signal emulation, spawn, pipes and ptys | XL | P2.llds.libroot, P1.exit, P2.libsys, P2.init, P2.toolchain, P2.storage | HLD-10 |
| [x] | P2.devices | device_manager and libdriver | XL | P2.llds.drivers, P1.exit, P2.hw, P2.reach, P2.toolchain, P2.init | HLD-05, LLD-05.1 to 05.3 |
| [x] | P2.drivers | Console, virtio block, net and rng drivers, `goldfish_rtc` | L | P2.devices, P2.toolchain | HLD-05, LLD-05.4 to 05.6 |
| [x] | P2.kfscore | `lib/kfs`, `lib/unicode`, `mkfs.kfs`, `kfs_check`, `blocksim` with the crash tests and the commit model: all on the host | XL | P2.llds.storage | LLD-06.3, LLD-06.4, LLD-12.5 |
| [x] | P2.fsproto | `libs/fs`, `libs/fsserver`, the vfs with partitions, `/dev`, the boot image's volume, restart of a server | L | P2.llds.storage, P2.drivers, P2.init, P2.toolchain | LLD-06.2, LLD-06.7 |
| [x] | P2.kfsserver | The KFS server: rings, the page cache, the pager; the root volume on QEMU | L | P2.kfscore, P2.fsproto, P2.memops | LLD-06.8, LLD-06.4 |
| [x] | P2.query | Indexes, queries, live queries, notices | M | P2.kfsserver | LLD-06.5, LLD-06.6 |
| [x] | P2.storage | The Storage Kit, and what the servers and the loader do with a volume. With it all of HLD-06 but the other file systems | L | P2.query, P2.messaging | HLD-06 §5.2 |
| [ ] | P2.registrar | The registrar, its MIME database, launcher-built namespaces | L | P2.llds.start, P2.init, P2.storage, P2.messaging | HLD-03 |
| [ ] | P2.defrag | KFS's online defragmenter, with the ageing test | M | P2.storage | LLD-06.4, HLD-06-D14 |
| [x] | P2.pax | `lib/pax`: the attribute archive's reader and writer, against the host's `tar` | S | P2.llds.storage | LLD-06.9 §4.3 to §4.6 |
| [ ] | P2.attrarchive | The lossy-copy check, the `pax` program, the warnings in `cp` and `mv` | M | P2.pax, P2.storage, P2.shell | LLD-06.9, HLD-06-D16 |
| [ ] | P2.shell | A shell on QEMU | M | P2.libroot, P2.storage, P2.init, P2.registrar, P2.toolchain | Charter §9 |
| [ ] | P2.boardkit | The board harness and the SD image's FAT boot part, with the probe card's script: all that needs no board | S | P2.llds.boards, P2.devices | LLD-12.3, LLD-12.4 |
| [ ] | P2.firstboot | The first time on the Orange Pi RV2: its console, the probe card, the harness card, the watchdog, today's kernel, the panic record. Needs the board | S | P2.boardkit | LLD-12.4 §4.10, LLD-12.3 §8.2 |
| [ ] | P2.sdroot | The SD image's KFS root partition (`mkfs.kfs`) | S | P2.boardkit, P2.storage | LLD-12.3, HLD-12 |
| [ ] | P2.k1 | The kernel on the Orange Pi RV2: non-coherent streams, PLIC, 8 harts | L | P1.exit, P2.firstboot, P2.k1drivers | HLD-01, HLD-02 §6 |
| [ ] | P2.k1drivers | The RV2's drivers: clocks and supplies, pinctrl, `k1_gpio`, the UART's quirks, SDHCI, `k1_emac`, `k1_twsi`, the P1 PMIC, `k1_wdt` | XL | P2.devices, P2.hw, P2.reach, P2.firstboot | HLD-05 §6.2, LLD-05.8 |
| [ ] | P2.board | S3, S4 on the RV2; S1 hardware leg on the K1; S6 board leg | M | P2.k1, P2.spikes, P2.hw, P2.reach, P2.devices, P2.k1drivers | HLD-02 §7.1 |
| [ ] | P2.serial | A serial shell on the RV2 | M | P2.k1, P2.shell, P2.k1drivers, P2.sdroot | Charter §9 |
| [ ] | P2.exit | **P2 exit** | gate | P2.clone, P2.board, P2.m1, P2.serial, P2.defrag, P2.attrarchive, P2.deadline, P2.budgets, P2.stop, P2.timelines | Charter §9 |

## P3: Desktop

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [ ] | P3.llds | P3 LLDs Accepted: LLD-G1 to G6 and G8 (theme data); display and input protocols (LLD-05.7); the display drivers' LLDs (virtio-gpu, K1 DPU and HDMI); the PCIe bus manager (LLD-05.9); USB (LLD-05.10); the other file systems (LLD-06.10); LLD-11.3 (add-on ABI); LLD-11.5 (standard commands) | XL | P0.exit | HLD-07 §9, HLD-11 §9 |
| [ ] | P3.sg1 | Spike SG-1: Blend2D against ThorVG on the RV2 (Q-4) | M | P2.k1 | HLD-07 |
| [ ] | P3.display | Display drivers: virtio-gpu; K1 DPU and HDMI | L | P2.devices, P3.llds, P2.drivers, P2.k1, P2.hw | HLD-07, HLD-05 |
| [ ] | P3.appserver | app_server: window protocol, composition, KRender | XL | P3.sg1, P3.display, P2.messaging, P2.timelines | HLD-07 |
| [ ] | P3.sg2 | Spike SG-2: software composition of a 1080p desktop at 60 Hz on the RV2, and whether blur fits (Q-07.4, Q-07.12) | M | P3.appserver | HLD-07 |
| [ ] | P3.themeengine | The theme engine, shared by the decorator and the Kit: the versioned role schema, the canonical theme record and its fuzzed reader, derived depth, named symbols | L | P3.appserver, P3.llds | LLD-G8, HLD-07-D18 |
| [ ] | P3.text | Fonts, `BFont`, text layout | L | P3.appserver, P2.storage | LLD-G4 |
| [ ] | P3.input | input_server and input drivers; keymaps with their shortcut layer | L | P2.devices, P3.llds, P2.drivers, P3.usb, P2.k1drivers | LLD-G5, HLD-07-D21 |
| [ ] | P3.pcie | The PCIe bus manager, QEMU's generic bridge, the K1's host bridge | L | P2.drivers, P2.k1drivers, P3.llds | LLD-05.9, HLD-05 §4.3 |
| [ ] | P3.usb | The USB stack: DWC3/xHCI, EHCI, HID | XL | P2.k1drivers, P3.llds, P3.pcie | LLD-05.10, HLD-07 §6 |
| [ ] | P3.kit | The Interface Kit, with the standard commands, theme roles and symbols | XL | P3.appserver, P3.text, P3.themeengine | HLD-07, HLD-11, LLD-11.5 |
| [ ] | P3.wm | Window management: looks, workspaces, menu-bar modes, the interim plain theme | L | P3.kit | LLD-G6, KD-20, KD-22 |
| [ ] | P3.winmem | The usable area and strip reservation, window memory, tile presets and edge-drag tiling | M | P3.wm, P2.storage | LLD-G6, HLD-07-D16, D17 |
| [ ] | P3.hung | Windows that do not respond: detection, the title state, force quit through the registrar | S | P3.wm, P2.registrar | LLD-G6, HLD-07-D23, HLD-03 §4.5.4 |
| [ ] | P3.tracker | Tracker and Deskbar, with the `BDeskbar` shelf API and its strip reservation, and the question before a copy that loses attributes | XL | P3.kit, P2.storage, P2.attrarchive, P3.winmem | HLD-06, HLD-07, HLD-11-D12 |
| [ ] | P3.foreignfs | FAT32, exFAT and ISO 9660 servers over `libs/fsserver` | L | P2.storage, P3.llds | HLD-06 §4.12, LLD-06.10 |
| [ ] | P3.exit | **P3 exit: the desktop on QEMU and the RV2's HDMI** | gate | P3.input, P3.winmem, P3.hung, P3.tracker, P3.foreignfs, P2.exit | Charter §9 |

## P4: Media and network

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [ ] | P4.llds | P4 LLDs Accepted: LLD-M1 to M6, LLD-09.1 to 09.5, Translated streams and the RISC-V IOMMU | XL | P0.exit | HLD-08, HLD-09 |
| [ ] | P4.sm1 | Spike SM-1 on the RV2 (Q-08.1): the cycle design | M | P2.k1, M8.done | HLD-08 |
| [ ] | P4.q2 | TCP/IP spike: FreeBSD `netinet` behind a shim, lwIP the fallback (Q-2) | M | P2.drivers | HLD-09 |
| [ ] | P4.net | net_server, the socket transport, the Network Kit | XL | P4.q2, P4.llds, P2.messaging, P2.libroot, P2.init, P2.registrar, P2.storage, P2.drivers, P2.k1drivers | HLD-09 |
| [ ] | P4.media | media_server, the Media Kit, the cycle runtime | XL | P4.llds, P2.messaging, P2.timelines, P2.registrar, P4.sm1 | HLD-08 |
| [ ] | P4.audio | Audio drivers: virtio-sound; ES8323 on the RV2 | L | P4.media, P2.devices, P2.drivers, P2.k1, P2.k1drivers | LLD-M3 |
| [ ] | P4.k3 | The BPI-SM10 (K3): boot, APLIC-MSI, the RISC-V IOMMU | XL | P2.k1, P4.llds | HLD-01, HLD-02-D8 |
| [ ] | P4.k3drivers | The K3's drivers: clocks over RPMI, SDHCI/UFS, EQoS, DWC3/xHCI, the DPU and DisplayPort | XL | P4.k3, P2.devices, P3.usb | HLD-05 §6.3, HLD-07 §6 |
| [ ] | P4.k3ring | S1 hardware leg on the K3 | S | P4.k3 | HLD-02 §7.1 |
| [ ] | P4.k3desk | The BPI-SM10 boots to the desktop | M | P4.k3, P3.exit, P4.k3drivers | Charter §9 |
| [ ] | P4.exit | **P4 exit** | gate | P4.net, P4.audio, P4.k3ring, P4.k3desk | Charter §9 |

## P5: Self-hosting

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [ ] | P5.llds | P5 LLDs Accepted: LLD-11.2, LLD-11.4 | L | P0.exit | HLD-10, HLD-11 |
| [ ] | P5.port | The Clang and LLD port, stage 2 on: self-hosting the toolchain on KaOS | XL | P5.llds, P2.exit, P2.toolchain | LLD-10.5 |
| [ ] | P5.build | The toolchain builds a KaOS program on a board | L | P5.port, P4.exit | Charter §5.2, G-6 |
| [ ] | P5.exit | **P5 exit** | gate | P5.build | Charter §9 |

## P6: Visual design and the HIG

| Done | ID | Work item | Size | Needs | Design |
|---|---|---|---|---|---|
| [ ] | P6.survey | The desktop HIG survey Accepted | M | P0.exit | docs/hig/00-survey.md |
| [ ] | P6.proto | Prototypes: candidate designs, the on-demand menu bar (Q-07.10), fresh-install defaults (Q-07.9) | L | P6.survey, P3.exit | Charter §5.5 |
| [ ] | P6.hig | The KaOS HIG and visual design Accepted | M | P6.proto | KD-20, KD-22 |
| [ ] | P6.importer | The theme importer in its own domain: packages, contrast checks, palette import and export; Use, Save and Cancel in Appearance | L | P6.hig, P3.exit | LLD-G8, HLD-07-D19 |
| [ ] | P6.effects | Blur, translucency and motion as separate switches, dropped under Reduce settings or a missed frame | M | P6.hig, P3.sg2 | HLD-07-D20 |
| [ ] | P6.theme | The default theme implemented, shipped as a package through the importer | L | P6.hig, P6.importer | HLD-07 |
| [ ] | P6.users | Tested with users | M | P6.theme, P6.effects | Charter §5.5 |
| [ ] | P6.exit | **P6 exit: the release candidate follows** | gate | P6.users, P4.exit, P5.exit | Charter §9 |

## Deferred work

One row per piece of a design that a finished item left to a later one. `Lands in` is the
row that does it; close the tracker (`closed`) in the commit that ticks that row.

| Tracker | Status | Deferred from | What | Lands in |
|---|---|---|---|---|
| D-1 | closed | M1.entry | `_secondary_start`, the start blocks and the trampoline root (LLD-01.1 §3.5, §4.7), written where they can be tested on several harts. Done: harts.cpp and entry.S; `boot-qemu-smp` on 4 and 8 harts, Sv39 and Sv48 | M3.harts |
| D-2 | closed | M1.entry | The stand-in `kernel_trap_entry` in `entry.S`, which reports like `early_trap`, replaced by LLD-01.2's vector. Done: `entry.S` installs `trap_entry` (trap.S) with `sscratch` = 0 | M2.trap |
| D-3 | closed | M1.entry | `kernel_main` is a stub that prints where it runs and parks; the boot order of LLD-01.1 §4.6 steps 1–3 replaces it, linking the boot facts into the kernel and retiring the `kernel.facts-undefined` test | M1.console |
| D-4 | closed | M1.entry | The QEMU smoke tests `kernel.entry-qemu.*` (a fixed 5 s timeout, the stub's output line) replaced by `boot-qemu-1` through the runner | M1.qtest |
| D-5 | closed | M1.entry | A test of `secondary_main`'s self-stop (`status = 0xBAD`, `HART_CLASS_MISMATCH`). The K3 never exercises it: the vendor tree's A100 harts lack `h` and list the same vector extensions as the X100s, so check 5 of LLD-01.6 §4.5 rejects them before they are started. The test must force a mismatch, such as a debug `kaos.test.*` option faking `vlenb` on one secondary. Done: `kaos.test.fake_mismatch=`, `smp-class-vlenb.qtest` and `smp-class-asid.qtest` | M3.harts |
| D-6 | closed | M2.barriers | `cache::probe()` (LLD-01.3 §4.7, §4.8): the CMO and `PBMT` probes under a trap guard, `senvcfg`, and `set_facts` from the boot facts; until then the facts stay at their defaults (no `Zicbom`, coherent). Done: `cache_probe` (trap.cpp) runs each CMO and the `Svpbmt` load under the `.ex_guard` trap guard, writes `senvcfg` and reads it back, and `kernel_main` passes the result to `set_facts`; on the boot hart only (D-39) | M2.trap |
| D-7 | closed | M2.barriers | The support page's `dma_fence`, `user_cbo`, `cbom_block` and `cboz_block` words (LLD-01.3 §2.5) | M5.calls |
| D-8 | closed | M2.barriers | The probe tests on QEMU with `zicbom`, `zicboz`, `svpbmt` on and off, U-mode `cbo.inval` faulting and `cbo.clean` per `user_cbo` (LLD-01.3 §8.6). Done: `init.qtest` and the `probe-*` tests (LLD-01.3 §8.6) | M5.first |
| D-9 | closed | M2.barriers | Crucible-Host's cache operations go to a hook with a simple log; LLD-01.8's recorder and DMA model replace it, and the cache-model test of LLD-01.3 §8.4 runs against them. Done: the recorder and `DmaModel` replaced the hook; the Stream and libdriver half of §8.4 is D-10's | M2.host |
| D-10 | closed | M2.barriers | The non-coherent virtio handover recorder and its QEMU test (LLD-01.3 §8.4) | M9.virtio |
| D-11 | open | M2.barriers | The K1 board tests: PDMA copy and the weaker fence (LLD-01.3 §8.4, Q-LLD-01.3.1), and the litmus runner's board results | P2.k1 |
| D-12 | closed | M2.barriers | Instruction-fetch sync across harts: the shootdown's `ICACHE` flag, `mem SYNC_ICACHE`, and the cross-hart code patch test (LLD-01.3 §4.9, §8.5) | M6.faults |
| D-13 | closed | M2.barriers | Rule A-2 (every atomic names its order, no `seq_cst`) at the source level: the clang-tidy check `kaos-atomic-explicit-order` (LLD-01.3 §4.4) | B.checks |
| D-14 | closed | M1.frames | The kernel's frame world (records through `KVA_FRAMES`, frames through the direct map); `boot_alloc_init` with the exclusion list from the boot facts; `frame_table_map` through the kernel mapping, `frame_table_fill`, closing the boot allocator; `g_mags` and the panicking wrappers (LLD-02.4 §4.1, §5.2) | M1.ktables |
| D-15 | closed | M1.frames | `frames_total` and `frames_free` in the support page with `K.60`'s sequence protocol (LLD-02.4 §4.1 step 4) | M5.calls |
| D-16 | closed | M1.frames | The holding units of LLD-02.4 §4.2 (`hold`, `drop`, `map_ref`, `map_unref`, `free_frame` with `note_frame_free`, and `note_frame_alloc` on reuse), their overflow refusal and its test, and `set_alloc_fault`. Done: `units.hpp`, `vm_test`'s `count_limit` and its control; the test platform's frames have the hooks | M6.objects |
| D-17 | closed | M1.frames | Scenario M-7 (magazine flush against merge against another core's refill) with a checked frame world (LLD-02.4 §8.2). Done: `mm.m7` with two flaws | M6.objects |
| D-18 | open | M1.frames | `dma_low_limit` in the boot facts from the buses' `dma-ranges`, so the K1 gets its `Low` zone (LLD-02.4 §4.4; LLD-01.6 has no such fact yet) | P2.k1 |
| D-19 | closed | M1.frames | The QEMU boot frame accounting test (LLD-02.4 §8.3): `frames_total` against the devicetree less the reservations, `frames_free` after boot; 1 hart, 512 MiB and 4 GiB, Sv39 here, the other variants with M12.variants | M1.qtest |
| D-20 | closed | M2.host | `kaos::core::enter` replaces Crucible-Host's stand-in upcall, with LLD-01.2's `Frame` and causes; `kernel/core/crucible.hpp`'s free functions route to `current_machine()`; the `kaos_core_host` targets and the architecture link check (LLD-01.8 §4.12). Moved from M2.trap: the core's `enter` comes with the core's threads; M2.trap gave `Frame`, `Cause` and `decode` in `trap.hpp`, which build for the host. Done: `kernel/core/enter.hpp`; the core is templates over a platform, so no free functions (LLD-01.8 §4.14) | M5.threads |
| D-21 | closed | M2.host | Crucible-Host's user threads and scripts, `resume_user` binding by entry `pc`, `user_copy` and its injected faults (LLD-01.8 §4.5, §4.9); the threaded mode, `host.threaded.smoke`, and the `direct_syscall` hook (§4.11). Done: `user.hpp`, `run_threaded`, `DirectThread`, `threads_test` (LLD-01.8 §4.14) | M5.threads |
| D-22 | closed | M2.host | Crucible-Host's checked mode and `kaos_core_host_checked` (LLD-01.8 §4.10) | M7.models |
| D-23 | closed | M2.host | The kernel's `sv/` table code built into Crucible-Host; TLB checks T4 (ASID rollover) and T5 (kernel mappings) and `host.asid.rollover` (LLD-01.8 §4.4, §8) | M3.tables |
| D-24 | closed | M4.arenas | The pin half of LLD-02.3 over `lib/object`'s table: `try_pin`, `unpin`, `add_ref`, `release_ref`, `create` (§4.4), destroy parts 1 and 2 with `arena_give` and `arena_retire`, `Pinned`, and `lookup`, `install`, `cap_close`, `cap_attenuate`, `cap_copy` composed from `resolve` and the `table_*` halves; §5.1's `load32`, `fetch_add32`, `pin_limit`; the §6 rows that need a pin | M4.pins |
| D-25 | closed | M4.arenas | Scenarios O-7 (the table seqlock, with `TableFlaws`' `lookup_no_reread` and `install_w0_first` as its flaws) and O-8 (stale close) on the checker (LLD-02.3 §8.2). Done: `obj.o7` (SC and weak) and `obj.o8` in `tests/model/object/objects.cpp`, with `lookup_no_reread`, `install_w0_first`, a reader without acquire and `close_releases_unpinned` as flaws (LLD-02.3 §5.6) | M4.models |
| D-26 | closed | M4.arenas | The kernel's object bring-up: each arena's 1 GiB window in `KVA_ARENAS` committed for `profile()`'s capacities, the profile's `G` and `D` from the boot facts, `kaos.arena.<kind>=N` and `/chosen/kaos,arena-<kind>`, `check_profile()` failures as panics, the platform report lines, the per-core koid blocks; the M4 boot self-test (LLD-02.3 §4.15, §8.3). Done: `objects.cpp`; `objects.qtest` and `arena-profile.qtest` | M4.boot |
| D-27 | closed | M4.arenas | LLD-02.3 §8.1's domain tests: the 1 000-deep and fan-out-50 reaps on a 16 KiB stack, objects outliving their maker, the counted-rights endpoint cycle, and the §4.16 debug-check controls | M11.death |
| D-28 | closed | M4.pins | `CheckedWorld` and `SCWorld` gain `sync::World32` (32-bit locations) and `pin_limit()`, so `kernel.hpp` runs on the checker; S2's scenarios (O-1 to O-4) and O-5, O-6 on `Kernel` at the production layout, with `PinFlaws` and `LifeFlaws` as their flaws (LLD-02.3 §5.5, §8.2). Done: `CheckedWorld` and `SCWorld` are `World32` with `pin_limit()`; the checker models acquire and release fences and 32-bit lanes (LLD-02.8 §5.6); O-1 to O-6 run on `Kernel` at the production layout with `PinFlaws` and `LifeFlaws` (LLD-02.3 §5.6) | M4.models |
| D-29 | closed | M4.pins | LLD-02.3 §4.16's debug-build checks in the kernel's world: per-core `pins_held`, the step's `(object, count)` array against `kP`, `max_pins` in the header's `meta` word, lock ranks; on for the M4 boot self-test. Done: `debug.hpp`; `object_boot_test` and `objects.qtest`'s controls. The block and wait points are D-87 | M4.boot |
| D-30 | closed | M4.pins | The object lock (LLD-02.3 §7.1): a 32-bit ticket lock in the header's `lock` word, since the world's lock is 64-bit; first needed by the `Domain` life lock. Done: `lib/object/lock.hpp` (LLD-02.3 §5.8) | M5.threads |
| D-31 | closed | M4.pins | The `Domain` kind's hooks for `Kernel` (`domain_table`, `domain_live`, `charge`, `uncharge` with §4.13's counters) and its body (LLD-02.3 §3.6, §5.5). Done: `domain.hpp`, `threads.hpp` (LLD-02.3 §5.8) | M5.threads |
| D-32 | closed | M4.pins | LLD-02.1's call table gives `cap_close` only `a0 h`, but LLD-02.3 §4.9 closes with a `DESTROY` flag: add the flags argument to the ABI | M5.calls |
| D-33 | closed | M1.ktables | `sv/`'s user-space interface (LLD-01.5 §5.2) beside `ktables.hpp`; `g_upper_sealed` set at boot step 13 and the debug check at every `space_create` that a user root's kernel entries equal the kernel root's (`sv_upper_half`, LLD-01.5 §4.8, §8) | M3.tables |
| D-34 | closed | M1.ktables | Boot step 9's per-core areas for every usable core and core 0's move to its per-core stack (`switch_stack`, LLD-01.1 §3.3, §4.6). Done: `percore_init`; ktest `space/percore_areas`; `boot-qemu-stack-guard` | M3.harts |
| D-35 | closed | M1.ktables | `kernel_main` parses the devicetree and applies the span with no `Report`, and prints through the legacy SBI console: the console of steps 1 and 10, the boot lines, and the report entries `parse` and `apply_span` give (RAM_DROPPED, RESERVED_IGNORED...) | M1.console |
| D-36 | closed | M1.ktables | `kernel.memory-qemu.*` (the memory line and its self-test) move to `tools/qemu-run` with `boot-qemu-1`, as `kernel.entry-qemu.*` do | M1.qtest |
| D-37 | closed | M1.ktables | `frames_total` and `frames_free` into the support page (LLD-02.4 §4.1 step 4, LLD-02.1 §4.9) | M5.calls |
| D-38 | closed | M2.trap | The core's side of the exits (LLD-01.2 §4.4, §5): `exit_to_user(Core&, Thread&, ExitKind)` over the core's thread, with step 1 (`ctx_enter` for a thread that is not the core's last), step 2 (the `satp` switch) and `cur_frame`; `enter` replaces `set_enter`'s self-test upcall; vector areas past one frame (`vlenb` > 128) taken contiguous at `thread_create` (§3.4); the trap self-test's three threads become real threads. Done: LLD-01.2 §4.15; QEMU's V stops at VLEN 1024, so the contiguous area is tested on the host | M5.threads |
| D-39 | closed | M2.trap | Per hart: `trap_init` with each core's own stacks and emergency stack, `cache_probe` and the probe facts' agreement rule (LLD-01.3 §4.7 step 4), `probe_vlenb` against the boot hart's (the two-core lazy-restore test moved to its own tracker: it migrates a thread). Done: `hart_probe` and `compare_probes` on every hart | M3.harts |
| D-40 | closed | M2.trap | §4.4 step 4: the exit answers a pending shootdown (`tlb_answer_remote`) before `sret`, and the idle loop's check (§4.5) Done: `exit_to_user`, the idle loop and every lock spin call `answer_remote` | M3.shoot |
| D-41 | closed | M2.trap | The timer interrupt among the round trip's trap kinds (LLD-01.2 §8 Register round trip). Done: the self-test's program fills every register and spins until the compare fires; the frame and the dump after the full exit match, with the `kaos.flaw=8` control (LLD-01.2 §4.14) | M2.timer |
| D-42 | closed | M2.trap | `copy_in`'s resolve-and-retry loop over `resolve_user_fault` (§4.7) and the user-copy test into an unbacked `Zero` page. Done: `copy_with_faults`; the calls' self-test and `vm_test` copy into pages that are not there | M6.objects |
| D-43 | closed | M2.trap | The fault message's words from the frame and `Cause` (§4.11), `REGS_GET`/`REGS_SET` over `frame_user_view_*` (FP and vector writes are P2.stop's) | M10.debug |
| D-44 | closed | M2.trap | The restart test: a thread in `addr_wait` stopped and resumed re-issues the call (LLD-01.2 §4.6, §8) | M10.debug |
| D-45 | closed | M2.trap | `kernel.trap-qemu.*` and their controls move to `tools/qemu-run` beside `boot-qemu-1` | M1.qtest |
| D-46 | closed | B.qemu | The CTest resource spec (`tests/ctest-resources.json`, `KAOS_QEMU_JOBS`, `harts / 2` slots a test) and the `qemu-long` nightly run (LLD-12.6 §4.9, §7). Done: the superbuild writes `<build>/ctest-resources.json` (`qemu_slots`, `KAOS_QEMU_JOBS`, at least 4) and sets `CTEST_RESOURCE_SPEC_FILE`; each QEMU test takes `harts / 2` slots; `tools/ci --nightly` runs `qemu-long` (LLD-12.6 §4.16) | B.ci |
| D-47 | closed | B.qemu | The `images` sub-build makes `bootfs-<stem>.img` for each manifest a `.qtest` names, and `kaos_add_qemu_test` passes it as `--bootfs` (LLD-12.6 §4.5) | M1.bootfs |
| D-48 | closed | B.qemu | `tools/lldb/kaos.py` and `tools/gdb/kaos.gdb`: `kaos-early`, `kaos-late`, `kaos-cores`, `kaos-threads`, `kaos-log` (LLD-12.6 §4.11) | M10.debug |
| D-49 | closed | B.qemu | `tests/qemu/selftest.qtest` (`KTEST-END kernel … fail=0`, control `kaos.test.inject_failure=1`) and `release-boot.qtest` once the kernel runs its `ktest` cases at boot (LLD-12.6 §4.7, §8) | M1.qtest |
| D-50 | closed | M3.tables | Page tables charged to the domain's budget: LLD-02.4's `TableAlloc` in place of `frame_alloc` in `kspace.cpp`, and the tables of a failed `map` kept charged until the space dies (LLD-01.5 §4.3, Q-LLD-01.5.2). Done: `FrameTables` charges the space's domain | M6.objects |
| D-51 | closed | M3.tables | The remote halves: `Platform::shootdown` and `flush_all_others` (they panic on core 0 now); `tlb_checks` (10⁵ random operations, T1–T5 with one control each), `shoot_no_deadlock`; decide whether the rollover's eager remote `FLUSH_ALL` stays, since the join fence already keeps T4, and restate the T4 controls of LLD-01.5 §8 and LLD-01.8 §8 accordingly. (`tlb_stress_qemu` moved to M6.tlbstress: it needs user threads and `vm_*`.) Done: the protocol, `tlb_checks` with five controls, `shoot_no_deadlock`; the eager `FLUSH_ALL` stays (LLD-01.5 §5.6), the T4 controls restated | M3.shoot |
| D-52 | closed | M3.tables | The ASID width probed on each secondary and a disagreeing hart stopped; `ASID_BITS` in LLD-01.6's report (`asid_probe_qemu`). Done: `hart_probe`; `smp-class-asid.qtest`; `boot-qemu-smp` checks 16 | M3.harts |
| D-53 | closed | M3.tables | `sv::clear_ad` (LLD-01.5 §5.2), for LLD-02.4's P2 `SCAN`. Done: it takes `W` and `D` from the leaves of a range; `sv_test`'s `large_split`, and `SCAN` with `CLEAR` in `paging_test` and `pager.qtest` | P2.memops |
| D-54 | closed | M1.console | Entropy at boot: the `seed` CSR probe, `rng-seed`'s bytes, timer jitter, the `ENTROPY` report entry and its place in the `platform:` line, and `__stack_chk_guard` reseeded from it (HLD-01 §4.12, LLD-01.6 §3.4, LLD-12.6 §4.2). Done: `entropy.cpp` (LLD-01.6 §5.2) | M5.first |
| D-55 | closed | M1.console | The panic path's console: SBI DBCN if present, else the UART's registers directly, ignoring the console lock and leases (HLD-01 §4.11); `kpanic` still writes through the legacy SBI console. Done: `console::panic_write` | M10.panic |
| D-56 | closed | M1.console | The console lease: once the console driver holds the UART, the kernel stops its UART writes and keeps only the log ring (HLD-01 §4.11, R-01.12) | M9.leases |
| D-57 | open | M1.console | The K1 UART: the unit-enable bit and the 4-byte stride checked on the RV2 (HLD-01 §4.11, K1 spec 11); the console line's `KaOS` banner seen on the board | P2.k1 |
| D-58 | closed | B.checks | The TSan tree green: `lib/check`'s fibers switch stacks without `__tsan_create_fiber`/`__tsan_switch_to_fiber`, so `check.fiber.drop-no-leak` and the `model-short` cases `s1.early-timeouts`, `s2.counted.flaw.drain-in-part1`, `s2.counted.flaw.skip-part2-on-last-unpin`, `s2.d8-retire.counted` and `s2.weak.counted` crash under TSan (they did before B.checks). Done: `__tsan_create_fiber` per run and `__tsan_switch_to_fiber` at every switch; the TSan tree passes, `model-full` included (LLD-12.6 §4.16) | B.ci |
| D-59 | closed | B.checks | `check-regimes` rule 4 on `user-p1`'s compile commands (`-ffreestanding` on regime S), registered once `user-p1` builds an object (LLD-12.6 §4.14). Done, with the control `check-regimes.control-user` (LLD-12.6 §4.17) | M5.first |
| D-60 | closed | M1.qtest | `tests/qemu/release-boot.qtest`: the release kernel boots `init` and reaches `KAOS DONE status=0` on every configuration, with its `debug-kernel` control (LLD-12.6 §8, §4.15); `release.qtest` holds the no-`KTEST` half until then | M12.variants |
| D-61 | closed | M2.timer | Each core's `CoreClock` in its core record (LLD-02.5 §3.5's `armed`), with `timer_init` and `sie.STIE` on every hart; core 0's is a static until then (LLD-01.2 §4.14). Done: `core_clock()` at offset 2624, `timer_init` on each hart; the debug kernel fires each secondary's compare | M3.harts |
| D-62 | closed | M2.timer | The support page's `timebase_hz`, `ticks_to_ns_mult` and `ticks_to_ns_shift` (LLD-02.1 §4.9, offsets 0x028-0x038) from `core_clock().clock()` (LLD-01.2 §4.14) | M5.calls |
| D-63 | closed | M2.trap | The two-core lazy-restore test: a thread migrating A → B → A with an FP change on B sees it on A (LLD-01.2 §8); needs placement. Done: `sched.qtest`, with its control (LLD-02.5 §5.2) | M5.sched |
| D-64 | closed | M3.plic | `ipi_all_pairs` on `aia=aplic-imsic`: IPIs through the IMSIC (`IMSIC_SETEIPNUM_LE`, LLD-01.4 §4.6.1, §8) | M9.aia |
| D-65 | closed | M3.plic | `intc_destroy_race`: destroying a `Line` while it fires leaks no pin (LLD-01.4 §8); needs `Line` objects | M9.leases |
| D-66 | closed | M3.plic | `intc_virtio_qemu`: a user-space virtio-blk test driver's interrupts (LLD-01.4 §8) | M9.virtio |
| D-67 | closed | M5.sched | `qemu.sched.realtime-denied` (`sched_create` at priority 200 without the right, LLD-02.5 §8): a user call | M5.calls |
| D-68 | closed | M5.sched | `qemu.sched.exit-word`: `wait_for_thread` returns for an exit and for a kill (LLD-02.5 §8); exit wakes `addr_wait` waiters. Done: `qemu.addr`, `addr_test` `exit_word` | M8.addr |
| D-69 | closed | M5.reclaim | The reclaim thread's guaranteed budget, 5 % of the core per 10 ms (LLD-02.3 §4.7, LLD-02.5 §4.8) | M11.budgets |
| D-70 | closed | M5.first | The start test's `log_ring` handle (`kaos_start_info.log_ring`, LLD-02.1 §4.8, §8): the log ring is LLD-02.7's. Done: `qemu.init` maps and reads it | M10.panic |
| D-71 | closed | M6.faults | The host test "Shrink"'s loan half: pages loaned, shrink, loaned frames `Draining`, freed at unloan (LLD-02.4 §8) | M9.streams |
| D-72 | closed | M6.faults | The host test "Sealed after destroy": kill A (LLD-02.4 §8); needs the domain reap | M11.death |
| D-73 | closed | M6.models | M-5's loan-end leg (LLD-02.4 §8.2) | M9.streams |
| D-74 | closed | M6.done | The QEMU test "Ring between domains on sealed memory, then kill the owner" (LLD-02.4 §8.3); needs rings and the reap | M11.death |
| D-75 | closed | M7.done | The QEMU test "Faults": a client faulting with a fault endpoint bound, verdict `RESUME` (LLD-02.2 §8) | M10.debug |
| D-76 | closed | M7.done | The QEMU test "Deaths"' kill of the server mid-call (LLD-02.2 §8); needs the reap | M11.death |
| D-77 | closed | M8.rings | `ring.peer-kill`: the consumer's domain killed while the producer sleeps (LLD-02.9 §8) | M11.death |
| D-78 | closed | M2.barriers | The host "Cache model" test over libdriver and the kernel's `Stream` code (LLD-01.3 §8.4). Done: `driver.cache` and `driver.cache_kernel` (H1), with four controls | P2.devices |
| D-79 | open | M2.trap | FP and vector register writes bumping the save serial (LLD-01.2 §4.9) | P2.stop |
| D-80 | closed | M10.debug | `qemu.dbg.suspend-resume` (libroot `suspend_thread`/`resume_thread`) and `qemu.dbg.signal-frame` (`sigreturn`) (LLD-02.7 §8). Done: `suspends()` in `qemu.kernelkit`, and `sig.frame` in `qemu.signals` (LLD-10.2 §8) | P2.libroot |
| D-81 | open | P2.storage | Storage tests that need the registrar's MIME database and launcher-built namespaces (HLD-06 §7) | P2.registrar |
| D-82 | closed | M3.tables | `sv::dmap_remove_block`/`dmap_restore_block` (LLD-01.5 §5.2), for LLD-02.4's attribute pool. Done: `ktables.hpp`, `ktables_test`'s `dmap_block` | P2.reach |
| D-83 | open | M2.barriers | The weaker fence's 10⁶ runs and the litmus results on the K3 (LLD-01.3 §8.4) | P4.k3 |
| D-84 | open | P4.audio | The 5 ms glitch test while the board builds LLVM on every core for an hour (HLD-08 §7) | P5.build |
| D-85 | closed | M1.entry | `boot-qemu-lottery` (LLD-01.1 §8): a tiny test firmware releases every hart into `_start` at once; one banner, `lottery=4` reported. Done: `release-all.S`, `boot-qemu-lottery.qtest` | M3.plic |
| D-86 | closed | M3.harts | The secondaries' `wfi` loop at the end of `secondary_main` replaced by joining the scheduler (LLD-01.1 §4.7). Done: every hart ends its boot in `schedule`; the wait is `KernelPlatform::idle` | M5.sched |
| D-87 | closed | M4.boot | `step_end()` before a thread blocks or parks, on entry to every wait, and at a `Restart` (LLD-02.3 §4.16 rules 3 to 5). Done: in `block`, `schedule` and `exit_to_user` | M5.sched |
| D-88 | closed | M3.plic | `INTC_STRAY`: each core's `stray` and `claims` counts, printed at a `debug` request (LLD-01.4 §5.3) | M10.debug |
| D-89 | open | M3.shoot | `kaos.shootdown=sbi`: SBI `RFENCE` in place of the IPI, to measure one against the other (LLD-01.5 §4.7, Q-LLD-01.5.4) | P2.k1 |
| D-90 | closed | M5.calls | A call whose user buffer another thread unmaps part way leaves the kernel sound (LLD-02.1 §8's pointer row, its control): needs `vm_unmap`. Done: `qemu.vm`: a buffer mapped and unmapped under `thread_info` | M6.objects |
| D-91 | closed | M5.calls | The calling convention of the short-frame calls: `sp`, `gp`, `tp`, FP and vector survive, every clobbered register is the caller's or zero, and the control that skips the zeroing (LLD-02.1 §8). Done: `qemu.ipc`: `call_with_regs`, with the control `short-frame` | M7.call |
| D-92 | closed | M5.calls | `thread_create`'s message page (`msg_memory`, `msg_page`): `UNSUPPORTED` until then (LLD-02.1 §4.2, LLD-02.2). Done: `thread_create` holds the page; `qemu.ipc` | M7.call |
| D-93 | closed | M5.calls | `log_write` into the log ring, not straight to the console (LLD-02.7). Done: `qemu.init` finds its own line in the ring | M10.panic |
| D-94 | closed | M6.objects | The frames of a domain's capability table charged to it (LLD-02.3 §3.5, LLD-02.4 §4.14). Done: `CapTable::domain` (LLD-02.3 §5.10) | M6.spawn |
| D-95 | open | M6.faults | The cross-hart code patch test with harts calling the function while it is stored to, and its control without the IPI (LLD-01.3 §8.5): QEMU's translator gets this wrong | P2.k1 |
| D-96 | closed | M5.first | `boot_secret`, the 64 bits `addr_wait`'s buckets are hashed with (LLD-02.9): derived from the boot key in `entropy.cpp` before `entropy_hand_over` wipes it. Done: `entropy_wait_secret` | M8.addr |
| D-97 | closed | M5.first | The first program's thread bound to the message page the kernel maps for it (`kaos_start_info.msg_page`, LLD-02.1 §4.8). Done: `first.cpp`; `qemu.ipc`'s first program calls and receives | M7.call |
| D-98 | closed | M7.call | `READABLE` posted to an endpoint's wait-set registrations when a call or notice is queued (LLD-02.2 §4.10). Done: `wait_test` `readable`, `qemu.waits` | M8.signals |
| D-99 | closed | M7.call | The QEMU test "Entries and switches": exactly 2 entries and 2 switches per round trip, with the control that wakes without `Sync`; and "Echo"'s control, a server that replies 31 words (LLD-02.2 §8.3) | M7.timing |
| D-100 | closed | M8.signals | A domain's `ENDED` posted to its registrations when it is reaped (LLD-02.9 §4.1); until then a watcher gets only `DEAD`, at the record's end | M11.death |
| D-101 | open | M5.sched | Stealing: an idle core takes a thread from the longest queue (LLD-02.5 §4.7, Q-LLD-02.5.3) | P2.deadline |
| D-102 | closed | P2.llds.tools | HLD-03 §4.4.2's namespace table has no `/apps` row: may a confined application see the other installed applications? (the owner's choice) | P2.llds.start |
| D-103 | closed | P2.llds.load | What the loader needs of LLD-06.2 (Q-LLD-03.3.2): `REDEEM` by a badge's koid, `data_version`, `UNSTABLE`, the `vfs` handing the loader its sessions, `EXECUTE` Done: LLD-06.2 | P2.llds.storage |
| D-104 | open | P2.llds.load | Measure the launch time and BLAKE3 on the RV2 (Q-LLD-03.1.2, Q-LLD-03.3.3, Q-LLD-03.3.5) | P2.serial |
| D-105 | closed | P2.llvm | Patches 0006 and 0007 (compiler-rt, libc++) are compiled for KaOS and tested with the sysroot; 0007 has only been preprocessed, 0006 not run | P2.toolchain |
| D-106 | open | P2.llvm | Patch 0005 (LLVM Support without `fork`) is compiled for KaOS; no build of it exists yet | P5.port |
| D-107 | closed | P2.llds.libroot | What libroot needs of LLD-06.2 (LLD-10.1 §5.3): `walk`'s four results, node info, `APPEND`'s offset, exports that may be redeemed many times Done: LLD-06.2 | P2.llds.storage |
| D-108 | closed | P2.llds.libroot | The crash report's LLD: no fault forwarding, slot 12 `debug`, exit code `KAOS_EXIT_SIGNALED + n` (LLD-10.2) | P2.llds.start |
| D-109 | closed | P2.llds.libroot | `doorbell CREATE`'s manager handle with `GRANT`: ABI, kernel, golden file, a test that passes a pipe's read end on (LLD-10.4 §3.3) | P2.libsys |
| D-110 | open | P2.llds.libroot | Stop and continue, `SIGTTIN` and `SIGTTOU`; FreeBSD `sh` without `longjmp` from its handler and with `SETPGROUP` (LLD-10.2 §4.4, §4.8, LLD-10.3) | P2.shell |
| D-111 | open | P2.llds.libroot | Writable private file mappings by `CLONE_COW` in place of a copy (LLD-10.1 §4.6) | P2.clone |
| D-112 | closed | P2.llds.libroot | Patch 0009, Scudo for KaOS; libc++'s localization on LLVM libc (LLD-10.1 §4.1, Q-LLD-10.1.2) | P2.toolchain |
| D-113 | closed | P2.libsys | The fake programs `fake_block`, `fake_console` and `fake_display`, and `kaos_host_io.h` with the hold on the clock (LLD-12.2 §4.9): their protocols have no LLD yet Done: `fake_block` with `block.durable`, `kaos/syshost/host_io.h`; `fake_console` is `tests/h3/uart.hpp` under `uart16550`; the display is D-156, `host-run`'s input D-157 | P2.drivers |
| D-114 | closed | P2.libsys | `@startup` stubs: the program named in the startup block (LLD-12.2 §4.2); `tools/host-run` starts `init`, with arguments and a console (§5.3) | P2.init |
| D-115 | open | P2.libsys | libroot's POSIX functions under other names on the host, by one forced header, and `check-host-symbols` over libroot (LLD-12.2 §4.6). Moved from P2.libroot: the layer's own tests run on QEMU (`libroot`, `suite`, `llvm-libc`, `files`, `signals`, `children`, `pipes`, `terminal`), and until the shell's programs no source that is tested on the host calls it. It needs KaOS's generated POSIX headers on the host, a `kaos_this_tcb` there, and C for the layer's assembly | P2.shell |
| D-116 | closed | P2.toolchain | libroot's tests of LLD-10.1 §8 that are not there yet: `thread.life`, `clock` over 4 harts, FreeBSD's and LLVM libc's own tests, `strerror` over every code (Q-LLD-10.1.1). Done: `thread.life`, `clock` in `qemu.libroot` (controls `life`, `torn`), `qemu.suite` (193 files of FreeBSD's), `qemu.llvm-libc` (649 of LLVM's), each with the list of what fails and why, and `strerror` in `check-sysroot`. They found: threads killed at their end counted out twice; `/dev/null` refused to a program without devices; streams that lost errors; and in the kernel, dead objects that used up the slots of all (LLD-02.3 §4.7) and page tables left behind by every new address (LLD-02.4 §4.15) | P2.libroot |
| D-117 | closed | P2.toolchain | The launch library's full `Request`, `prepare` and `start`, mounts and descriptors, and the `launch.*` and `spawn.fds` tests (LLD-03.1 §5.1, §8); the QEMU tests' `launcher` program gives way to `init` | P2.init |
| D-118 | closed | P2.toolchain | `runtime_loader` finds libraries through directories held with `EXECUTE`, not only among the boot files; `KAOS_LIBRARY_PATH` (LLD-10.5 §4.6). Done: `qemu.kfs` `kfs-libraries` | P2.storage |
| D-119 | closed | P2.toolchain | A scheduling context per priority in use; Scudo, `munmap` and `madvise` give single pages back with `mem DISCARD` (LLD-10.1 §4.6, §4.7). Done: `thread/priority.cpp` over `<kaos/priority.hpp>`, also for a child's first thread; `madvise` and partial `munmap` discard, and Scudo's patch lets it release. Tested in `qemu.priorities` (control `one-context`), `qemu.libroot` and `qemu.children` | P2.libroot |
| D-120 | open | P2.toolchain | Nightly: two builds in different directories give identical sysroots (LLD-10.5 §8); `check-licences` over `third_party/MANIFEST` (HLD-12 §4.4) | P2.exit |
| D-121 | open | P2.toolchain | Link test: the unmodified objects of HLD-10's listed programs find every symbol in libroot (LLD-10.1 §8) | P5.port |
| D-122 | open | P2.llds.start | The file panel's protocol, in `registrar_ui` (LLD-03.4 §1, LLD-03.5 §4.7) | P3.llds |
| D-123 | open | P2.llds.start | A call that sets a domain's frame and object budget (LLD-02.1, LLD-03.2 §4.7) | P2.budgets |
| D-124 | open | P2.llds.start | The authority `FIXED_HIGH` and the ceiling below it in `check_config` (LLD-03.6 §4.1): today any program can starve the system from priority 191; the `device_manager` then gives it to its drivers | P2.budgets |
| D-125 | open | P2.llds.start | Group fairness: one scheduling entity for each context on each core, and no fresh start for a chain of short-lived threads (LLD-03.6 §4.7, Q-LLD-02.5.5) | P2.deadline |
| D-126 | closed | P2.llds.start | `-fno-omit-frame-pointer` as the KaOS default in Clang (LLD-10.5 §2.1, LLD-03.7 §4.3) | P2.init |
| D-127 | closed | P2.llds.start | The kernel panics with `INIT_ENDED` when the first domain ends (LLD-03.2 §4.1) | P2.init |
| D-128 | open | P2.llds.start | The service table's part on the volume (LLD-03.2 §4.5): the test `init.addon`, a start without the user's add-ons. `init`'s half and the registrar's service starter are done | P2.registrar |
| D-129 | closed | P2.llds.start | `RESET` and `POWER_OFF` on the `device_manager`'s control signal (LLD-03.2 §4.8). Done: `manager.power` (H3) | P2.devices |
| D-130 | open | P2.llds.start | Reset by the watchdog and power-off by the PMIC on the RV2, for D-129 (LLD-03.2 §4.8) | P2.k1drivers |
| D-131 | closed | P2.llds.start | What LLD-04.x must give the registrar: the badge a message came on, a messenger over a given endpoint (Q-LLD-03.4.2) | P2.llds.messaging |
| D-132 | closed | P2.llds.start | What LLD-06.2 must give: a `KAOS_BADGE_INIT` badge as a session, the system namespace, an export of one file, the directory of a ref (Q-LLD-03.4.2) Done: LLD-06.2 | P2.llds.storage |
| D-133 | open | P2.llds.start | Live attach for a debugger, on the interposer (LLD-03.7 §4.6) | P2.stop |
| D-134 | open | P2.llds.start | Measure frame pointers on the X60; above 2 %, only the system keeps them (Q-LLD-03.7.1) | P2.serial |
| D-135 | closed | P2.init | What the system's servers needed a volume for. Done: the loader's volumes, keys, shares and eviction; `launch.swap`; crash reports and `/var/log` as files, with rotation (`h3_kfs`, `qemu.kfs`, `qemu.kfs-root`). The loader's answer to memory pressure is D-171's | P2.storage |
| D-136 | open | P2.init | `debug_server`'s part with the registrar: `CRASHED` and `ANSWER`, parked teams, `ATTACH`, `DETACH`, `crash.attach`, and a team's processor time in `TEAM` (LLD-03.7 §3.1, §4.6) | P2.registrar |
| D-137 | open | P2.spikes | S9's models M7 and M8 with F7–F10 (the interposer), and F13 (`ON_CORE` ignored by an FP read): they check code that `P2.stop` builds (LLD-02.7 §8) | P2.stop |
| D-138 | open | P2.hw | `FW_REG`, a register that only the firmware may touch (LLD-02.6 §4.11.1), if Q-01.2 is answered with a need for it | P4.k3 |
| D-139 | open | P2.llds.drivers | Drivers from a volume: a second driver table after the `vfs` is up, and who may add to it (Q-LLD-05.1.1, Q-05.4) | P3.usb |
| D-140 | open | P2.llds.drivers | Turning a device off: `Supply` objects held by the `device_manager`, the calls 33 to 35, power domains, a reset from outside as proof (LLD-05.1 §4.3, LLD-05.8 §3.2, §4.6) | P3.display |
| D-141 | open | P2.llds.drivers | S8's board leg on the RV2: a device behind a clock and a power domain (LLD-02.6 §8.4) | P3.display |
| D-142 | open | P2.llds.drivers | The RV2's MAC address from the EEPROM on I2C bus 2: a driver `at24` with `NVMEM` (LLD-05.6 §4.7, LLD-05.8 §3.3) | P4.net |
| D-143 | open | P2.llds.drivers | Large frames, pieces, hashes, time stamps, moderation and several ring sets of the network protocol (LLD-05.6 §1) | P4.net |
| D-144 | closed | P2.llds.drivers | LLD-12.3 must say: the RV2's devicetree with the watchdog's node, and a boot script that stops both watchdogs and the EMAC (LLD-05.8 §4.11, §10) | P2.llds.boards |
| D-145 | open | P2.reach | On the RV2, which has caches: uncached and write-combined memory after its frames were cached and dirty, a device that writes it without maintenance, frames given back to the direct map; the K1's `Low` zone and 64 MiB pool with a device of 2 GiB reach (LLD-02.4 §4.4, §4.6) | P2.board |
| D-146 | closed | P2.devices | The product's `system/boot/drivers` from the manifests of the real drivers, `device_manager` in a normal boot with it, and `drivertable.tree` (LLD-05.3 §4, §8) Done: `system/drivers/product.cmake`, `drivertable.tree` (H1), `system.qtest` | P2.drivers |
| D-147 | closed | P2.devices | A line thread at 176 in libdriver, for the drivers that must answer soon (LLD-05.2 §4.5) Done: `LineThread`, used by `virtio_net` | P2.drivers |
| D-148 | open | P2.devices | `provider.peer` for fields: one outside the mask is refused (LLD-05.8 §4.5, §8) | P2.k1drivers |
| D-149 | open | P2.llds.boards | The probe card's answers: where `booti` puts the kernel, which commands the vendor's U-Boot has, `scriptaddr`, whether the firmware's tree has the real memory size (Q-LLD-12.3.1 to 12.3.3, 12.3.6); and whether its `booti` sets the watchdog itself (Q-LLD-12.3.4) | P2.firstboot |
| D-150 | open | P2.llds.boards | `kaos.off=reset` in `init`, with its test (LLD-12.4 §4.4). Done, closes with the row: `init.off_is_reset` (H3) | P2.boardkit |
| D-151 | open | P2.llds.boards | `kaos.wdt.keep=` in `k1_wdt`, and `limit` in a `.qtest` (LLD-05.8 §4.11, LLD-12.4 §3.3) | P2.k1drivers |
| D-152 | open | P2.llds.boards | `kaos.sd.uhs=0` in `sdhci`; does U-Boot read a card left at 1.8 V (Q-LLD-12.4.1)? | P2.k1drivers |
| D-153 | open | P2.llds.boards | Does the watchdog reset the board from every state: all harts in `wfi`, a running DMA, a stalled hart (Q-LLD-12.4.2)? | P2.k1 |
| D-154 | open | P2.llds.boards | `card` and `send` in a `.qtest` (LLD-12.4 §3.3) | P2.serial |
| D-155 | open | P2.llds.boards | The root volume grows to the card's size (Q-LLD-12.3.5) | P2.sdroot |
| D-156 | open | P2.drivers | `fake_display` (LLD-12.2 §4.9), once LLD-05.7 has the display protocol | P3.display |
| D-157 | open | P2.drivers | `tools/host-run`: the keyboard's input to the program that it runs (LLD-12.2 §5.3) | P2.shell |
| D-158 | closed | P2.llds.messaging | Clang's driver exports a program's `Instantiate` functions (LLD-04.1 §4.7, LLD-10.5 §2.2) Done: patch 0003, tested by `driver.line` and `qemu.bemessage` | P2.messaging |
| D-159 | closed | P2.llds.messaging | `cap_info` on a `Badge` gives the endpoint's koid and the value: two messengers cannot be compared without it (LLD-04.3 §3.1) | P2.revoke |
| D-160 | open | P2.llds.messaging | Named ports for other teams, by the registrar (LLD-04.4 §4.6); LLD-03.4 has no request for it yet | P2.registrar |
| D-161 | closed | P2.llds.messaging | `runtime_loader` refuses `KAOS_PRIVATE` to an image that is not from `/system` (LLD-11.1 §3.1). Done with D-168 | P2.storage |
| D-162 | closed | P2.llds.messaging | `B_CAN_INTERRUPT`, and `EINTR` for `sem_wait`, with the test `sync.interrupt` (LLD-04.4 §4.3, §4.4): they need libroot's signals. Done: `signal/interrupt.hpp`, tested in `qemu.signals` with the control `deaf` | P2.libroot |
| D-163 | closed | P2.llds.transport | `KAOS_META_BOUNDED`: without it one program that takes calls and never answers holds each thread that sends to it, the registrar's too (LLD-04.2 §1) | P2.boundcall |
| D-164 | open | P2.messaging | `instantiate_object()` with an id finds an installed add-on by its signature and loads it (LLD-04.1 §4.7) | P2.registrar |
| D-165 | closed | P2.messaging | `BStringList` with `AddStrings()` and `FindStrings()`, and the rest of `BString`'s calls (LLD-04.1 §4.8). Done: `message_test` `support` | P2.storage |
| D-166 | open | P2.messaging | `hey` finds programs by signature: `programs_of()` in `system/tools/hey/main.cpp`, and the test `hey.app` (LLD-04.5 §4.6) | P2.registrar |
| D-167 | closed | P2.messaging | `hey`'s `file()`: `open_ref()` (LLD-04.5 §4.6). Done: `system/tools/hey/ref.cpp`, tested on KFS in `h3_kfs` `storage_kit` and `qemu.storagekit` | P2.storage |
| D-168 | closed | P2.messaging | An image that is not from `/system` and needs `KAOS_PRIVATE` is refused, and the test `abi.private` (LLD-11.1 §4.7). Done: `rld_scope` `private_version`, `qemu.kfs` | P2.storage |
| D-169 | open | P2.llds.storage | The registrar's side: exports for namespaces, `BY_ID` for the directory of a ref, `DESCRIBE` before a launch (LLD-06.2 §4.6); its guess at a type for the copy check (LLD-06.9 §4.1) | P2.registrar |
| D-170 | closed | P2.llds.storage | libroot over `libs/fs`: `mmap` over several segments, a server's restart, writes that were lost (LLD-06.2 §4.12, LLD-06.8 §4.1). Done: `mmap` over segments, and what a server's end costs: what reads waits for the next server, a change says `EIO`, `close` and `fsync` tell of lost writes once, and `msync` always, for a mapping of the old server's memory. A mapping that can be written counts as written (`files`, its part `restart`) | P2.libroot |
| D-171 | open | P2.llds.storage | `init` hands the pressure `Signal` to the vfs, and the vfs to its servers (LLD-06.8 §4.6), and to the loader, which then drops its idle images (LLD-03.3 §4.6): the caches' part of the memory is then a half and not an eighth (`kCachePart`); the kernel's side is P2.budgets | P2.budgets |
| D-172 | closed | P2.kfscore | Repair by the engine itself. Done: what the medium does not take goes to another place, by folding the transaction into the next (LLD-06.4 §4.9); a bad first copy that a read finds is written again with the next commit; `TEND`'s ops 7 and 8 for a machine on battery; the block server says `MEDIUM` when the device refused three times (LLD-05.5 §4.6) | P2.storage |
| D-173 | closed | P2.kfscore | The engine's limits. Done: groups in the allocation policy, truncation in steps of `kFreeStep`, attributes up to 64 MiB in extents, `PREALLOCATE` through the protocol (LLD-06.4 §5.1). `posix_fallocate()` comes with libroot's files (P2.libroot) | P2.storage |
| D-174 | closed | P2.kfscore | The rest of the crash harness. Done: all sequences of three operations at night, `sim.oracle`, `sim.replay` and a printed case that can be run again, 50 power cuts of the whole system at random moments (LLD-12.5 §4.3, §4.6, §5.1) | P2.storage |
| D-175 | closed | P2.fsproto | The vfs with the KFS server in the place of the tests' stand-in. Done: `vfs.boot`'s root by UUID, by flag and never (`h3_kfs` `root_*`, `qemu.kfs-root*`); `fs.restart` with data that a sync promised and `fs.version` (`h3_kfs` `restart`); mounting on QEMU (`qemu.kfs`). `late`, a disk that comes during the wait, has no test: D-179 | P2.kfsserver |
| D-176 | closed | P2.fsproto | What the vfs did not do yet. Done: `MAP` of a file in the boot image's volume (LLD-06.7), `/dev/system/trusted`, `fs.fuzz.calls`, the koids of the users in `UNMOUNT`'s `BUSY` (LLD-06.2 §4.10, §4.14, §8); a volume lives over its driver's restart, with `vfs.dev` and `kfs.driver-death` (LLD-06.4 §4.9) | P2.storage |
| D-177 | closed | P2.kfsserver | KFS's server and waiting. Done with one thread in which nothing waits for the disk, in place of a pager thread and node locks (LLD-06.4 §7): calls, ring requests and faults that miss are parked; a commit copies 1 MiB at a time; writers wait when the budget is dirty. `kfs.stall`, `cache.fault-storm` with 500 faults and its control | P2.storage |
| D-178 | closed | P2.kfsserver | The cache's limits (LLD-06.8 §5.1). Done: neighbouring blocks in one request; read-ahead for four readers of a file; room for the pages of a mapping that are there, not for the whole file; the vfs tells each server its share of the memory; `cache.unmapped` with a program that is killed. The second copy of `SUPPLY` is a question of measurement on the K3 (Q-LLD-06.8.1) | P2.storage |
| D-179 | closed | P2.kfsserver | The volume with the system (LLD-06.2 §5.3). Done: by flag, the first disk by name; the boot image's `/system` back when the volume is given up; a disk that comes late (`h3_kfs` `root_order`, `root_order_late`, `root_late`, `root_lost`). `kfs.driver-death` is D-176's | P2.storage |
| D-180 | closed | P2.query | Queries (LLD-06.5 §5.1). Done: `query.build`, an index that is built while its nodes change and the power goes; `query.time` with 100,000 files on QEMU, for which a walk over the names asks the key first; a scan, reading ahead, the scrub and commits that nobody waits for are in the disk's second class. A query whose steps missed lost entries: `names_of()` went on before it had its answer | P2.storage |
| D-181 | closed | P2.query | Notices (LLD-06.6 §5.1). Done: `stat` for a write by a mapping, when the commit finds it; live queries' updates after the commit is durable (HLD-06-D11), from what each node had before its first change in the transaction | P2.storage |
| D-182 | open | P2.pax | The archive (LLD-06.9 §5.1): `pax.others` and `pax.theirs` with bsdtar, which this host has not, and with it Q-LLD-06.9.1; `pax.evil`'s part with the real unpacker and its control *`NO_FOLLOW` left out* | P2.attrarchive |
| D-183 | closed | P2.storage | The Storage Kit's classes (HLD-06 §5.2, as built): a relative path without a `BDirectory` is `B_BAD_VALUE`, because the kit has no working directory until libroot has one. Done: such a path begins at libroot's working directory | P2.libroot |
| D-184 | closed | P2.storage | The kit's monitor and `BQuery` (LLD-06.6 §5.1, HLD-06 §5.2). Done: `notice.flood` as a measure (`kfs_notice/flood`, not slower than 5 %, with a control); the mounts' messages tested through `watch_volume()`, on the host, with the vfs asked directly because no kit call unmounts yet; `watch_node()` takes the numbers alone of a node that the program has open; `PushDate()` and `%…%` in a predicate take dates in words. The measure found two faults in KFS, which are mended (LLD-06.4 §4.8, §4.10): deleted nodes were buried one in a turn, so that files made and removed quickly filled the volume; and a call heard "full" while the room was on its way | P2.storage |
| D-185 | open | P2.storage | The Storage Kit's icons (HLD-06 §5.2) as `BBitmap`s, in `BNodeInfo`, `BMimeType` and `BAppFileInfo`; `BResources::SetToImage()`, which needs `get_image_info()`; `fs_open_index_dir()` and its `DIR`, and `errno` from the C functions, which are libroot's. (`BMimeType`, `BAppFileInfo`, `BResources` and the application hint were made in P2.registrar.) | P3.kit |
| D-186 | open | P2.storage | `runtime_loader` and the launchers look the loader up again after `REVOKED` and repeat the call once, with the test `loader.restart` (LLD-03.3 §4.8, §8): programs ask the registrar for it | P2.registrar |
| D-187 | closed | P2.storage | The client's session has one request at a time in a ring pair: threads of one team wait for each other, also behind a `SYNC` (LLD-06.2 §4.8): several pairs, their growth to 1 MiB, and one thread that drains for all. Done otherwise: each request has one of three pairs for itself, `SYNC` only the last of them, and the first grows to 1 MiB (LLD-06.2 §5.3) | P2.libroot |
| D-188 | closed | P2.storage | Tests that depend on how busy the machine is, so `tools/ci --nightly` can stop at them: `looper_test.control-no-way` (the host's scheduler lets the two threads take turns by itself; `fair` asks five times now, and it still happens) and `boardrun.control-twice` (cause not known; a longer wait for the second start does not help) do not catch their flaw every time, and `boardrun.Runs` can miss its timeouts of 1 s with 16 tests at once. Also `tools/ci` stops at the first stage that fails, so what comes after it is not seen. `h3_files.control-slot-twice` misses its flaw in about one run of five: a wider window does not help, so the likely cause is where the threads are placed (a writer on the server's core never overlaps with it); not proved. Done: the three controls need luck by their nature (`control-twice` too: the board must ask again before the runner has closed its server), so `tools/check/often` repeats them, up to ten times, until the flaw is caught once; `boardrun.Runs` runs alone; `tools/ci` runs every stage and names all that failed | P2.libroot |
| D-189 | open | P2.libroot | A device's descriptor (LLD-10.1 §4.5): `read`, `write` and `lseek` on `/dev/disk/…` and its like answer `ENXIO`; they need LLD-05.4's and 05.5's client in libroot | P2.shell |
| D-190 | open | P2.libroot | Ended domains come back late: when 200 children end at once, `domain_create` can answer `NO_MEMORY` for up to 5 s, since the arena has 512 places and the reclaim threads have 5 % of a core each, also when the core has nothing else to do (likely the cause, not proved; for objects it was, and who makes or closes them helps now, LLD-02.3 §4.7, but a domain's end is on another queue). The reclaim thread on an idle core's own time would be the general answer. A program that starts and ends hundreds a second, a large `ninja` run for one, would see `ENOMEM` | P2.shell |
| D-191 | open | P2.libroot | Job control's other half (LLD-10.4 §4.7): a background group that reads its terminal gets no `SIGTTIN`, nor `SIGTTOU` with `TOSTOP`, since nothing can be stopped yet; and `/dev/tty` cannot be opened | P2.shell |
