<!-- SPDX-License-Identifier: BSD-2-Clause -->
# Low-level designs

An LLD gives the detail an HLD leaves out: exact layouts, constants, instruction
sequences, protocols and state machines. Code is written from it (Charter §6). Each LLD
names the HLD sections it details and must not contradict them. A conflict found while
writing one is fixed in the HLD first.

## P1: the kernel

Phase P1's exit (Charter §9): the kernel boots on QEMU `virt` with 4 harts, passes its
host and QEMU tests, and runs a first program that makes calls, uses rings and takes faults
across domains. Its milestones M1 to M12 are in [HLD-02](../hld/02-kernel.md) §7.

LLDs are written in two waves. The first wave is the foundation that the second wave's
LLDs cite. **LLD-02.8 and LLD-12.1 are one document** (the model checker), numbered
LLD-02.8.

| LLD | Subject | Milestones | Wave | Status |
|---|---|---|---|---|
| [01.1](01.1-early-boot-and-layout.md) | Early boot and the kernel's layout | M1 | 1 | Accepted |
| [01.2](01.2-trap-and-context.md) | Trap entry and exit, the saved frame, FP and vector state | M2, M5 | 1 | Accepted |
| [01.3](01.3-barriers-and-cache.md) | Barriers, atomics and cache maintenance on RVWMO | M2, M8, M9 | 1 | Accepted |
| [01.6](01.6-devicetree-and-boot-facts.md) | Devicetree reader, boot facts, the platform report | M1, M3 | 1 | Accepted |
| [01.7](01.7-bootfs.md) | `bootfs`, the boot image format and its builder | M5 | 1 | Accepted |
| [01.8](01.8-crucible-host.md) | Crucible-Host | M2 | 1 | Accepted |
| [02.1](02.1-abi.md) | The ABI: calls, registers, statuses, rights, the support page | M5–M12 | 1 | Accepted |
| [02.3](02.3-objects-and-handles.md) | Objects, arenas, handles, pins, destroy, the reclaim context | M4, M11 | 1 | Accepted |
| [02.8](02.8-model-checker.md) | `lib/check`, the C++ interleaving checker (also LLD-12.1) | M4, M8 | 1 | Accepted |
| [01.4](01.4-interrupt-controllers.md) | Interrupt controllers: PLIC, APLIC/IMSIC, IPIs | M3, M9 | 2 | Accepted |
| [01.5](01.5-translation-and-tlb.md) | Translation and TLB: Sv39/48, ASIDs, shootdown | M1, M3, M6 | 2 | Accepted |
| [02.2](02.2-ipc-path.md) | The IPC path | M7 | 2 | Accepted |
| [02.4](02.4-memory.md) | Memory | M6 | 2 | Accepted |
| [02.5](02.5-scheduler.md) | Scheduler | M5, M11 | 2 | Accepted |
| [02.6](02.6-hardware-objects.md) | Hardware objects: leases, windows, lines, streams, traps | M9 | 2 | Accepted |
| [02.7](02.7-debug.md) | Debug | M10 | 2 | Accepted |
| [02.9](02.9-signals-and-waits.md) | Signals, wait sets, address waits, doorbells, `lib/ring` | M8 | 2 | Accepted |
| [12.6](12.6-build-and-qemu-runner.md) | P1 build, checks and QEMU runner | M1 | 2 | Accepted |

Not needed for P1: LLD-01.4's AIA paths may follow the PLIC ones within the wave;
LLD-12.2 (libsys-host), LLD-12.3 (SD images) and LLD-12.4 (board harness) belong to P2.
HLD-03's startup block is P2: P1's first program takes Athanor's three start handles
plus HLD-02's additions, defined in LLD-02.1.

## P2: user space and the first board

Written in batches; [the build order](../plan/build-order.md) has a row for each
(`P2.llds.*`).

| LLD | Subject | Row | Status |
|---|---|---|---|
| [03.1](03.1-startup-block.md) | The startup block, the startup capabilities, the launch sequence | P2.toolchain, P2.init | Accepted |
| [03.2](03.2-init-and-services.md) | `init`: the service table, supervision, the domain factory, safe mode, shutdown | P2.init, P2.registrar | Accepted |
| [03.3](03.3-loader-service.md) | The loader service: images, the text cache, what may become code | P2.toolchain, P2.init | Accepted |
| [03.4](03.4-registrar-protocols.md) | The registrar's protocols: lookup, roster, launch, MIME, clipboard | P2.registrar | Accepted |
| [03.5](03.5-policy-and-manifest.md) | Manifests, policy, consent | P2.registrar | Accepted |
| [03.6](03.6-priorities.md) | BeOS priorities, scheduling contexts, real-time shares | P2.libroot, P2.registrar | Accepted |
| [03.7](03.7-crash-reports-and-log.md) | `debug_server`, crash reports, the system log | P2.init, P2.stop | Accepted |
| [04.1](04.1-flat-message.md) | The flat `BMessage`: layout, the check, capabilities, archives | P2.messaging | Accepted |
| [04.2](04.2-transport.md) | The libbe transport: calls, connections, capabilities, death | P2.messaging, P2.m1 | Accepted |
| [04.3](04.3-loopers.md) | Loopers, messengers, grants, wait cycles, runners, `BApplication` | P2.messaging, P2.registrar | Accepted |
| [04.4](04.4-sync-objects.md) | Benaphores, `BLocker`, semaphores, ports, `send_data` | P2.messaging, P2.libroot | Accepted |
| [04.5](04.5-scripting.md) | Scripting: specifiers, suites, `BPropertyInfo`, `hey` | P2.messaging, P2.registrar | Accepted |
| [05.1](05.1-device-manager.md) | The `device_manager`: graph, feeds, starting and restarting drivers, `/dev` nodes | P2.devices | Accepted |
| [05.2](05.2-libdriver.md) | `libdriver`: registers, DMA, a driver's life, the host model | P2.devices | Accepted |
| [05.3](05.3-driver-manifest.md) | The driver manifest and the boot image's driver table | P2.devices | Accepted |
| [05.4](05.4-generic-device-protocol.md) | The generic device protocol, serial ports, the console | P2.drivers | Accepted |
| [05.5](05.5-block-protocol.md) | The block protocol (also LLD-06.1) | P2.drivers, P2.storage | Accepted |
| [05.6](05.6-network-device-protocol.md) | The network device protocol (also LLD-09.3) | P2.drivers, P2.k1drivers | Accepted |
| [05.8](05.8-providers-and-k1-supplies.md) | Providers; the K1's clocks, pins, GPIO, I2C, PMIC and watchdog | P2.k1drivers | Accepted |
| [06.2](06.2-vfs-and-file-protocol.md) | The vfs and the file protocol: fids, floors, exports, crossing, restart | P2.fsproto | Accepted |
| [06.3](06.3-kfs-format.md) | KFS: the format on disk | P2.kfscore, P2.sdroot | Accepted |
| [06.4](06.4-kfs-transactions.md) | KFS: transactions, free space, scrub, the defragmenter, `kfs_check` | P2.kfscore, P2.defrag | Accepted |
| [06.5](06.5-queries.md) | Indexes, the query language, live queries | P2.query | Accepted |
| [06.6](06.6-notifications.md) | Notices: node monitor, live queries, mounts | P2.query | Accepted |
| [06.7](06.7-bootfs-server.md) | The boot image as a volume | P2.fsproto | Accepted |
| [06.8](06.8-page-cache.md) | The page cache and the pager | P2.kfsserver | Accepted |
| [06.9](06.9-attribute-archive.md) | Copies that would lose attributes, and the pax archive | P2.attrarchive | Accepted |
| [10.1](10.1-libroot-os-layer.md) | libroot's OS layer: origins of the functions, `errno`, descriptors, files, memory, threads | P2.toolchain, P2.libroot | Accepted |
| [10.2](10.2-signals.md) | Signals: the control signal, the signal and fault threads, frames, `EINTR` | P2.libroot | Accepted |
| [10.3](10.3-spawn.md) | `posix_spawn`, children, `waitpid`, process groups | P2.libroot | Accepted |
| [10.4](10.4-pipes-and-ptys.md) | Pipes, terminals, `poll` | P2.libroot, P2.shell | Accepted |
| [10.5](10.5-clang-lld-port.md) | The Clang and LLD port, the sysroot, `runtime_loader` | P2.toolchain | Accepted |
| [11.1](11.1-kit-abi.md) | The kits' C++ ABI: exports and versions, the dump, what may change | P2.messaging | Accepted |
| [12.2](12.2-libsys-host.md) | libsys-host: user-space programs on the host | P2.libsys | Accepted |
| [12.3](12.3-sd-images.md) | SD card images: partitions, the boot script, the RV2's devicetree | P2.boardkit, P2.sdroot | Accepted |
| [12.4](12.4-board-harness.md) | The board harness: delivery, recovery, verdicts | P2.boardkit, P2.firstboot, P2.k1 | Accepted |
| [12.5](12.5-crash-injection.md) | Crash injection: the disk that loses power, the oracle | P2.kfscore, P2.defrag | Accepted |

## Template

1. **Scope.** The HLD sections detailed; what is left to another LLD.
2. **Constants and types.** Every number the code will hold, with its source.
3. **Data layouts.** Byte offsets and sizes, each a `static_assert` in the code.
4. **Algorithms and sequences.** Pseudo-code or C++ declarations; instruction sequences
   for assembly.
5. **Interfaces.** The C++ declarations other components call.
6. **Errors and edge cases.** Every status and what causes it.
7. **Concurrency.** Locks, their order, atomics and their memory orders.
8. **Tests.** Host, model-checked and QEMU tests, each with a control that must fail.
9. **Traceability.** The HLD requirements and Athanor clauses it implements.
10. **Open items.** What must be settled before or during coding (`Q-LLD-nn.n`).
