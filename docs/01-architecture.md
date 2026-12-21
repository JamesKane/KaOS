<!-- SPDX-License-Identifier: BSD-2-Clause -->
# 01 — KaOS Architecture

> **Status:** Accepted (2026-12-21). **Depends on:** [00-charter.md](00-charter.md).
> **Detailed by:** the HLDs in [hld/](hld/README.md).

This document describes the whole system at one level of detail: its layers, its
components and how they talk, the principles they share, and the decisions (`KD-n`, §10)
that every HLD builds on. Where a subject has an HLD, this document gives only what the
other subsystems need to know about it.

## 1. Principles

1. **Threads and messages, as in BeOS** `[Be]`. Every window has its own thread. Programs
   talk by sending `BMessage`s to loopers. The API a programmer sees is the BeBook's,
   modernised where it must be.
2. **Authority is a capability** `[Ath]`. A program reaches a file, a device, a server or
   another program only through a handle it was given. There is no root user, no global
   id space anyone can guess, and no ambient authority (Athanor `A.1`).
3. **Everything that can run in user space does.** Drivers, file systems, the network
   stack and the window system are user-space servers. The kernel schedules, maps, passes
   messages and leases hardware; nothing else.
4. **Control by call, flow by ring** `[Ath]`. A synchronous call finds a service, binds a
   session and transfers capabilities. Bulk and streaming data moves over shared-memory
   rings with doorbells. The kernel queues calls, never data.
5. **Latency is a design input** `[Be]`. Input, drawing and media paths name their
   budgets (§9) and their threads' scheduling class before they are built.
6. **Nothing grows without bound, in the kernel or in a server.** The kernel has no heap
   (`K.1`). A server limits each client by badge and queue (Athanor 03 §1.1).
7. **Hardware is leased, never owned** `[Ath]`. A driver holds a lease on its device and
   a supply keeps the device powered; ending either severs the driver's access in a safe
   order.
8. **What the hardware cannot enforce is reported.** A driver whose device has no IOMMU
   is trusted with all memory, and the system says so to the user (Athanor `K.49`).
9. **Host first.** Each layer depends on the one below only through an interface that
   also has a host implementation, so it can be tested on the development machine (G-7).

## 2. Layers

```
 ┌─────────────────────────────────────────────────────────────────────────────┐
 │ Applications      Tracker, Deskbar, Terminal, preferences, user programs    │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │ Kits (C++)        Support · Application · Interface · Storage · Media ·     │
 │                   Network · Translation · Locale · Device · Game/Input      │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │ Runtime           runtime_loader (ELF) · libroot (C library, Kernel Kit,    │
 │                   POSIX subset) · libsys (system calls, rings, ABI)         │
 ├───────────────────────────────┬─────────────────────────────────────────────┤
 │ Servers                       │ Drivers and file systems                    │
 │ registrar · app_server ·      │ device_manager (bus, power, supplies) ·     │
 │ input_server · media_server · │ driver servers (virtio, SpacemiT blocks,    │
 │ net_server · vfs · debug ·    │ USB, PCIe) · fs servers (KFS, FAT, ISO)     │
 │ launch/init                   │                                             │
 ├───────────────────────────────┴─────────────────────────────────────────────┤
 │ Kernel ABI        ~40 calls (Athanor ABI 1, RV64 binding), the support page │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │ Kernel core       objects, capabilities, IPC, memory, scheduling, leases    │
 │                   (portable C++, no architecture names; Athanor K.46)       │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │ Crucible          Crucible-RV64 (Sv39/48, traps, SBI, PLIC/AIA, timers,     │
 │                   caches) · Crucible-Host (tests on the development host)   │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │ Firmware          OpenSBI (M-mode, SBI ≥ 1.0) · U-Boot · QEMU               │
 └─────────────────────────────────────────────────────────────────────────────┘
```

| Layer | HLD |
|---|---|
| Firmware, boot, Crucible-RV64, the boards | [HLD-01 Boot and platform](hld/01-boot-and-platform.md) |
| Kernel core and ABI | [HLD-02 Kernel](hld/02-kernel.md) |
| Domains, launching, authority, the registrar | [HLD-03 Processes, security and system services](hld/03-system-services.md) |
| `BMessage`, loopers, messengers, scripting | [HLD-04 Messaging and the Application Kit](hld/04-messaging.md) |
| Device manager, drivers, buses, power | [HLD-05 Drivers and devices](hld/05-drivers.md) |
| VFS, file systems, attributes, queries, Storage Kit | [HLD-06 Storage](hld/06-storage.md) |
| app_server, Interface Kit, fonts, input | [HLD-07 Graphics, windows and input](hld/07-graphics.md) |
| media_server, Media Kit, audio | [HLD-08 Media](hld/08-media.md) |
| net_server, sockets, Network Kit | [HLD-09 Networking](hld/09-networking.md) |
| libroot's POSIX part, the toolchain port | [HLD-10 POSIX and toolchain](hld/10-posix-and-toolchain.md) |
| The kits as a whole, API and ABI policy | [HLD-11 API, ABI and kits](hld/11-api-and-kits.md) |
| Build, tests, checks, QEMU, boards | [HLD-12 Build and test](hld/12-build-and-test.md) |

## 3. The kernel

The kernel is an implementation of **Athanor draft 4** in C++ (KD-1). Its objects, calls
and invariants are Athanor's; [HLD-02](hld/02-kernel.md) lists every departure and the
RV64 binding of the ABI. The summary other subsystems need:

| Athanor object | What user space uses it for |
|---|---|
| `Domain` | A team: one address space and capability table |
| `Thread`, `Sched_Context` | A thread, and the CPU budget, priority and core classes it runs with |
| `Memory` | An area's backing: zero-filled, eager, paged by a server, contiguous, device |
| `Endpoint`, `Badge`, `ReplyToken` | A server's front door; one client's session on it; a pending reply |
| `Signal`, `Doorbell`, `Wait_Set` | Wakeups: sticky bits or timelines; the right to raise some bits; waiting on many |
| `Lease`, `Window`, `Line`, `Stream`, `Trap`, `Supply`, `Part` | A device's registers, interrupts, DMA, firmware calls and power |

Calls are few (Athanor caps ABI 1 at 64) and families of operations share one call
with an operation word. User space reaches them only through **libsys** (§6), which
also holds the ring library (Athanor 02) and the futex-style lock primitives built on
`addr_wait`.

**The first program.** The kernel builds one domain from the boot image and starts
**`init`** in it with its own `Domain`, the boot file system as a `Memory`, the system
log's ring and the `HARDWARE`, `LOG` and `MINT_EXEC` authorities (Athanor 08 §1). KaOS adds
three start handles: the devicetree blob, the platform report (Athanor 07 §6) and an entropy
seed, each as a read-only `Memory` ([HLD-02](hld/02-kernel.md)). Every other authority in the
system is handed down from there ([HLD-03](hld/03-system-services.md)).

## 4. Processes, threads and authority

### 4.1 Teams and domains

A BeOS **team** is a KaOS **domain**. A `team_id` (and a `thread_id`) remains in the
Kernel Kit and is the object's 64-bit kernel id (its koid, never reused). It **identifies
but grants nothing**: acting on a team or thread needs a handle (KD-8,
[HLD-03](hld/03-system-services.md) §4). Creating a team is the job of the
**runtime_loader**, called through the Kernel Kit's `load_image()` or through
`BRoster::Launch()`, which asks the registrar.

### 4.2 Threads

Every BeOS thread primitive maps onto an Athanor thread plus a scheduling context.
BeOS's priorities (0 to 120, real-time from 100) map onto Athanor's contexts:

| BeOS priority | Constants | KaOS context |
|---|---|---|
| 0 | `B_IDLE_PRIORITY` | `Timeshare`, runs only when nothing else does |
| 1–19 | `B_LOW_PRIORITY` (5), `B_NORMAL_PRIORITY` (10), `B_DISPLAY_PRIORITY` (15) | `Timeshare` (proportional share) |
| 20–99 | `B_URGENT_DISPLAY_PRIORITY` (20) | `Fixed`, below the real-time band |
| 100–120 | `B_REAL_TIME_DISPLAY_PRIORITY` (100), `B_URGENT_PRIORITY` (110), `B_REAL_TIME_PRIORITY` (120) | `Fixed` in the real-time band, or `Deadline` where a period is known (audio, video); needs the `realtime` right |

[HLD-03](hld/03-system-services.md) owns the exact mapping and the policy for who may
hold real-time contexts.

### 4.3 Authority

The security model replaces BeOS's single protection domain (Charter §5.3 rule 1):

- **Capabilities only.** A program holds handles (files, directories, servers, devices,
  other programs' messengers) and nothing else. Its file-system view is a **namespace**
  of directory capabilities assembled by its launcher, not the whole disk.
- **A manifest per application** declares what it needs (its own settings directory,
  the network, the camera, real-time scheduling). The registrar grants what the user's
  policy allows when it launches the program.
- **The powerbox** `[New]`. A file panel runs in a trusted server, not in the
  application. The file the user picks is handed to the application as a capability.
  This keeps BeOS's open and save panels unchanged for the programmer while confining the
  program (Capsicum, Watson et al. 2010; Polaris and CapDesk, Stiegler and Miller).
- **Scripting** (`hey`, `BMessage` property suites) needs a messenger for the target
  looper; the registrar hands one out only by policy.

### 4.4 Executables and add-ons

Programs, libraries and add-ons are **ELF64** for RV64 (LP64D psABI), position
independent, dynamically linked by the **runtime_loader**, which runs in user space and
needs `MINT_EXEC` to make code memory (Athanor D9). **Resources** (icons, version, the
application signature) live in an ELF section rather than BeOS's appended resource fork,
so standard tools keep them (KD-13). **Attributes** on the file (`BEOS:APP_SIG`,
`BEOS:TYPE`) are kept as in BeOS `[Be]`.

## 5. Communication

### 5.1 Three mechanisms

| Mechanism | Kernel object | Used for |
|---|---|---|
| **Call** | `Endpoint` + `Badge` | Finding a service, opening a session, passing capabilities, short requests |
| **Ring** | two `Memory` regions + `Doorbell`s | Message streams to a looper, file data, packets, audio buffers, drawing commands |
| **Signal** | `Signal`, timeline mode | Wakeups, completion fences (GPU, audio periods), "something changed" |

### 5.2 Messages and loopers

`BMessage`, `BLooper`, `BHandler` and `BMessenger` keep their BeBook meaning `[Be]`.
Their transport changes (KD-7):

- A **`BMessenger`** to a looper in another team holds a capability: a `Badge` on that
  team's **message endpoint**, plus the target looper and handler tokens.
- The **first** message from one team to a looper in another opens a **message
  connection** over a call: a ring pair between the two teams, one per sending
  thread-group and receiving team. Later messages flow on the ring with no system call
  while both sides are busy (Athanor `R.6`).
- Within a team, messages go through the looper's in-memory queue, as in BeOS.
- BeOS **ports** (`create_port`, `write_port`) remain in the Kernel Kit for programs that
  want them, implemented by libroot on rings, scoped to the capabilities a program holds.
  There is no kernel port object and no global port namespace.
- **Semaphores** become futex-style locks on `addr_wait` (the benaphore, which BeOS
  programmers already used by hand, is the native lock). `create_sem` remains as a
  library object for counting semaphores.

[HLD-04](hld/04-messaging.md) gives the wire format of a flattened `BMessage`, the
connection protocol, reply handling and the scripting suite.

## 6. Memory

- An **area** (`create_area`, `clone_area`) is a `Memory` object plus a mapping. An
  `area_id` is a local name for that handle. `clone_area` of another team's area needs a
  capability for its `Memory`; it cannot be done by guessing an id `[Be]` → `[New]`.
- **Mapped files** are `Paged` memory whose pager is the file system server (Athanor
  04 §7), so the page cache is the set of those objects, held by the file system.
- **Shared buffers** between programs (window surfaces, media buffers, packet buffers)
  are sealed `Memory` mapped in each party (Athanor `K.51`).
- **Non-coherent DMA** on both boards is handled by the kernel at `Stream` attach and by
  the driver library's cache maintenance (`Zicbom`), never by drivers doing bus
  arithmetic (Athanor 05 §5).

## 7. Devices

The **device_manager** is started by `init` with the root lease. It reads the
devicetree the firmware passed, starts the bus managers (platform devices from the
devicetree, PCIe, USB), and gives each driver server a `Part` and the supplies its device
depends on (clocks, resets, power domains, regulators on the K1's and K3's clock units
and P1 PMIC). Drivers publish their devices to the **device namespace**, which kits reach
through the Device Kit and the VFS. Power management ends supplies in dependency order
(Athanor 05 §1, §8). [HLD-05](hld/05-drivers.md) gives the driver model, the driver
library and the device plan for QEMU, the K1 and the K3.

## 8. Servers

| Server | Origin | Role | HLD |
|---|---|---|---|
| `init` | `[New]` | First program. Starts the boot services in order, restarts those that fail | 03 |
| `device_manager` | `[New]` (BeOS's in-kernel device manager) | Buses, drivers, supplies, power | 05 |
| `vfs` | `[New]` (BeOS's in-kernel VFS) | Mount table, path resolution, node monitor fan-out, query routing | 06 |
| fs servers (`kfs`, `fat`, `iso9660`) | `[Be]` add-ons → servers | One per mounted volume | 06 |
| `registrar` | `[Be]` | Roster, launch, MIME database, clipboard, shutdown, policy | 03 |
| `app_server` | `[Be]` | Windows, composition, cursors, fonts, screens | 07 |
| `input_server` | `[Be]` | Keyboard, pointer, touch, input methods, filters | 07 |
| `media_server`, `media_addon_server` | `[Be]` | The media graph, time sources, audio output and input | 08 |
| `net_server` | `[Be]` | TCP/IP, sockets, interfaces, DNS | 09 |
| `debug_server` | `[Haiku]` | Crash handling, the user debugger interface | 03 |
| `print_server`, `mail_daemon` | `[Be]` | Later phases | — |

Each server runs in its own domain with only the capabilities it needs. A server that
crashes is restarted by `init`; its clients learn of it through `BADGE_GONE` and their
doorbells' `PEER_GONE`, and the kits reconnect where the protocol allows.

## 9. Budgets

Proposed targets, to be fixed by first measurements on the Orange Pi RV2. Kernel
budgets are Athanor 07 §9's, adjusted for RISC-V's slower cross-core line transfer.

| Path | Target |
|---|---|
| Null system call | < 150 ns |
| Cross-domain call round trip | < 2 µs |
| Ring round trip, both sides busy | < 1 µs |
| Key press to `BView::KeyDown()` in the focused window | < 2 ms |
| Key press to changed pixels on screen | ≤ 2 frames at 60 Hz |
| Window open (`BWindow::Show()` to first frame on screen) | < 50 ms |
| Audio: period without an underrun while compiling on all cores | 5 ms (240 frames at 48 kHz) |
| Application launch from Tracker, warm | < 300 ms |
| Power on to Tracker (after firmware) | < 5 s |
| `fsync()` of a small file on the board's SD card | Durable on return; no budget until measured |

## 10. Architecture decisions

| # | Decision | Alternatives considered | Why |
|---|---|---|---|
| **KD-1** | **The kernel is Athanor draft 4, implemented in C++**, RV64 first | Haiku's kernel (MIT; monolithic, drivers unprotected); seL4 (kernel GPL-2.0, against C-6); Zircon (large, tied to Fuchsia's model); a new design | Athanor is designed, partly model-checked and measured; its objects fit a desktop (supplies, rings, debug); C-1 |
| **KD-2** | **ISA floor RV64GC + Zba + Zbb, Sv39** (Athanor 07 §6). `Zicbom`, `Svpbmt`, `Sstc`, `V`, AIA and an IOMMU are used when present and reported when absent. User code is compiled for the floor; vector code is chosen at run time | Require RVA22 or RVA23 | Both boards are RVA22 or better, but the floor keeps QEMU configurations and smaller boards booting |
| **KD-3** | **C++23 with Clang, LLD and libc++**; assembly only for entry, traps, context switch and early boot; the kernel is freestanding, without exceptions, RTTI, heap or dynamic initialisation | C (no RAII, no strong types); Rust (not the charter's language); Embedded Swift (Athanor's build) | C-2, C-3. Templates and `constexpr` give the "generic over a world" structure Athanor's libraries used for host testing |
| **KD-4** | **Boot by the RISC-V Linux `Image` protocol** (`a0` = hart id, `a1` = devicetree) from OpenSBI, U-Boot `booti` or QEMU `-kernel`; hardware described by **devicetree**. UEFI and ACPI are later | UEFI first (U-Boot's EFI is less tested on these boards; QEMU `virt` needs extra firmware); a custom loader | One path works on all three targets with the firmware they ship |
| **KD-5** | **Two platform layers: Crucible-RV64 and Crucible-Host.** The core names no architecture (`K.46`) | RV64 only | G-7; keeps other architectures a later choice (NG-5) |
| **KD-6** | **User-space drivers under a device_manager**; devicetree, PCIe and USB bus managers; supplies model the K1's and K3's clocks, resets and power domains | In-kernel drivers, as BeOS and Haiku | Principle 3; Athanor's lease and supply objects exist for this |
| **KD-7** | **Messages over calls and rings; no kernel ports.** `BMessenger` is a capability. BeOS ports and semaphores are library objects | Kernel ports (BeOS, Haiku); Mach-style kernel-queued messages | Athanor queues no data in the kernel; Quark's Mach-port path took 42 system calls a round trip (Athanor 03 §1) |
| **KD-8** | **Capability security, per-application manifests, a powerbox for file panels; no root user and no guessable global ids** | Unix users and permissions; BeOS's none | Charter §5.3 rule 1; Capsicum, Fuchsia, Polaris |
| **KD-9** | **A new file system, KFS, with BFS's semantics** (typed attributes, indexes, live queries, MIME types) **on copy-on-write, checksummed B-trees**, served from user space; mapped files through `Paged` memory | Port BFS (no checksums, journal of metadata only); ZFS (CDDL, very large); a BFS-on-a-log hybrid | G-5. Rodeh's CoW B-trees (2008), btrfs, bcachefs, APFS show the approach; [HLD-06](hld/06-storage.md) |
| **KD-10** | **Client-side drawing into shared surfaces, composited by the app_server.** The `BView` API stays; drawing runs in the client's library. Software composition first, GPU composition when a driver exists | BeOS's server-side drawing over a command stream | Wayland, macOS and Windows all moved this way; it parallelises drawing across clients' cores and isolates a slow client |
| **KD-11** | **An explicit C++ ABI policy**: Itanium C++ ABI on the RV64 psABI, versioned with inline namespaces and symbol versions; no reserved virtual slots; no binary compatibility promise before 1.0 | BeOS's reserved slots and padding | Charter §5.3 rule 3; [HLD-11](hld/11-api-and-kits.md) |
| **KD-12** | **POSIX is a subset in libroot**, sized by the toolchain (Charter §5.2); `posix_spawn`, no `fork` | A full POSIX; a Linux personality | C-5 |
| **KD-13** | **ELF64 executables with resources in an ELF section**; attributes on files as in BeOS | BeOS's appended resources | Standard tools (LLD, `llvm-objcopy`) keep sections; appended data is lost by stripping |
| **KD-14** | **UTF-8 and Unicode throughout**, with a permissive Unicode library (ICU4C) and OpenType text shaping (HarfBuzz, FreeType) | BeOS's own UTF-8 handling and bitmap fonts | BeOS already chose UTF-8 `[Be]`; modern text needs shaping, bidi and fallback |
| **KD-15** | **Time**: the kernel keeps nanoseconds; the kits keep `bigtime_t` (microseconds) as BeOS did and add nanosecond variants where media needs them | Change `bigtime_t` to nanoseconds | Familiarity; microseconds suffice for user interfaces |
| **KD-16** | **Every user-space component reaches the kernel only through libsys, which has a host implementation**, so servers and kits run in host tests | Test only under QEMU | G-7 |
| **KD-17** | **Third-party code**: permissive licences only (MIT, BSD, ISC, zlib, Apache-2.0 with the LLVM exception, FreeType's FTL, the Unicode licence, and the OpenSSL/SSLeay licences of LibreSSL), under `third_party/` with its own SPDX lines and one manifest. **Data** (fonts, certificates) may carry SIL OFL 1.1 or the Bitstream Vera licence; the Mozilla CA bundle (MPL-2.0) ships as data. **GPL programs** may be built, used and shipped as separate programs under `ports/`, never linked into KaOS code (Q-7, the owner, 2026-12-21) | Allow LGPL libraries | C-6 |
| **KD-18** | **CMake and Ninja** build everything, kernel included, with one toolchain file per target | Meson, GN, Make | LLVM, the toolchain KaOS must self-host, already needs CMake and Ninja (Charter §5.2) |
| **KD-19** | **On the K3, the A100 harts stay off** until core classes with per-class vector length are built (Athanor `K.45`); **both boards run Sv39** | Use all 16 harts at once | The A100's 1024-bit vectors cannot share state with the X100's 256-bit; the K3 firmware walks only Sv39 tables |
| **KD-20** | **No BeOS visual style.** Appearance (decorators, controls, icons, metrics, fonts, colours) is theme data drawn by the app_server and the Interface Kit; an interim plain theme serves until P6's research and prototyping produce a contemporary design and the KaOS HIG, keeping pre-tablet desktop conventions (Charter §5.5) | Recreate BeOS's look; adopt a current tablet-influenced style | The 1990s look is dated; tablet-era desktops traded density, menus and discoverability for touch |
| **KD-21** | **Cryptographic agility, post-quantum first.** TLS uses hybrid post-quantum key exchange (`X25519MLKEM768`) by default; post-quantum signatures (ML-DSA, SLH-DSA) are adopted as the PKI issues them; KaOS's own signatures are hybrid (Ed25519 + ML-DSA) from the start; algorithms come from one system policy, and every stored algorithm choice is named in its data ([HLD-09](hld/09-networking.md) §4.9.1) | Classical algorithms until PQ is mandatory; PQ-only | Recorded traffic is at risk now and classical cryptanalysis keeps improving; hybrids hold if either half does; policy makes the next migration a settings change |
| **KD-22** | **The user owns the presentation.** (1) Menu placement is a user preference: the per-window menu bar (BeOS), or one global menu bar at the screen's top edge (Mac), both drawn from the same `BMenuBar`; an on-demand form of the global bar (Amiga) is unsettled until prototyped (HLD-07 Q-07.10). The mouse buttons keep their BeOS roles: the secondary button opens context menus, and the middle button (a wheel press) belongs to scrolling. (2) Window chrome is a user option: a full title bar or a BeOS-style tab, both theme data; tab sliding and Stack & Tile work with both. (3) Alerts and dialogs use the Amiga button order: the positive choice at the lower left, Cancel at the lower right; Return never activates a button, the system modifier does; an alert the user did not cause takes no keystrokes; settings use Use, Save and Cancel. (4) Density follows display scaling, with a comfort step chosen per screen. (5) The user's theme reaches every application, third-party ones included, globally or per application, within the HIG's fixed structure (metrics, signifiers, contrast); no application may opt out. Theme data targets a versioned role schema, a theme package is data only and applies with Use, Save and Cancel, and blur, translucency and motion are separate opt-in switches. (6) The standard menus, their names and order, and the standard shortcut letters are the system's, the same in every locale and keyboard layout: File, Delete, Undo first in Edit, Command+A for Select all and Command+Shift+S for Save as. (7) Every window remembers its position and size across sessions without being asked. (8) The Deskbar is the only system furniture: corner, edge-taskbar and dock layouts of one Deskbar, labels at rest, a status shelf the user bounds; there is no separate dock, and no other program may reserve a screen edge ([HIG-D1–D13](hig/00-survey.md#owner-decisions-2026-12-21); [HLD-07](hld/07-graphics.md) D13 to D21, [HLD-11](hld/11-api-and-kits.md) D9 to D12; the owner, 2026-12-21: where the Amiga and another classic convention disagree, take the Amiga's, except where BeOS, the Mac and Windows share a convention that muscle memory depends on: the mouse buttons, the shortcut letters, the menu names and Edit order, and window memory, HIG-D8 to D11) | One placement and one chrome form for everyone; per-application theming opt-outs (GNOME's "don't theme our apps"); a fixed density mode; the Amiga's localised shortcut letters and save-only window positions; a separate dock beside the Deskbar | Either menu placement is wrong for about half the users. The Amiga's conventions were the best of the late 1980s and early 1990s. BeOS itself shipped alternative decors. The display landscape is too varied for one fixed density. The desktop belongs to its user, not to application vendors; the fixed structure keeps a theme from breaking an application. Shared shortcut letters and menu names keep muscle memory and documentation true across systems and layouts. Tracker's windows already remember their places, so every window should. Docks are installed in their millions to put back persistent furniture; one Deskbar with a dock layout gives that without two competing bars |

## 11. Source tree

```
KaOS/
  docs/                 charter, architecture, hld/, lld/
  kernel/
    core/               portable kernel (C++); no architecture names (K.46)
    crucible/rv64/      Crucible-RV64: boot, traps, Sv39/48, SBI, PLIC, AIA, timers
    crucible/host/      Crucible-Host for tests
    include/kaos/abi/   the ABI headers (C and C++), shared with libsys
  lib/                  libraries shared by kernel and user space (sync: the world
                        concepts and atomics; ipc, wait, ring, object, memory);
                        ktest (the test framework, freestanding-capable), check (the
                        interleaving model checker, host only)
  system/
    runtime/            runtime_loader, libroot, libsys
    kits/               support, app, interface, storage, media, network, ...
    servers/            init, registrar, app_server, input_server, media_server, ...
    drivers/            virtio/, spacemit/, usb/, pci/, ...
    fs/                 kfs/, fat/, iso9660/
  apps/                 tracker, deskbar, terminal, preferences
  tools/                image builder, checks
  tests/                host/, qemu/, board/
  third_party/          vendored permissive code, each with its licence
  ports/                separate programs under their own licences, GPL included;
                        never linked into KaOS code (C-6)
  cmake/                toolchain files, modules
```

Every directory carries a `REGIME` file naming the rules its code obeys (freestanding
kernel, shared with the kernel, host only, user space); the build checks them
([HLD-12](hld/12-build-and-test.md)).

## 12. Open questions

The HLDs have answered the first six, and the owner accepted the answers with this document
(2026-12-21). Where an answer leaves the choice to a spike or a measurement, that still decides.

| # | Question | Answer |
|---|---|---|
| Q-1 | Does a per-team message connection scale? | One connection per sending team and looper, opened only once traffic is busy; a measurement on the board decides ([HLD-04](hld/04-messaging.md)) |
| Q-2 | Which TCP/IP stack? | FreeBSD's `netinet`/`netinet6` in net_server behind a shim; lwIP the fallback; a spike decides ([HLD-09](hld/09-networking.md)) |
| Q-3 | Which C library base? | LLVM libc for the portable parts, FreeBSD libc files where it has gaps, a KaOS OS layer ([HLD-10](hld/10-posix-and-toolchain.md)) |
| Q-4 | Which 2D rasteriser? | Blend2D (zlib) without its JIT, ThorVG (MIT) the fallback; spike SG-1 on the RV2 decides ([HLD-07](hld/07-graphics.md)) |
| Q-5 | Is the K1's GPU usable? | No: no open user space or redistributable firmware. The RV2 composes in software for good; the K3's GPU later through Mesa's PowerVR Vulkan driver ([HLD-07](hld/07-graphics.md)) |
| Q-6 | How much of the Media Kit survives? | The API; execution splits into a cycle mode for live audio and BeOS's timed mode for files and video ([HLD-08](hld/08-media.md)) |
| Q-7 | May the base system ship the Mozilla CA bundle (MPL-2.0) as data, and may GPL tools that are never shipped (Doxygen, packetdrill) be used in the build and tests? | **Decided by the owner (2026-12-21):** the CA bundle ships as data; GPL applications and tools are fine as separate programs on top of KaOS's services, never linked into KaOS code (C-6, KD-17) |
