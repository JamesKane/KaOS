<!-- SPDX-License-Identifier: BSD-2-Clause -->
# 00 — KaOS Project Charter

> **Status:** Accepted (2026-12-21). **Owner:** the project lead.
> **Supersedes:** nothing. **Next:** [01-architecture.md](01-architecture.md).

## 1. Purpose

KaOS is a personal desktop operating system in the spirit of BeOS: one user at a
machine, a system that answers at once, media that never stutters, and an API that a
single programmer can hold in their head. It is built new, for 64-bit RISC-V, with
the security, storage integrity and hardware realities of 2026.

BeOS got several things right that no mainstream system has since taken whole:
pervasive threads behind a message-passing API, a file system with typed attributes
and live queries, a media graph built around latency, and a small, consistent C++
API. It also made choices that were reasonable in 1995 and are not now: no
protection between programs, kernel drivers, server-side drawing on the CPU, a fragile
C++ binary interface and a file system with no checksums. KaOS keeps the first list
and replaces the second, on a capability micro-kernel.

## 2. Vision

> Turn the machine on and it is ready. Every window answers within a frame. Sound and
> video play without a gap while the machine compiles LLVM. A file is found by what it
> is, not where it is. A program can reach only what it was given. Pulling the power
> loses nothing that was saved.

## 3. Goals

| # | Goal | Measured by |
|---|---|---|
| **G-1** | **A BeOS workalike.** The BeBook's kits, servers and way of working (Tracker, Deskbar, workspaces, replicants, queries, a window thread per window), recognisable to a BeOS programmer and user, adapted where 1990s decisions no longer hold (§5.3). The visual style is not BeOS's (§5.5) | The API map ([HLD-11](hld/11-api-and-kits.md)) covers the BeBook's kits, each item kept, changed or dropped with a reason |
| **G-2** | **64-bit RISC-V first.** RV64 is the first and, for now, only architecture. The kernel's core stays portable (Athanor `K.46`) so that others can follow | The kernel boots and runs the user land on QEMU `virt` and both boards (§4) |
| **G-3** | **A capability micro-kernel** built from the Athanor design: no ambient authority, user-space drivers, bounded kernel work, no kernel heap | [HLD-02](hld/02-kernel.md)'s conformance list against Athanor's invariants |
| **G-4** | **Responsiveness.** Input to pixels within one frame; audio without underruns under full load | Latency budgets in [01](01-architecture.md) §9, checked by tests on the boards |
| **G-5** | **Integrity.** A crash or power loss never corrupts the file system or loses committed data; every block is checksummed | Crash-injection tests of the file system ([HLD-06](hld/06-storage.md)) |
| **G-6** | **Self-hosting toolchain.** Clang, LLD and the LLVM tools run on KaOS and build KaOS programs | A KaOS-built `clang` compiles and links a kit test on the board |
| **G-7** | **Host-testable.** Everything that can run on the development host is tested there before it runs in QEMU or on a board | The test matrix in [HLD-12](hld/12-build-and-test.md) |
| **G-8** | **Designed before built.** Every subsystem has an accepted HLD, and an LLD where it needs one, before its code | The doc index ([README](README.md)) |

## 4. Targets

| Target | Role | What it exercises |
|---|---|---|
| **QEMU `virt` (riscv64)** | Primary development target until the boards are substantially working (C-7) | virtio devices, PLIC and AIA variants, any core count, Sv39/Sv48 |
| **Orange Pi RV2** (SpacemiT K1 / Ky X1) | First board | 8 × X60 (RVA22 + V), PLIC, **no IOMMU**, **DMA not cache-coherent**, several DMA masters limited to 2 GiB, Sv39 |
| **Banana Pi BPI-SM10** (SpacemiT K3 on the CoM260) | Second board | 8 × X100 (RVA23-class, H, V) and 8 × A100 harts with a **different vector length**, AIA (APLIC in MSI mode + IMSIC), a RISC-V IOMMU, Sv39 only on vendor firmware, UFS, PCIe Gen3 |

The two boards between them hit nearly every degraded path the kernel design names
(Athanor 07 §6): no IOMMU, non-coherent DMA, narrow DMA reach, Sv39, and unequal cores.
That is why they were chosen.

## 5. Scope

### 5.1 In scope

- The kernel (an implementation of Athanor), its RV64 platform layer and a host
  platform layer for tests.
- The boot path from the board's firmware (OpenSBI and U-Boot) to the first program.
- User-space drivers for the QEMU `virt` devices and the two boards' devices needed for
  a usable desktop: console, storage, network, USB input, display, audio.
- The servers: the BeOS set (registrar, app server, input server, media server, net
  server and the rest) and the new ones the micro-kernel needs (device manager, VFS).
- The kits: Support, Application, Interface, Storage, Media, Network, Translation,
  Locale, Device, and a Game kit's modern successor.
- A file system with BFS's semantics (attributes, indexes, live queries) on a
  crash-safe, checksummed design.
- Tracker, Deskbar, a terminal, and a small set of preferences and applications.
- A POSIX layer exactly large enough for §5.2's toolchain.

### 5.2 POSIX: as far as the toolchain needs (C-5)

POSIX is a **porting layer**, not the native API. Its scope is fixed by what these
programs need to build and run: **Clang, LLD, the LLVM binary tools, libc++, libc++abi,
libunwind, compiler-rt, CMake, Ninja and a POSIX shell with the core utilities**. Python
3 (needed to *configure* an LLVM build, not to run the compiler) is a stretch goal. A
POSIX interface no program on this list uses is out of scope until one does. `fork()` is
out: these programs use `posix_spawn` ([HLD-10](hld/10-posix-and-toolchain.md)).

### 5.3 What "BeBook as a guide" means

The BeBook (Be Inc., 1997–2000) is the reference for **what the system does and how
its API feels**. It is not binding. A BeBook decision is replaced when one of these is
true, and the replacing design cites the research or contemporary practice behind it:

1. It assumes **no protection between programs** (one address space for drivers, global
   ids anyone can guess, no permissions on ports or areas).
2. It assumes **1990s hardware**: 32 bits, a CPU that draws every pixel, a single core
   or few, bitmapped fonts, 8-bit text, no power management.
3. It **failed in practice**, as BeOS's own history or Haiku's experience shows (the
   fragile C++ ABI and its reserved slots; BONE's move of networking into the kernel).
4. Contemporary research or practice gives a **measurably better** answer that keeps
   the BeOS behaviour visible to applications (copy-on-write checksummed storage,
   client-side rendering with GPU composition, futex-style locks).

### 5.4 Non-goals

| # | Non-goal | Why |
|---|---|---|
| **NG-1** | Binary compatibility with BeOS R5 or Haiku | Different ISA, different ABI; the gcc2 ABI is one of the things being replaced |
| **NG-2** | Source compatibility guaranteed with BeOS or Haiku | Familiar, not identical. Porting a Haiku program should be work measured in hours, not a recompile |
| **NG-3** | Full POSIX, a Linux syscall layer, or running Linux binaries | C-5 |
| **NG-4** | Servers, multi-seat, or a multi-user time-sharing system | A personal machine. Capabilities give isolation without accounts; multiple user profiles may come later |
| **NG-5** | Other architectures before the RV64 boards work | G-2. The kernel core stays portable so it is a later choice, not a rewrite |
| **NG-6** | Running as a virtualisation host | Athanor's non-goal; the K3's H extension is not used |
| **NG-7** | Real-time certification | Deadline scheduling serves media; no hard real-time promise is made |
| **NG-8** | BeOS's visual style (the yellow tab, bevelled grey controls, its icons and metrics) | Dated; replaced by a contemporary design that keeps pre-tablet desktop conventions (§5.5) |

### 5.5 Visual design and the human interface guidelines

KaOS does **not** reimplement BeOS's 1990s visual style: the yellow window tab, the bevelled
grey controls, the bitmap-era icons and metrics. It gets a **contemporary visual design**
that keeps the conventions of the **desktop before tabletisation**: a pointer and keyboard
first, a menu bar and menus that show every command, visible controls with clear
affordances, dense layouts sized for a mouse rather than a finger, keyboard shortcuts and
full keyboard navigation, overlapping resizable windows, and no hidden gestures or
hamburger menus standing in for menus. The KaOS **Human Interface Guidelines** (HIG) will
write these down.

The visual design and the HIG are their **own phase of research and prototyping (P6)**,
before a release candidate. It studies the desktop guidelines of that era and what later
systems lost or gained, prototypes on the running system, and tests with users. Until P6,
the desktop uses a **plain interim theme**. Nothing before P6 may hard-code a look: the
app_server's decorators and the Interface Kit's controls take their appearance from theme
data ([HLD-07](hld/07-graphics.md)), so P6 changes data and drawing code, not APIs.

## 6. Engineering discipline

1. **Documents before code (G-8).** Charter, then architecture, then an HLD per
   subsystem, then an LLD wherever an HLD's detail is not enough to write code from
   (data layouts, protocols, state machines, on-disk formats, ABIs). An HLD says which
   LLDs it needs.
2. **A decision is written where it is made.** Architecture decisions are `KD-n` in
   [01](01-architecture.md) §10, with the alternatives and why they lost. A design
   decision in an HLD is numbered there and listed in 01 §10 if it crosses subsystems.
3. **Research is cited.** A replacement of a BeOS decision (§5.3) names the paper,
   standard or system that justifies it. A claim with no source is marked as the
   designer's judgement.
4. **Spikes settle doubts before the design leans on them.** A spike has a pass rule
   written before it runs and a result file that says what it did not cover. Athanor's
   spikes S1–S9 carry over as evidence for its parts; KaOS re-runs the ones whose
   evidence came from another language or architecture ([HLD-02](hld/02-kernel.md) §8).
5. **Every rule has a check.** A rule that can be checked by a tool (licence lines,
   kernel freestanding rules, ABI layouts) is checked in the build ([HLD-12](hld/12-build-and-test.md)).
6. **Host first, QEMU second, board third** (C-7). A test runs at the earliest of the three
   that can run it.

## 7. Constraints

| # | Constraint |
|---|---|
| **C-1** | The kernel's base design is **Athanor draft 4**. Departures are recorded in [HLD-02](hld/02-kernel.md) with a reason |
| **C-2** | **Modern C++** (C++23, adopting C++26 features as Clang supports them) and **assembly only where C++ cannot do the job** (entry, trap, context switch, early boot, a few barriers) |
| **C-3** | **Clang/LLVM** is the only toolchain. No GCC-only extension is used |
| **C-4** | The **BeBook is a guide**, not a binding document (§5.3) |
| **C-5** | **POSIX only as far as the toolchain needs** (§5.2) |
| **C-6** | **BSD-2-Clause** for all KaOS code, with an `SPDX-License-Identifier: BSD-2-Clause` line in every source file. Third-party code **linked into KaOS** (kernel, libraries, kits, servers, drivers) keeps its own permissive licence and SPDX line, lives under `third_party/`, and is listed in one manifest. **No GPL, LGPL or AGPL code is linked into KaOS code.** GPL-licensed **programs** (applications, tools) may be used in the build and tests and may ship with the system, as separate programs that run on KaOS's services; they live outside the KaOS tree's linked code (`ports/`), with their licence texts (the owner, 2026-12-21) |
| **C-7** | **QEMU** is the target until the boards make substantial progress; **host tests** come first wherever possible |
| **C-8** | **Hardware facts from GPL sources cross the Chinese wall only as specifications** (`../chinese-wall`). Permissive sources (FreeBSD, NetBSD, OpenBSD, vendor BSD/MIT code, public manuals, devicetree sources under dual licence) are read directly first. A device with no wall spec probably has a BSD driver to learn from |
| **C-9** | Work is committed on the current branch, normally `main`; branches only when the owner asks |

## 8. Stakeholders and roles

| Role | Who | Decides |
|---|---|---|
| Owner | The project lead | Goals, scope, acceptance of every document, every `KD-n` |
| Designer and implementer | The project lead, with AI assistance | Drafts, spikes, code, within accepted documents |
| Dirty-room reader | Separate session, `../chinese-wall` | Hardware specifications from GPL sources; never writes KaOS code |

## 9. Phases and exit criteria

Each phase ends with a demonstration on the named targets. Dates are not set.

| Phase | Name | Exit criterion |
|---|---|---|
| **P0** | Design | Charter, architecture and all HLDs Accepted; the LLDs for P1 written; spikes S1/S2 re-run in C++ on the host |
| **P1** | Kernel | The kernel boots on QEMU `virt` (4 harts), passes its host and QEMU tests, and runs a first program that makes calls, rings and faults across domains |
| **P2** | Base system | Device manager, console, virtio block and net, VFS and the file system, registrar and a shell on QEMU; the kernel and a serial shell on the Orange Pi RV2 |
| **P3** | Desktop | App server, input server, Interface Kit, Tracker and Deskbar on QEMU (virtio-gpu) and on the RV2's HDMI |
| **P4** | Media and network | Media server and kit, audio on both QEMU and the RV2, TCP/IP, the BPI-SM10 booting to the desktop |
| **P5** | Self-hosting | §5.2's toolchain runs on KaOS and builds a KaOS program on a board (G-6) |
| **P6** | Visual design and HIG | Research and prototyping (§5.5): the KaOS HIG and visual design Accepted, implemented as the default theme, and tested with users. A release candidate follows P6 |

## 10. Risks

| # | Risk | Response |
|---|---|---|
| 1 | **Scope.** A whole desktop OS is very large | Phases with demonstrable exits; reuse permissive third-party libraries (fonts, codecs, a TCP/IP stack) instead of writing them |
| 2 | **GPUs.** Both boards' GPUs are Imagination PowerVR parts; the open driver for the K3's is young, the K1's has none open in user space | Composition must work in software first (KD-10); the GPU path is a later, separate goal |
| 3 | **Non-coherent DMA everywhere** on the K1 and K3 | Cache maintenance (`Zicbom`) is in the kernel's platform layer from the start, and QEMU tests run with a non-coherent model where possible ([HLD-05](hld/05-drivers.md)) |
| 4 | **Athanor was built in Swift for arm64 and amd64**; its RV64 layer was never built | The RV64 platform layer is new work and is designed first ([HLD-01](hld/01-boot-and-platform.md)) |
| 5 | **Vendor-firmware limits** (the K3's firmware walks only Sv39 tables, and some register pages are M-mode only) | The platform layer runs Sv39 on both boards, and treats firmware-mediated registers as slow paths |
| 6 | **Toolchain support for a new OS triple** | Start with a freestanding triple and a hosted triple carried as a small LLVM patch set; upstream when stable ([HLD-10](hld/10-posix-and-toolchain.md)) |
