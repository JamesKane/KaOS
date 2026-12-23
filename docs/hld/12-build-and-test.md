<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-12 — Build and Test

> **Status:** Accepted (2026-12-21); Q-12.2 answered 2026-12-22; §4.3, §4.10, §4.12, D6 and
> Q-12.4 follow LLD-12.3 and LLD-12.4 since 2026-12-23.
> **Implements:** G-7, G-8, C-3, C-6, C-7, C-9, KD-5,
> KD-16, KD-17, KD-18; Charter §6 rules 4–6. **Depends on:**
> [01-architecture](../01-architecture.md), [HLD-01](01-boot-and-platform.md),
> [HLD-02](02-kernel.md), [HLD-10](10-posix-and-toolchain.md), [HLD-11](11-api-and-kits.md).

## 1. Scope

**In.** The build system and its structure; toolchain files; the image builder; the checks
that enforce the project's rules; the test framework; the test tiers (host, QEMU, board);
model checking, fuzzing and crash injection; performance-budget checks; CI; reproducibility;
debug and release builds; debugging with QEMU; version-control conventions.

**Out.** The toolchain port itself (HLD-10); the boot image's format (HLD-01); what each
subsystem tests (each HLD's §7). This HLD gives them the machinery.

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-12.1 | One command builds everything for a target from a clean tree with the pinned toolchain | KD-18 |
| R-12.2 | Every rule that a tool can check is checked in the build, and each check has a **control** that proves it can fail | Charter §6 rule 5 |
| R-12.3 | Every source file carries an SPDX line; KaOS files say `BSD-2-Clause`; `third_party/` files keep theirs and appear in the manifest | C-6, KD-17 |
| R-12.4 | A test runs at the earliest tier that can run it: host, then QEMU, then board | C-7, Charter §6 rule 6 |
| R-12.5 | The kernel core and every user-space component build and run their tests on the development host | G-7, KD-5, KD-16 |
| R-12.6 | Concurrent algorithms the design calls checked (rings, pins, supplies, stops, clones) are model-checked on the host before the kernel relies on them | Charter §6 rule 4 |
| R-12.7 | Each budget in architecture §9 and Athanor 07 §9 has a check that emits a budget line on the target it is judged on | G-4 |
| R-12.8 | Builds are reproducible: the same source and toolchain give byte-identical images | Charter §6 |
| R-12.9 | The release kernel contains no self-test code; a check proves it | Athanor D14 |

## 3. BeOS, and what changes

BeOS was built with Be's internal `make` system and shipped no tests. Haiku uses Jam and has
a unit-test framework of uneven coverage. KaOS takes its practice from Athanor's workspace
instead: labelled regimes, a check for every rule with its control, spike result files that
say what was not covered. CMake and Ninja replace Jam because the self-hosted toolchain
needs them anyway (KD-18).

## 4. Design

### 4.1 Build structure

A **CMake superbuild** at the top drives one sub-build per target configuration, each an
`ExternalProject` with its own toolchain file and build tree, all generated for Ninja:

| Sub-build | Toolchain file | Builds |
|---|---|---|
| `host` | `cmake/toolchain-host.cmake` (host Clang, libc++) | Host tools (image builder, resource compiler, ABI dumper), kernel core + Crucible-Host, `lib/`, libsys-host, kits and servers for host tests, the model checker, fuzzers |
| `kernel-rv64` | `cmake/toolchain-rv64-kernel.cmake` (`riscv64-unknown-none-elf`, `-ffreestanding -fno-exceptions -fno-rtti -nostdlib -mcmodel=medany -march=rv64imac_zicsr_zifencei_zba_zbb -mabi=lp64`: no F, D or V in compiled kernel code; the FP and vector save code enables them locally with `.option arch`, [LLD-12.6](../lld/12.6-build-and-qemu-runner.md)) | The kernel, debug and release (§4.9) |
| `llvm-kaos` | `cmake/toolchain-host.cmake` | The patched Clang/LLD (HLD-10 §4.11), built once per pin and cached outside the tree |
| `sysroot` | `cmake/toolchain-rv64-kaos.cmake` (`riscv64-unknown-kaos`, the patched Clang, `-march=rv64gc_zba_zbb -mabi=lp64d`) | libroot, libsys, libc++, libc++abi, libunwind, compiler-rt into a staging sysroot |
| `system` | `cmake/toolchain-rv64-kaos.cmake` | runtime_loader, kits, servers, drivers, file systems, apps |
| `images` | host tools | Boot images, disk images, SD card images (§4.3) |

`cmake --build build --target <image>` builds what an image needs and nothing else. Presets
(`CMakePresets.json`) name the common configurations: `host-test`, `qemu-plic`, `qemu-aia`,
`opi-rv2`, `bpi-sm10`.

**Pinned tools.** The LLVM version (stock LLVM 23 for P1, called by absolute path from `KAOS_LLVM_ROOT`;
one release and one commit for the KaOS patch set later), CMake and Ninja minimum versions, and QEMU
version are pinned in `tools/versions.txt`; the build refuses others (a check with its control: a fake
newer version must be refused).

### 4.2 Regimes

Every directory declares its regime in a `REGIME` file, and the build applies the regime's
flags; a directory with none fails the build. As in Athanor's workspace, shared code obeys
its strictest consumer.

| Regime | Where | Rules (checked) |
|---|---|---|
| **K** (kernel) | `kernel/`, `lib/` | Freestanding C++23; no exceptions, RTTI, heap, thread-safe statics or dynamic initialisers (`constinit` only); only the allowed headers of HLD-02 §4.5 (`<cstdint>`, `<cstddef>`, `<climits>`, `<limits>`, `<type_traits>`, `<concepts>`, `<utility>`, `<bit>`, `<atomic>`, `<array>`, `<span>`, `<optional>`, `<new>` placement only, and KaOS's `kstd`) |
| **K-core** | `kernel/core/` | K, plus no architecture name (`K.46`): the core must build against Crucible-Host alone |
| **S** (system) | `system/` | C++23 user space, exceptions and RTTI on; kit headers obey HLD-11 |
| **H** (host) | `tools/`, `tests/host/`, `lib/check/` | Host only; anything permitted |
| **T** (third party) | `third_party/` | Upstream's code and flags; never edited in place; patches in a series |

### 4.3 The image builder

A host tool, `mkimage`, written in C++ in regime H, builds:

| Image | Contents | Used by |
|---|---|---|
| **Boot image** | The kernel's boot file system (format: HLD-01): `init`, the servers and drivers needed to mount the root, a manifest | Every target |
| **Root disk image** | A KFS volume (HLD-06) built by `mkfs.kfs` (host build of the KFS server's code over a file), populated from the staging tree with attributes and MIME types | QEMU (`virtio-blk`), boards |
| **QEMU bundle** | Kernel `Image`, boot image, root disk, a run script with the machine configuration | QEMU tiers |
| **SD card image** | GPT: a FAT partition U-Boot reads (kernel `Image`, the board's devicetree, boot image, boot script), then the KFS root partition. On the Orange Pi RV2 there is no `extlinux.conf`: U-Boot would take it first and never run the script. The script stops both watchdogs U-Boot starts, the SoC's and the P1 PMIC's, and loads KaOS's own RV2 devicetree (LLD-12.3) | Orange Pi RV2, BPI-SM10 |

The board firmware (OpenSBI, U-Boot in SPI NOR) is the vendor's and is not rebuilt.
`mkimage` writes no timestamps except `SOURCE_DATE_EPOCH`.

### 4.4 Checks

Each check is a CMake test labelled `check`, run by `ctest -L check`, and each has a
`--control` mode that runs it on a fixture designed to fail and passes only if it fails.

| Check | Enforces | Control fixture |
|---|---|---|
| `check-spdx` | Every source, header, script, CMake file and document has an SPDX line in its first five lines; KaOS-owned files say `BSD-2-Clause` | A file with no line; a KaOS file saying `MIT` |
| `check-licences` | Every `third_party/` directory is in `third_party/MANIFEST` with name, version, upstream URL, SPDX licence; no licence outside the KD-17 list; no GPL/LGPL/AGPL text found by a licence scanner in `third_party/` or any linked KaOS directory (GPL programs live under `ports/`, which the check skips but requires a licence file for) | A fixture directory with a GPL `COPYING` under `third_party/` |
| `check-regimes` | Every directory has a `REGIME`; K-regime includes only allowed headers; K-core names no architecture | A K file including `<vector>`; a core file calling an RV64 function |
| `check-kernel-symbols` | The linked kernel has no undefined symbol and references no allocation, exception, RTTI or `__cxa_guard` symbol (Athanor's `check-kernel`) | An allocating fixture linked in |
| `check-release-kernel` | The release kernel names no self-test symbol (Athanor D14) | A release build with a test left in |
| `check-abi-layout` | `static_assert`s in `kernel/include/kaos/abi/` on every ABI struct's size, alignment and offsets; the same header compiled as C and as C++ for host and RV64 gives the same layout | A fixture header with a changed field |
| `check-kit-abi` | Kit exports against the previous release's ABI dump under HLD-11 §4.6's rules; every exported symbol has a version | A fixture library that adds a virtual mid-vtable |
| `check-headers` | Every public header compiles alone, `-Werror` (HLD-11 §7) | A header missing an include |
| `check-format` | `clang-format` (a project `.clang-format`, BeOS/Haiku style: tabs, `fName` members) | A misformatted file |
| `check-tidy` | `clang-tidy` with a project profile (bugprone, concurrency, performance, a KaOS plugin for "status_t ignored") on changed files | A fixture ignoring a `status_t` |
| `check-toolchain-link` | HLD-10 §7: §5.2 programs' objects link against the sysroot with no undefined symbol | A program using `fork` |
| `check-versions` | Pinned tool versions (§4.1) | A fake version |

### 4.5 Test framework

**HLD-12-D1: a small KaOS test framework, `ktest`**, BSD-2-Clause, in `lib/ktest`, with a
doctest-like surface (`TEST_CASE`, `CHECK`, `REQUIRE`, subcases), because the same tests must
run **freestanding** (the debug kernel's boot self-tests and Crucible-Host tests built in
regime K) and **hosted**. It emits one line per result in a fixed format that the QEMU and
board harnesses parse (§4.7). Hosted builds add death tests and sanitizer integration.

| Alternative | Licence | Why not |
|---|---|---|
| GoogleTest | BSD-3-Clause | Needs exceptions/`iostream`; not freestanding |
| Catch2 | BSL-1.0 | Same; heavy compile times |
| doctest | MIT | Close, but not freestanding; its macro surface is borrowed |

Ported upstream test suites (LLVM libc, FreeBSD `lib/libc/tests`, Haiku's unit tests) keep
their own frameworks inside `third_party/` and report through an adapter.

### 4.6 Host tiers

| Tier | What runs | Notes |
|---|---|---|
| **H1 unit** | `ktest` suites for `lib/`, the kernel core on Crucible-Host, libroot's OS layer, kits, servers' logic | Built with ASan+UBSan in one configuration and TSan in another; both run per change |
| **H2 model checking** | The concurrent algorithms of R-12.6 | §4.8 |
| **H3 integration** | Servers and kits wired together through **libsys-host** (KD-16): libsys's host implementation runs each domain as a host process over the real kernel core ([LLD-12.2](../lld/12.2-libsys-host.md)), so the registrar, vfs with KFS over a file, and the Application Kit run end to end | A headless app_server variant renders to an in-memory surface and compares against reference images (perceptual diff) |
| **H4 fuzzing** | libFuzzer targets: flattened `BMessage` parsing, ring headers and slots (`R.8`), KFS on-disk structures, devicetree parser, ELF loader, image translators, the vfs path resolver | Corpora in `tests/fuzz/corpus`; a short run per change, long runs nightly |
| **H5 crash injection** | KFS over a block device model that cuts power at every write boundary (and reorders unflushed writes within a flush epoch), then mounts and checks invariants; repeated over workloads | G-5; the device model is the test's, not the driver's |

### 4.7 QEMU tier

`tools/qemu-run` starts a QEMU bundle with a named machine configuration and drives it
through the serial console and QEMU's monitor. Tests are **console assertions**: the kernel
and `init` print `ktest` lines and named milestones; the harness matches them with
deadlines, and a missing line is a failure with the console log attached.

| Configuration | Machine | Why |
|---|---|---|
| `virt-plic-1` | `virt`, PLIC, 1 hart, Sv39 | Smallest; boot path |
| `virt-plic-4` | `virt`, PLIC, 4 harts, Sv39 | Default; K1-like interrupts |
| `virt-aia-8` | `virt,aia=aplic-imsic`, 8 harts, Sv39 | K3-like interrupts |
| `virt-sv48-4` | `virt`, Sv48 | Keeps Sv48 working (KD-2) |
| `virt-noext-4` | `-cpu rv64` with `Zicbom`, `Svpbmt`, `Sstc`, `V` off | The degraded paths (Athanor 07 §6) |
| `virt-gpu` | as `virt-plic-4` plus `virtio-gpu`, `virtio-keyboard`, `virtio-tablet`, `virtio-snd` | Desktop and media phases |

QEMU's emulation does not reorder memory like hardware and has no cache non-coherence; the
harness records that QEMU results are **functional evidence only**, as Athanor 09 §2 does.

**Debugging.** `qemu-run --gdb` starts QEMU's gdbstub halted; LLDB (preferred; part of the
pinned LLVM) or GDB attaches with the kernel's symbols and a scripts file that knows the
kernel's per-core and thread structures. User-space debugging goes through the
`debug_server` (HLD-03).

### 4.8 Model checking

The Athanor spikes ran on an exhaustive interleaving checker with a view-based weak memory
model (Athanor 02 §9, 09 §2). KaOS carries the **method** and rewrites the tool in C++ as
`lib/check` (regime H):

- Each modelled thread is a **stackful fiber** switched by a small assembly routine (not a C++20
  coroutine, which would force every function on the path to be rewritten, so the kernel would no longer
  run the checked code; LLD-02.8); every shared access through the world is a scheduling point, so the
  checker chooses the next thread at each one and explores all schedules up to a bound, with state
  hashing to prune.
- Memory model: every location keeps its write history; loads may read any write not older
  than the thread's view; release, acquire and fences join views, as S1's model did.
- The kernel's concurrent libraries are written **generic over a "world"** (template
  parameter providing atomics and locks), as Athanor's were, so the **same source** compiles
  into the kernel (real atomics) and into the checker (modelled atomics).
- Each model ships with **deliberate flaws** (a removed fence, an equality-tested tag) that
  must be caught, as Athanor's did; a model whose flaws pass is a failed check.
- Litmus tests (message passing, store buffering, load buffering) check the checker.

The models to port first are those the kernel needs in P1: S1 (rings), S2 (pins), then S9
(stops), S8 (supplies), S6 (quarantine), S5 (clone). HLD-02 §8 names which Athanor results
are accepted as evidence and which are re-run.

### 4.9 Debug and release builds (Athanor D14)

| | Debug | Release |
|---|---|---|
| Kernel self-tests at boot | Yes | No (checked, R-12.9) |
| Status-table check of every call's returns | Yes | No |
| Pin-rule assertions (Athanor 01 §3 rules 3–5) | Yes | No; the overflow guard stays (D8) |
| Panic record, stuck report, log ring | Yes | Yes |
| User space | `-O1 -g`, assertions, `_LIBCPP_HARDENING_MODE=debug` | `-O2 -g` (split debug info), `_LIBCPP_HARDENING_MODE=fast` |

### 4.10 Board tier

`tools/board-run` runs one test, described by the same `.qtest` file as in QEMU, on a board (LLD-12.4):

| Step | Orange Pi RV2 | BPI-SM10 |
|---|---|---|
| Console | USB-serial on the debug UART, 115200 8N1 | UART0 on the carrier's header (pins 3/4; carrier V2.0 swaps TX/RX) |
| Power control | None needed: the SoC's watchdog, set by the boot script, resets the board. A relay or smart plug is optional | To be shown (P4.k3) |
| Image delivery | The card's script waits in U-Boot and fetches each run by TFTP | Same; UFS stays untouched until the UFS driver exists |
| Recovery | The watchdog brings the board back to the waiting card; U-Boot in SPI NOR is never written by the harness | Same |

A **lock file** per board serialises users (as Athanor's `board-run` does). Board runs record
the board's identity (model, RAM, firmware version) with each result. Where
the watchdog does not bring the board back, it needs the owner's hand; the harness then says so instead of
waiting.

### 4.11 Performance budgets

Each budget in architecture §9 and the kernel's (Athanor 07 §9 as adjusted in HLD-02) has a
benchmark that prints one **budget line**:

```
BUDGET <name> target=<value><unit> measured=<median><unit> p99=<value> n=<runs> board=<id> build=<hash> PASS|MISS
```

Rules (from Athanor's practice): a budget is judged **only on a board**, never in QEMU; the
pass rule is written before the first run; a change that turns a PASS into a MISS fails the
board tier; results are kept in `tests/board/RESULTS.md` with the build hash. Host and QEMU
runs of the same benchmarks print `INFO` lines for trends only.

### 4.12 CI

**Local first** (HLD-12-D4): `tools/ci` runs, in order, `check` → H1 → H2 (short bounds) → H3 → H4 (60 s
per target) → QEMU configurations. The board tier runs with `--board <board>`, and with `--nightly` if a
board is configured and its lock is free. The same script is what any future runner invokes. A
**self-hosted runner** on the development machine (Forgejo Actions or GitHub Actions self-hosted, Q-12.1)
runs it on each push to `main` and the long jobs nightly (full model bounds, fuzzing hours, crash
injection, all QEMU configurations, board budgets).

### 4.13 Reproducible builds

`SOURCE_DATE_EPOCH` from the last commit; `-ffile-prefix-map=<src>=/kaos`; `llvm-ar` with
deterministic mode; `--build-id=sha1` in LLD; sorted inputs in `mkimage`; no host paths or
user names in any output. A nightly job builds twice in different directories and compares
images byte for byte.

### 4.14 Version control

- Git, one repository. Work is committed on the current branch, normally `main`; no feature
  branches unless the owner asks (C-9).
- A commit stages only the paths it changed. Commit messages: a subject naming the subsystem
  (`kernel:`, `kfs:`, `docs:`), a body saying why.
- `third_party/` updates are separate commits naming the upstream version.
- A pre-commit hook (optional, installed by `tools/install-hooks`) runs `check-spdx`,
  `check-format` on staged files.
- Tags mark phase exits (`p1-kernel` …) and releases.

## 5. Interfaces

| Provides | To |
|---|---|
| Toolchain files, presets, `REGIME` flags | every subsystem |
| `ktest`, `lib/check`, fuzz and crash-injection harnesses | every HLD's §7 |
| `mkimage`, `qemu-run`, `board-run`, budget lines | HLD-01, HLD-02, every subsystem |
| `check-*` | C-6, KD-17, Athanor D14, HLD-11's ABI rules, HLD-10's link test |

| Uses | From |
|---|---|
| The patched toolchain and sysroot | HLD-10 |
| Boot image format, board boot flow | HLD-01 |
| KFS format and `mkfs.kfs` | HLD-06 |
| libsys-host | HLD-02 (its ABI), KD-16 |

## 6. Targets

| Target | Tiers |
|---|---|
| Host (Linux x86_64; Linux riscv64 also supported for H1 so the kernel core's atomics are exercised natively on RISC-V) | H1–H5 |
| QEMU `virt` | §4.7 |
| Orange Pi RV2 | Board tier, budgets |
| BPI-SM10 | Board tier, budgets; A100 harts off (KD-19) |

## 7. Testing

This HLD's own machinery is tested by the controls of §4.4, the deliberate flaws of §4.8, the
checker's litmus tests, and a `ktest` self-test suite that checks failure reporting.

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-12-D1 | **Own `ktest`**, freestanding and hosted | GoogleTest, Catch2, doctest | One framework from kernel self-tests to kits (§4.5) |
| HLD-12-D2 | **CMake superbuild of per-target sub-builds** | One CMake tree with multiple toolchains | CMake allows one toolchain per build tree |
| HLD-12-D3 | **The checker rewritten in C++ with stackful fibers; algorithms generic over a world** | Keep Athanor's Swift checker for models | Models must compile from the same C++ source the kernel runs |
| HLD-12-D4 | **Local CI script first; a self-hosted runner calls it** | Hosted CI first | Boards and QEMU timing are local; one script avoids drift |
| HLD-12-D5 | **Budgets judged only on boards; QEMU is functional evidence** | Judge in QEMU | QEMU timing is not the hardware's (Athanor 07 §9) |
| HLD-12-D6 | **SD image with a FAT boot partition for U-Boot plus a KFS root** | Raw kernel on a partition; UEFI ESP | The vendor U-Boot reads FAT, and runs a script from it (KD-4, LLD-12.3) |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-12.1 `lib/check` | Coroutine scheduler, memory-model rules, state hashing, the world interface shared with the kernel |
| LLD-12.2 libsys-host | How domains, endpoints, rings, signals and faults are emulated; process or thread per domain |
| LLD-12.3 `mkimage` and SD layout | Partition layout, boot script, boot image manifest |
| LLD-12.4 Board harness | Recovery, TFTP delivery, console capture, lock protocol |
| LLD-12.5 Crash-injection device model | Flush semantics, reordering rules, invariant checks |

## 10. Open questions

| # | Question | Leaning |
|---|---|---|
| Q-12.1 | Which runner: Forgejo Actions or GitHub Actions self-hosted? | Whichever hosts the repository; the script is the same |
| Q-12.2 | libsys-host: one process with threads per domain (fast, no isolation) or a process per domain with shared memory (catches capability leaks)? | **Answered** (LLD-12.2 D-2, 2026-12-22): a process per domain, the only mode |
| Q-12.3 | Is a Linux riscv64 host (a third board, or the RV2 running Linux) worth keeping for H1/H2 on real weak memory? | Yes, nightly, once a spare board exists |
| Q-12.4 | SD-mux hardware or TFTP for image delivery? | **Answered: TFTP** (LLD-12.4 D-1), asked for by the waiting card; SD-mux only if boot-path tests need it |

## 11. References

- Athanor workspace `CLAUDE.md`: regimes, checks with controls, spike result rules.
- Athanor design 02 §9, 09 §2: the checker's memory model and what it did not show.
- CMake and Ninja documentation; QEMU `virt` machine documentation (RISC-V).
- LLVM libFuzzer and sanitizer documentation.
- Reproducible Builds project, `SOURCE_DATE_EPOCH` specification.
- Linux RISC-V boot image header specification (`Image` format), as used by U-Boot `booti`.
