<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-01 — Boot and Platform

> **Status:** Accepted (2026-12-21). **Implements:** G-2, G-7, KD-2, KD-4, KD-5, KD-19.
> **Depends on:** [00-charter](../00-charter.md), [01-architecture](../01-architecture.md),
> Athanor 07 (platform), 04 §3 and §5 (layout, attributes), 05 §2 (wired and message
> interrupts), 10 §11 (panic record). **Detailed by:** the LLDs in §9.

## 1. Scope

**In:** the firmware chain on each target; the kernel image format and boot protocol;
the boot image handed to `init`; hart bring-up; the kernel's virtual layout under Sv39
(and Sv48); trap entry and exit; floating-point and vector state; timers, inter-processor
interrupts and remote fences; address-space identifiers; the interrupt controllers
(PLIC, APLIC with IMSIC); cache maintenance and page attributes; the kernel's devicetree
parse; the early console; entropy; the panic record; the platform report; and the two
platform layers, **Crucible-RV64** and **Crucible-Host**.

**Out:** the kernel core and its ABI ([HLD-02](02-kernel.md)); device drivers, including
the console driver that takes over from the early console, clocks, resets and the PMIC
([HLD-05](05-drivers.md)); the boot image's contents and `init`'s start sequence
([HLD-03](03-system-services.md)); how images are built and flashed ([HLD-12](12-build-and-test.md)).
The RISC-V IOMMU on the K3 is designed with streams in [HLD-02](02-kernel.md) §4.6 and
built in P4.

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-01.1 | One kernel image boots on QEMU `virt`, the Orange Pi RV2 and the BPI-SM10, from the firmware each ships, with no per-board build | G-2, KD-4 |
| R-01.2 | The kernel learns the machine only from the devicetree and from probing its own hart; no board table is compiled in | KD-4 |
| R-01.3 | The core names no architecture; everything RV64-specific is behind Crucible (Athanor `K.46`) | KD-5 |
| R-01.4 | Every Crucible function has a host implementation, so the core's paths run in host tests | G-7, KD-5 |
| R-01.5 | The kernel runs in the upper half of the address space; user space owns the whole lower half | Athanor Q30, Q35 |
| R-01.6 | Both boards run Sv39; QEMU may run Sv48. RAM above the Sv39 ceiling is reported and left unused (Athanor 07 §4) | KD-19, Athanor D2 |
| R-01.7 | A missing optional extension (`Zicbom`, `Svpbmt`, `Sstc`, `V`, AIA, `Zkr`) changes behaviour as Athanor 07 §6 says, and is reported, never assumed | KD-2, Athanor 07 §10 inv. 4 |
| R-01.8 | No vector or FP state stays only in a core's registers once its thread is off the core (Athanor 10 §6.1) | KD-19 |
| R-01.9 | Harts of a second vector length (the K3's A100s) are not started until core classes exist | KD-19 |
| R-01.10 | DMA buffers on non-coherent buses are maintained with `Zicbom` by the kernel at `Stream` attach and detach, and user drivers can do the same without a call where the CPU allows it (Athanor `R.10`, `R.11`) | Charter risk 3 |
| R-01.11 | A panic leaves a record the next boot prints, where the platform keeps RAM across a reset | Athanor D14 |
| R-01.12 | The kernel writes nothing to a device after its user-space driver holds the lease, except in a panic | KD-6 |

## 3. BeOS, and what changes

BeOS booted from its own boot loader (`zbeos`, later the Haiku-style `boot_loader`),
which read the boot volume, loaded the kernel and its boot modules (disk and file-system
drivers) and passed a "kernel args" structure. It ran on x86 and PowerPC with a BIOS or
Open Firmware and drove its interrupt controller and timer from kernel drivers.

| BeOS | KaOS | Why |
|---|---|---|
| Own boot loader that understands BFS | The board's firmware (OpenSBI, U-Boot) loads a kernel image and a boot image; no KaOS loader | KD-4. RISC-V firmware already loads Linux-format images; a loader would be a third implementation of SD, USB and NVMe |
| Boot modules: kernel drivers loaded by the loader | A **boot image** of user-space programs and drivers, mapped as `Memory` | KD-6: drivers are servers |
| Kernel args structure | The devicetree plus a few `/chosen` properties | One description, produced by firmware, already correct for the board |
| Kernel debugger on the serial port | Early console, then the log ring; a panic record; `debug` calls from user space (Athanor 10) | Charter §5.3 rule 1: no in-kernel debugger with all authority |
| 32-bit, then x86-64 later in Haiku | RV64 only, Sv39 | G-2 |

## 4. Design

### 4.1 Firmware chains

| Target | Chain | Kernel enters | Notes |
|---|---|---|---|
| **QEMU `virt`** | QEMU loads OpenSBI `fw_dynamic` (`-bios default`), the kernel (`-kernel`), the boot image (`-initrd`) and its own devicetree. OpenSBI enters the kernel in S-mode | `0x8020_0000` (RAM base + 2 MiB), MMU off, `a0` = hart, `a1` = devicetree | Development target. Variants: `-M virt,aia=aplic-imsic`; `-cpu rv64,v=true,vlen=256,zicbom=true,svpbmt=true,sstc=true` and with each removed, to exercise degraded paths |
| **Orange Pi RV2** (K1) | Boot ROM → FSBL (SPI NOR `fsbl`) → OpenSBI (`opensbi`, 192 KiB) → U-Boot (`uboot`) → `booti` of the kernel, boot image and devicetree from SD, eMMC or NVMe | Where `booti` places it (2 MiB-aligned in RAM), MMU off, same registers | **KaOS never writes the SPI NOR.** `bootinfo` and `fsbl` brick the board if damaged (K1 spec 15 §15.6). Install is a U-Boot boot script on the boot medium |
| **BPI-SM10** (K3) | Boot ROM → SPL → OpenSBI (SBI v2.0) with the RPMI firmware → U-Boot, all in 8 MiB SPI NOR → `booti` | As above | U-Boot loads `spacemit/<product_name>.dtb`; KaOS uses that devicetree (`k3-com260-ifx`). RAM size comes from firmware, not the devicetree's fixed 16 GiB (K3 README) |

UEFI (U-Boot's EFI, edk2 on QEMU) and ACPI with the RHCT are later (KD-4). Nothing in
this design prevents a small EFI stub from producing the same entry state.

### 4.2 Kernel image and boot protocol (KD-4)

The kernel is one ELF file linked at its upper-half address, converted to a flat
**RISC-V Linux `Image`** with the standard 64-byte header: two code words (a jump past
the header), `text_offset`, `image_size`, flags (little-endian), header version 0.2, the
deprecated `"RISCV\0\0\0"` magic and the `"RSC\x05"` second magic. U-Boot `booti` and
QEMU `-kernel` both accept it.

**Entry contract** (from the SBI specification's boot convention, which OpenSBI and U-Boot
follow): S-mode, `satp` = 0, interrupts disabled, `a0` = the boot hart's id, `a1` =
physical address of the devicetree. The boot hart need not be hart 0.

**The first instructions** run position-independent at the load address. They: clear
`.bss`; build an early page table that maps the image at both its load address and its
link address, and a **boot-only window** (`0xFFFF_FFFF_0000_0000`) through which the
devicetree and the boot image are read until the direct map exists; turn on Sv39; jump to the
link address; drop the identity mapping and, after boot, the window (LLD-01.1). This is the only
assembly beyond trap entry and context switch (C-2).

**Boot arguments.** `/chosen/bootargs` carries the kernel command line
(`kaos.console=`, `kaos.watchdog=`, `kaos.panic.reset=`, `kaos.maxcpus=`, Athanor's
options renamed). `/chosen/linux,initrd-start` and `-end` locate the boot image.
`/chosen/rng-seed` supplies entropy where firmware provides it (§4.12).

### 4.3 The boot image

The boot image is the initrd that firmware loads beside the kernel. It holds `init`, the
runtime loader, libroot, the boot servers and drivers, and their configuration: enough to
mount the root volume ([HLD-03](03-system-services.md) lists the contents).

**Format: `bootfs`** `[New]`, a read-only archive in which **every file starts on a 4 KiB
page**: a header page, a directory of fixed-size entries, a **string table** of UTF-8 paths,
attribute records (typed, BFS-style, so `BEOS:TYPE` and an application signature survive into
the boot volume), then the file data. Each entry names its file's offset, size, flags (`EXEC`,
`INIT` for the first program) and a **BLAKE3-256 digest** of its contents; the header carries a
checksum of the metadata. [LLD-01.7](../lld/01.7-bootfs.md) owns the exact layout.

The kernel checks only the header and the metadata checksum, loads the one program flagged `INIT`, and hands the image to `init` as one read-only `Memory`
(Athanor 08 §1). Because files are page-aligned, `init` and the runtime loader map a
program's segments straight from the image with no copy, and a file can become its own
`Memory` later by the kernel's slice operation ([HLD-02](02-kernel.md)). The kernel reads
no other file in it. The idea is Fuchsia's BOOTFS. cpio and tar were rejected: their payloads
are not aligned, so every program would be copied once at boot.

### 4.4 Harts

- The kernel reads `/cpus`. A hart is **usable** if its node is `okay`, its `mmu-type` is
  `riscv,sv39` or wider, and its ISA includes the floor (KD-2). Harts are numbered densely
  as **cores** 0..n−1 in devicetree order, the boot hart first; the core-to-hart table is in
  per-core data and the support page.
- **Secondary harts** are started by SBI HSM `hart_start(hartid, entry, opaque)`, one at a
  time, entering a physical trampoline with `a1` = their core record. Each probes itself
  (§4.5) before it joins the scheduler.
- **Classes.** A hart's class is the tuple (extension set, `vlenb`, cache-block sizes). In
  P1 every started hart must match the boot hart's class; a hart that does not is left
  stopped and reported. On the K3, harts 8–15 (A100, VLEN 1024, no H) are therefore never
  started (KD-19). Core classes in the scheduler ([HLD-02](02-kernel.md), Athanor 06 §1) lift
  this rule later.
- **Stopping a core** (warm boot, later hot-unplug) is SBI HSM `hart_stop` after it has left
  the scheduler.

### 4.5 Feature discovery

| Feature | Source | Use |
|---|---|---|
| Extensions | `riscv,isa-extensions` (string list), else parse `riscv,isa`; cross-checked by probing where safe (reading `vlenb`, `stimecmp`, `seed` with a trap guard) | Class, the platform report |
| Translation modes | `mmu-type`; then write `satp` with Sv48 and read it back | Sv39 on both boards (R-01.6) |
| `cbom` and `cboz` block sizes | `riscv,cbom-block-size`, `riscv,cboz-block-size` | Cache maintenance (§4.10); support page |
| Timer frequency | `/cpus/timebase-frequency` (24 MHz on the K1) | Time (§4.7) |
| ASID width | Write all ones to `satp.ASID`, read back | §4.8 |
| Vector length | `vlenb` CSR | Context size (§4.6) |
| Interrupt controller | `riscv,plic0` / `sifive,plic-1.0.0`; `riscv,aplic` + `riscv,imsics` | §4.9 |
| Console | `/chosen/stdout-path` | §4.11 |
| Reserved memory | `/reserved-memory`, `/memreserve/` | Never handed to the frame table |

**The Orange Pi RV2's shipped devicetree** (U-Boot's) gives `riscv,isa = "rv64imafdcv"`,
which names neither `Zba` nor `Zbb`, so the boot hart would fail the floor. KaOS ships its own
RV2 devicetree, compiled from the dual-licensed mainline `k1-orangepi-rv2.dts` and loaded by
the boot script (LLD-01.6 §6, LLD-12.3).

The kernel's devicetree reader (§4.13) is a bounded, read-only walker; it does not keep the
tree. It records the facts above in per-core and machine records.

### 4.6 Traps, and FP and vector state

- **Entry.** `stvec` points at one direct-mode entry. `sscratch` holds the core's record
  while in user mode and 0 in the kernel, so the entry tells a user trap (swap) from a kernel
  trap (zero). A user trap saves the 31 general registers, `sepc`, `sstatus`, `stval` and
  `scause` into the thread's frame and enters the core through Athanor's single upcall,
  `enter(core, cause, frame)`. In S-mode `tp` always holds the current core's record
  (LLD-01.2); the user's `tp` is in the frame.
- **The kernel is not preemptible and runs with `sstatus.SIE` clear** (Athanor 07 §5.1). An
  interrupt is taken only in user mode; the idle loop runs `wfi` with interrupts masked and
  handles what is pending when it wakes (LLD-01.2). A trap in kernel mode is a page
  fault on a user copy (fixed up through an exception table) or a panic.
- **The kernel is compiled without F, D or V** (`-march` with no float or vector letters), so
  no kernel code touches the FP or vector registers by accident; `sstatus.FS` and `VS` are
  `Off` while the kernel runs except in the save and restore routines.
- **Saving** `[New]`. RISC-V tracks whether a context has changed its FP and vector state
  (`sstatus.FS` and `VS` = Dirty). At switch-out the kernel saves the FP state if `FS` is
  Dirty and the vector state if `VS` is Dirty, into the thread's record; at switch-in it
  restores what the thread has and sets the field to Clean. A thread that never used vectors
  has `VS` = Off and costs nothing. This keeps R-01.8 with no first-use trap, and is cheaper
  than Athanor's built eager save on every switch (Athanor Q21).
- **Vector state size** is `32 × vlenb` plus five CSRs (`vstart`, `vtype`, `vl`, `vcsr`, and
  `vxrm`/`vxsat` inside `vcsr`): 1 KiB at VLEN 256 (K1 X60, K3 X100), 4 KiB at VLEN 1024
  (K3 A100). The thread record's vector area is sized by the largest class running, and taken
  from frames, not a heap (Athanor `K.1`).
- **Misaligned accesses** are not relied on; Clang's default for RV64 emits aligned code, and
  firmware's emulation of a misaligned access costs a trap into M-mode.

### 4.7 Time

- **Counter.** `time` (the `rdtime` instruction) at `timebase-frequency`. User mode reads it
  directly: the kernel sets `scounteren.TM`. `CY` and `IR` stay clear (cycle and instruction
  counts are a timing side channel and no program needs them).
- **One-shot timer.** With `Sstc`, the kernel writes `stimecmp` directly. Without it, it calls
  SBI `set_timer`, a trap into firmware per arm. Athanor's tickless model is unchanged: a core's
  timer is the sooner of its slice end and its earliest deadline.
- **Wall clock.** The devicetree has no time; the K1's and K3's RTCs are behind the PMIC or
  RPMI. The kernel starts with UTC unknown (0) in the support page; a user-space RTC driver
  sets it through a `Trap` function ([HLD-02](02-kernel.md)).

### 4.8 Address spaces, TLBs and remote fences

- **ASIDs** (Athanor Q34). The width is probed (§4.5). ASIDs are allocated by **generation**:
  a 64-bit counter whose low bits are the ASID; when the space runs out, the generation moves
  on, every core flushes its whole TLB at its next switch, and each address space takes a new
  ASID when next run. This is the scheme FreeBSD's arm64 pmap uses. With width 0 the kernel
  flushes on every switch.
- **Kernel mappings** are global (`G` bit), so a user ASID flush leaves them.
- **Shootdown.** Each address space records the cores that may hold its translations (Athanor
  07 §5.4). An unmap invalidates locally with `sfence.vma addr, asid` and sends the others an
  IPI carrying the range; they do the same. Ranges over 64 pages flush the whole ASID. With
  `Svinval` the local work uses `sinval.vma` between `sfence.w.inval` and `sfence.inval.ir`.
- **Why IPIs and not SBI `RFENCE`.** The kernel needs its own shootdown handler anyway: a
  core spinning for a lock must keep answering (Athanor 07 §5.2). SBI `RFENCE` is used only
  before the interrupt controller is up.
- **IPI transport.** On PLIC machines, SBI `send_ipi` (the firmware raises `SSIP` on the
  target). On AIA machines, a write to the target hart's IMSIC interrupt file, with no
  firmware call.

### 4.9 Interrupt controllers

Crucible owns the controller; drivers get `Line`s (Athanor 05 §3).

| | PLIC (QEMU default, K1) | APLIC in MSI mode + IMSIC (QEMU `aia=aplic-imsic`, K3) |
|---|---|---|
| Wired lines | Kernel programs priority, enables the source in one hart's S context, claims and completes | APLIC source is set to deliver an MSI (target hart, identity); the IMSIC raises it; the kernel reads `stopei` |
| Masking for `Line` delivery | Disable the source until `ACK` | Disable the source in the APLIC, or the identity in the IMSIC |
| Routing | One hart context per line; moved by rewriting enables | Target hart in the APLIC's target register |
| Message interrupts (MSI, MSI-X) | **None.** The K1's PCIe controllers raise their MSIs on PLIC lines 141–143 (K1 spec 09); the PCIe driver demultiplexes | IMSIC identities allocated per core; `lease` MSI operations (Athanor D17) |
| IPIs | SBI | IMSIC |
| Number of sources | From `riscv,ndev` | K3: 512 APLIC sources (K3 README) |

**AIA is the target shape.** The K3's APLIC delivers **only** through the IMSIC (K3 README:
no direct mode), so the MSI path must exist before any K3 device interrupt works. Direct-mode
APLIC is not implemented.

Each `Line` is routed **per line** from P1: when it is bound, the kernel points it at the
least-loaded core (Athanor D17), and it stays there until rebound. Nothing is routed to the
boot core by default ([LLD-01.4](../lld/01.4-interrupt-controllers.md)).

### 4.10 Cache maintenance and page attributes

- **Non-coherent DMA.** Every DMA master on the K1 and K3 that the specs describe is
  non-coherent (K1 03, 06, 07, 08, 09; K3 03, 08, 17). With `Zicbom` the kernel cleans
  (`cbo.clean`) before a device reads a buffer and **flushes** (`cbo.flush`) before a device
  writes one and again before the CPU reads what it wrote, a block at a time using the
  devicetree's block size. **KaOS issues no `cbo.inval` anywhere**, in the kernel or in user
  mode: an invalidate can drop a frame's zeroing still dirty in the cache and expose its
  previous owner's data (LLD-01.3 §4.5). The kernel does this at `Stream` attach and detach. For steady-state
  rings the user support page says whether user mode may issue CBOs (`senvcfg.CBCFE`, `CBIE`)
  and the block size, so a driver can clean descriptors without a call (Athanor `R.11`). The
  kernel enables `CBCFE` (clean and flush) for user mode and leaves `senvcfg.CBIE` = 00, so
  `cbo.inval` faults in U-mode. Where user mode may not run CBOs, a driver uses `lease`
  `STREAM_SYNC` ([HLD-02](02-kernel.md) §4.2).
- **Without `Zicbom`** a non-coherent `Stream` attach fails `Unsupported` and the report says
  so (Athanor 07 §6). QEMU devices are coherent, so the non-coherent path is tested by a QEMU
  CPU with `zicbom=true` and a debug option that makes Crucible treat a chosen device as
  non-coherent and checks that every handover is maintained.
- **Attributes** (Athanor `K.44`). With `Svpbmt`: `PMA` for `Cached`, `NC` for
  `WriteCombine` and `Uncached` (RISC-V has one non-cacheable, idempotent type), `IO` for
  `Device`. Attribute-pool blocks are removed from the direct map before use, as Athanor 04 §5
  requires. Without `Svpbmt`, device memory relies on the platform's fixed attributes (the
  PMAs firmware set), and `WriteCombine` and `Uncached` RAM fail `Unsupported`.
- **Instruction fetch.** After the kernel writes code it runs `fence.i` locally and, on other
  cores that may run the domain, through the shootdown IPI. User mode has no remote
  instruction-cache sync; the call is `mem` `SYNC_ICACHE` (Athanor D9).

### 4.11 Console

| Phase | Writer | Device |
|---|---|---|
| Before the page tables | Boot hart only | SBI DBCN (`sbi_debug_console_write`, SBI 2.0) if the firmware has it, else the legacy SBI `console_putchar` |
| Kernel running, no console driver | The kernel's console writer, under the console lock (Athanor 02 §10) | The `stdout-path` UART: a 16550 with `reg-shift` and `reg-io-width` from the devicetree (K1: 4-byte stride, unit-enable bit, K1 spec 11) and SBI DBCN as fallback |
| Console driver holds the UART's lease | **Nobody in the kernel** (R-01.12). The kernel keeps writing the log ring; the driver drains it to the UART | — |
| Panic | The kernel, ignoring leases | SBI DBCN if present, else the UART registers directly |

When the console driver takes the lease, Crucible is told through the lease's minting and
stops its UART writes in the same step.

### 4.12 Entropy

The kernel needs a seed for address-space layout randomisation and hash seeds, and passes
one to `init` for the user-space random service.

| Source | Where | Credited |
|---|---|---|
| `Zkr` `seed` CSR | If the hart has it (neither board is known to; board check) | Yes |
| `/chosen/rng-seed` | QEMU always; U-Boot when configured | Yes |
| Timer jitter at boot | Everywhere | No; mixed in only |
| K1 RNG at `0xF0703800` | User-space driver | **No.** K1 spec 18: may be a deterministic generator seeded from a timestamp |

With no credited source, the support page says so and `init`'s random service waits for one
(a driver's hardware source, or the user).

### 4.13 Devicetree handling

- The kernel's reader is a C++ walker over the flattened format (version 17), bounded by the
  blob's size, allocating nothing. It reads `/memory`, `/reserved-memory`, `/cpus`, `/chosen`,
  the interrupt controller nodes and `/soc` only to find those. It does not resolve
  `interrupts-extended` chains beyond the controllers it drives.
- The blob is copied into frames reserved at boot and handed to `device_manager` as a
  read-only `Memory` through `init` ([HLD-05](05-drivers.md)). User space may use libfdt (its
  BSD-2-Clause option) from `third_party/`.
- The kernel does not apply overlays.

### 4.14 Virtual layout

**Decision HLD-01-D1: the kernel lives in the upper half.** Athanor as built is
identity-mapped (Q35) with a user window of [128 GiB, 512 GiB) (Q30). That cannot work
under Sv39, whose lower half is only 256 GiB, and it puts the kernel in every user layout.

Sv39 (both boards; QEMU by default):

| Range | Size | Use |
|---|---|---|
| `0x0000_0000_0000_0000` – `0x0000_0000_0000_FFFF` | 64 KiB | Never mapped (null guard) |
| `0x0000_0000_0001_0000` – `0x0000_003F_FFFF_DFFF` | ~256 GiB | **User window** |
| `0x0000_003F_FFFF_E000` | 4 KiB | User support page (second-last page) |
| `0x0000_003F_FFFF_F000` | 4 KiB | Never mapped |
| `0xFFFF_FFC0_0000_0000` – `0xFFFF_FFDF_FFFF_FFFF` | 128 GiB | **Direct map** of RAM: a span from the lowest RAM address (Athanor 07 §4), 1 GiB and 2 MiB pages, never executable |
| `0xFFFF_FFE0_0000_0000` – `0xFFFF_FFEF_FFFF_FFFF` | 64 GiB | Kernel arenas, frame table, per-core stacks with guard pages |
| `0xFFFF_FFF0_0000_0000` – `0xFFFF_FFFE_FFFF_FFFF` | 60 GiB | Kernel device mappings (interrupt controller, early UART, panic page), attribute-pool aliases |
| `0xFFFF_FFFF_0000_0000` – `0xFFFF_FFFF_7FFF_FFFF` | 2 GiB | Boot-only window: the devicetree and boot image before the direct map exists (LLD-01.1) |
| `0xFFFF_FFFF_8000_0000` – top | 2 GiB | Kernel image (`-mcmodel=medany`) |

Under **Sv48** the upper-half ranges keep their addresses (they are the top of both
spaces), the direct map grows downward to cover RAM up to 1 TB, and the user window grows to
128 TiB. The user window's bounds and the support page's address are **in the support page
and in the auxiliary vector** a program receives, so no program assumes them (Athanor Q30).
The support page sits at the second-last page of whatever the window is.

The K1's RAM is split (`0x0` – `0x7FFF_FFFF`, then from `0x1_0000_0000`); the K3's starts at
`0x1_0000_0000` (16 GiB on the CoM260, to `0x4_FFFF_FFFF`). Both spans are far below the
128 GiB Sv39 ceiling.

### 4.15 Panic record

| Target | Location | Survives |
|---|---|---|
| QEMU | 112 MiB above RAM's start, as Athanor | `system_reset` (RAM kept) |
| Orange Pi RV2, BPI-SM10 | A `/reserved-memory` node `kaos,panic-record` if the boot script adds one; else the last page of the first RAM bank, removed from the frame table | A warm reset through SBI SRST or the SoC watchdog **if DRAM is kept in self-refresh**: board check. A reset through the P1 PMIC probably cuts DRAM power; the record is then lost, and the console is the only report |

The record is cleaned to memory with `cbo.flush` as it is written (Athanor 10 §11); without
`Zicbom` it is written through an uncached alias if `Svpbmt` exists, else not kept.

### 4.16 Firmware calls and firmware-owned registers

- **SBI extensions used:** BASE, HSM, TIME, IPI, RFENCE, SRST (reset and off), DBCN. Probed
  with `sbi_probe_extension`; legacy calls only as the console fallback.
- **Reset and power off** are `Trap` functions 1 and 2 (Athanor 05 §3) implemented by SBI SRST.
  **On the Orange Pi RV2, SRST is reported to hang under its OpenSBI 1.3** (VectraOS's RV2
  board notes); reset there goes through the SoC watchdog and power off through the P1 PMIC
  driver. Which of TIME and DBCN that firmware implements is reported, to confirm on the board
  (LLD-01.6 probes each and records `SBI_EXT_ABSENT`).
- **The K3's APMU page** (`0xD4282000`–`0xD4282FFF`, holding the CPU clock registers) is
  M-mode only: firmware traps an S-mode access and performs it, walking only Sv39 tables, one
  trap per access (K3 spec 20 §20.6). The kernel never touches it. The clock driver reaches it
  through a `Window`; whether firmware also emulates accesses from **U-mode** is unknown
  (Q-01.2). If it does not, the kernel offers a `Trap` function that performs a bounded list of
  32-bit accesses to that page on the driver's behalf.

### 4.17 The platform report

The report (Athanor 07 §6) is a read-only `Memory` given to `init` and summarised on the
console at boot. Expected content:

| | QEMU (default) | Orange Pi RV2 (K1) | BPI-SM10 (K3) |
|---|---|---|---|
| Translation | Sv39, or Sv48 if chosen | Sv39 | Sv39 (firmware limit) |
| IOMMU | None (virtio is coherent) | **None**: every DMA driver is trusted with all memory | Present (`0xC0F00000`), **not driven before P4**: every driver trusted |
| Coherent DMA | Yes | **No** | **No** |
| DMA reach limits | None | USB, EMAC: below 2 GiB or through a bus window; reported per device by `device_manager` | Some masters cannot reach 32-bit addresses at all (RAM starts at 4 GiB) |
| `Svpbmt` | If enabled | Expected yes (board check) | Expected yes (board check) |
| `Zicbom` | If enabled | Expected yes, 64-byte blocks (board check) | Expected yes (board check) |
| `Sstc` | If enabled | Expected yes (board check) | Expected yes (board check) |
| Interrupts | PLIC, or AIA | PLIC; PCIe MSI through PLIC lines | APLIC (MSI) + IMSIC |
| Cores | As configured | 8 × X60, VLEN 256 | 8 × X100 started; **8 × A100 not started** (KD-19) |
| Credited entropy | `rng-seed` | None known | None known |
| Firmware-mediated registers | — | — | APMU page, a trap per access |

### 4.18 Crucible

Crucible is a set of free functions and small types in namespace `crucible`, declared once
in `kernel/core/crucible.hpp` and defined twice: `kernel/crucible/rv64/` and
`kernel/crucible/host/`. The core calls them directly; there are no virtual calls, and the
build links exactly one implementation (Athanor 07 §1). Groups follow Athanor 07 §2:

| Group | Crucible-RV64 | Crucible-Host |
|---|---|---|
| Boot | Entry, `.bss`, early tables, devicetree facts, harts via HSM | A test fixture builds the facts (cores, RAM ranges, features) |
| Translation | Sv39/Sv48 tables: map, unmap, protect, translate; 4 KiB, 2 MiB, 1 GiB leaves; `PBMT`; A and D bits (hardware-managed if `Svadu`, else the kernel sets them at fault: Athanor 07 §6) | **The real RV64 Sv39/Sv48 table code** running on fake physical memory (LLD-01.8); faults raised by the test's accesses |
| TLB | `sfence.vma`, `Svinval`, IPI shootdown, ASID generations | Records invalidations, so tests check that every unmap was flushed on every recorded core |
| Caches | `cbo.*` by block size; `fence.i` and remote sync | Records maintenance; a checker flags a non-coherent handover with no clean or flush |
| Context | Frame of 31 registers + `sepc`, `sstatus`; FP and vector save keyed by `FS`/`VS` Dirty; restart a call (`sepc` −= 4) | A plain struct; "running" a thread is a test callback |
| Traps | `stvec` entry, `scause` decode to Athanor's causes | Tests call `enter()` with synthetic causes |
| Time | `rdtime`, `stimecmp` or SBI timer | A virtual clock the test advances |
| Interrupts | PLIC; APLIC + IMSIC; IPIs | An event queue the test fills |
| IOMMU | RISC-V IOMMU (P4) | A software model |
| Power | `wfi`; HSM stop; SRST | No-ops recorded |
| Barriers | §4.19 | `std::atomic` and `atomic_thread_fence` (sequentially consistent on the host) |
| Firmware | SBI; the APMU trap (§4.16) | Recorded |
| Console | §4.11 | Writes to the test's log |

Crucible-Host serves two kinds of test ([HLD-12](12-build-and-test.md)): **unit tests** of the
core on one host thread, and **model checks** in which the libraries' atomics are replaced by
the checker's ([HLD-02](02-kernel.md) §7).

### 4.19 Barriers on RVWMO

| Athanor primitive | RV64 |
|---|---|
| `load_acquire` | `ld` then `fence r,rw` (or `ld.aq` with `Zalasr` when present) |
| `store_release` | `fence rw,w` then `sd` (or `sd.rl` with `Zalasr`) |
| `full_fence` | `fence rw,rw` |
| `dma_fence` (descriptor visible to the device before the doorbell write) | Coherent: `fence w,o`. Non-coherent: `cbo.clean` of the descriptor's blocks, then `fence iorw,iorw`, then the doorbell write; a weaker fence only once the board litmus tests allow it (LLD-01.3 §4.5) |
| `fetch_add`, `exchange`, `fetch_max` | `amoadd.d`, `amoswap.d`, **`amomaxu.d`** (unsigned) with `.aq`/`.rl` as the order requires (Athanor 01 §3; LLD-01.3) |

The user support page names the `dma_fence` sequence for the machine (Athanor `R.10`).

## 5. Interfaces

| With | Interface |
|---|---|
| Kernel core ([HLD-02](02-kernel.md)) | `crucible.hpp` (§4.18); the upcall `enter(core, cause, frame)`; the machine and core records filled at boot |
| `init` ([HLD-03](03-system-services.md)) | The boot image `Memory`, the devicetree `Memory`, the platform report `Memory`, the log ring, the entropy seed |
| `device_manager` ([HLD-05](05-drivers.md)) | The devicetree; the root lease; `Line`s on PLIC and APLIC sources and MSI identities; the console handover (§4.11) |
| User programs | The support page: timer frequency, cores and their harts, cache-block sizes, whether user CBOs are allowed, `dma_fence` sequence, user window bounds, credited-entropy flag |
| Build ([HLD-12](12-build-and-test.md)) | Kernel ELF → `Image`; `bootfs` image builder; U-Boot boot script per board; QEMU command lines per variant |

## 6. Targets

| | QEMU `virt` | Orange Pi RV2 | BPI-SM10 |
|---|---|---|---|
| Firmware | OpenSBI `fw_dynamic` | Vendor FSBL, OpenSBI, U-Boot in SPI NOR (read-only to KaOS) | SPL, OpenSBI 2.0 + RPMI, U-Boot |
| Interrupts | PLIC or AIA (both tested) | PLIC | APLIC-MSI + IMSIC |
| Timer | `Sstc` if enabled, else SBI | `Sstc` expected (board check); 24 MHz | From devicetree |
| Console | `ns16550a` at `0x1000_0000`, or DBCN | UART0 `0xD4017000`, 4-byte stride, 115200 | UART0 `0xD4017000`, 115200, carrier header pins 3/4 |
| Harts started | All | 8 | 8 (X100 only) |
| First milestone | Everything in P1 | Serial console, all 8 harts, timer, PLIC (P2) | Serial console, IMSIC IPIs, APLIC lines (P4) |

## 7. Testing

| Level | What |
|---|---|
| Host | Crucible-Host fixtures for every core path; the devicetree walker against QEMU's, the K1's and the K3's blobs (the dual-licensed sources compiled with `dtc`) and fuzzed blobs; `bootfs` builder and reader round trip; the ASID allocator's wrap; layout constants (`static_assert` against the table in §4.14) |
| QEMU | Boot on 1, 4 and 8 harts; PLIC and AIA; each optional extension on and off, checking the platform report; `Sv39` and `Sv48`; a test driver that marks a virtio device non-coherent and checks maintenance; panic, record and the next boot's report; SBI SRST reset and off |
| Board | RV2: boot to the kernel console, all harts, timer accuracy against an external clock, the panic record across each reset path, CBO block size, ASID width, `dma_fence` litmus. SM10: the same, plus IMSIC IPIs and the firmware-mediated APMU page from S- and U-mode |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-01-D1 | **Upper-half kernel**, user space owns the lower half (§4.14) | Athanor's identity map | Does not fit Sv39's 256 GiB half; leaks the kernel into user layouts |
| HLD-01-D2 | **One image layout for Sv39 and Sv48**, kernel at the top, direct map growing down | A layout per mode | One link address; Sv48 only enlarges |
| HLD-01-D3 | **`bootfs`: a page-aligned read-only archive** loaded as the initrd (§4.3) | cpio, tar, a KFS image | Programs map straight from it; the kernel parses only a header |
| HLD-01-D4 | **FP and vector saved by `sstatus` Dirty state** (§4.6) | Eager save (Athanor as built); first-use trap (Athanor design) | No trap, no cost for threads without vectors, and state is never left in a core |
| HLD-01-D5 | **Kernel shootdown by IPI**, SBI `RFENCE` only before the controller is up | SBI `RFENCE` always | The kernel needs the handler for responsiveness while spinning; IMSIC IPIs avoid firmware |
| HLD-01-D6 | **ASIDs by generation** | Never recycle (Athanor as built) | 255-address-space limit is unacceptable |
| HLD-01-D7 | **AIA in MSI mode only; no direct-mode APLIC** | Both | The K3 has no direct mode; QEMU offers both, PLIC covers wired-only |
| HLD-01-D8 | **User mode may clean and flush cache blocks; nobody invalidates** (LLD-01.3) | No user CBOs; all CBOs | `R.11` without calls; an invalidate can expose a frame's previous contents |
| HLD-01-D9 | **The kernel stops writing the UART when a driver holds its lease** | Kernel keeps the console | Two writers on one device; KD-6 |
| HLD-01-D10 | **KaOS never writes the boards' SPI NOR** | Ship a KaOS U-Boot | Bricking risk (K1 15 §15.6); vendor firmware is adequate |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-01.1 Early boot and layout | The entry assembly; early tables; linker script; exact layout constants; per-core stacks and guards |
| LLD-01.2 Trap and context | Frame layout; entry and exit sequences; FP/vector save area and its sizing by class; the user-copy fixup table |
| LLD-01.3 Barriers and cache maintenance | Every primitive's instruction sequence; the non-coherent handover rules; litmus tests and their expected outcomes on both boards |
| LLD-01.4 Interrupt controllers | PLIC and APLIC/IMSIC drivers; identity allocation; IPI vectors; routing |
| LLD-01.5 Translation and TLB | Sv39/48 table code; `PBMT`; A/D handling; ASID generations; shootdown protocol |
| LLD-01.6 Devicetree reader and boot facts | Supported properties; bounds; the machine and core records; the platform report's format |
| LLD-01.7 `bootfs` | Final format, builder, checks |
| LLD-01.8 Crucible-Host | Fixtures, the virtual clock, the software page table and TLB recorder |

## 10. Open questions

| # | Question | Settle by |
|---|---|---|
| Q-01.1 | Do the K1 and K3 X60/X100 harts implement `Svpbmt`, `Zicbom`, `Sstc`, `Svinval`, `Svadu`, and what are their ASID widths and CBO block sizes? Read the devicetree, then probe | First board boot |
| Q-01.2 | Does the K3 firmware emulate U-mode accesses to the M-mode APMU page, or only S-mode? | Board test (§4.16) |
| Q-01.3 | Does any reset path on either board keep DRAM, so the panic record survives? | Board test |
| Q-01.4 | Does the K1's OpenSBI implement SBI DBCN and SRST shutdown? | First board boot |
| Q-01.5 | Is a UEFI path worth adding for the K3, whose firmware publishes ACPI tables in edk2 form but ships U-Boot? | P4 |
| Q-01.6 | Should the boot hart be the one firmware chose, or should KaOS always run core 0 on the lowest hart id? | LLD-01.1 |

## 11. References

- RISC-V Instruction Set Manual, Volume I (unprivileged; RVWMO, `Zicbom`, `Zkr`) and Volume II
  (privileged; Sv39/Sv48, `Sstc`, `Svpbmt`, `Svinval`, `Svadu`).
- RISC-V Supervisor Binary Interface specification (v2.0): BASE, HSM, TIME, IPI, RFENCE, SRST, DBCN.
- RISC-V Advanced Interrupt Architecture specification (AIA): APLIC, IMSIC.
- RISC-V Platform-Level Interrupt Controller specification.
- RISC-V IOMMU specification v1.0.
- Linux kernel documentation, RISC-V boot image header (the format, not the code).
- Devicetree Specification; the devicetree bindings for `riscv,isa-extensions`, `riscv,cbom-block-size`.
- Athanor design draft 4, files 04, 05, 07, 10.
- SpacemiT K1 specs 01, 03, 06–11, 15, 18; K3 README, 13, 17, 20.
- FreeBSD arm64 `pmap` (ASID generation allocator).
- Fuchsia BOOTFS (page-aligned boot file system).
