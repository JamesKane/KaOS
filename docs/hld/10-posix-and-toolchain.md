<!-- SPDX-License-Identifier: BSD-2-Clause -->
# HLD-10 — POSIX Subset and the Toolchain Port

> **Status:** Accepted (2026-12-21); `/var/log` added, and §4.4 to
> §4.6 follow LLD-10.2 to 10.4, since 2026-12-22; `/var/lib` and `/opened` since 2026-12-23. **Implements:** G-6, C-3, C-5, KD-3, KD-12, KD-13,
> KD-17, KD-18. **Depends on:** [01-architecture](../01-architecture.md),
> [HLD-02](02-kernel.md), [HLD-03](03-system-services.md), [HLD-06](06-storage.md),
> [HLD-11](11-api-and-kits.md). **Answers:** architecture Q-3.

## 1. Scope

**In.** The POSIX part of libroot; the C library base under it; the LLVM runtime
libraries (libc++, libc++abi, libunwind, compiler-rt); the `riscv64-unknown-kaos` target
in Clang and LLD; the sysroot and the file-system layout of an installed system
(`find_directory()`); the shell and core utilities; the staged path from cross-building on
Linux to self-hosting (Charter P5).

**Out.** The native Kernel Kit API (HLD-11 §4, HLD-03); sockets themselves (HLD-09; this
HLD only names which socket calls the toolchain needs: none); the dynamic loader's
internals (an LLD, §9); the build system that drives cross-builds (HLD-12).

## 2. Requirements

| # | Requirement | Traces to |
|---|---|---|
| R-10.1 | Every program in Charter §5.2 builds from unmodified upstream source plus a small, upstreamable patch set, and runs | G-6, C-5 |
| R-10.2 | No POSIX interface is provided that no program on the list uses, until one does | C-5, KD-12 |
| R-10.3 | POSIX calls never grant authority the caller does not hold. A path resolves only inside the caller's namespace | KD-8 |
| R-10.4 | `fork()` is not provided. Process creation is `posix_spawn` | KD-12 |
| R-10.5 | All code linked into KaOS (libroot, runtime_loader, kits) is under a permissive licence; GPL programs may ship as separate programs under `ports/` | C-6, KD-17 |
| R-10.6 | Clang targets KaOS with a named OS triple, defaults to LLD and libc++, and finds the sysroot without flags | C-3 |
| R-10.7 | The POSIX layer is testable on the host against libsys-host | G-7, KD-16 |
| R-10.8 | Native kits never depend on the POSIX layer. POSIX is built on the Kernel Kit, not the reverse | KD-12 |

## 3. BeOS, and what changes

BeOS shipped a partial POSIX in libroot and a GNU user land (bash, GNU coreutils, gcc 2.9),
enough to port Unix tools. Haiku extended it toward full POSIX. KaOS keeps the idea that
POSIX is a porting layer inside libroot `[Be]` and changes the rest:

| BeOS | KaOS | Why (Charter §5.3) |
|---|---|---|
| `fork()` implemented by copying the team | No `fork()`; `posix_spawn` | Rule 4. Every program in §5.2 already uses `posix_spawn` or can (LLVM's `sys::ExecuteAndWait`, Ninja's subprocess, CMake through libuv). `fork` in a capability system must decide which handles the child inherits, which is exactly what `posix_spawn`'s file actions say explicitly. Baumann et al., "A fork() in the road" (HotOS 2019), argues the same |
| One global file system, Unix permissions mostly ignored | Paths resolve inside a capability namespace (HLD-03, HLD-06) | Rule 1 |
| Signals delivered by the kernel | Signals emulated in libroot (§4.5) | Athanor has no signal object; asynchronous notes are user-land's (Athanor 08 §2) |
| GNU tools and gcc | LLVM toolchain; BSD-licensed shell and utilities | C-3, C-6 |
| `/boot/beos/system/...` | `/system`, `/apps`, `/home` layout (§4.9) | Rule 2: one boot volume is no longer the model; names say what a directory holds |

## 4. Design

### 4.1 Deriving the surface

The interface groups below are those the listed programs use, judged from their sources'
portability layers (LLVM `lib/Support/Unix`, Ninja `subprocess-posix.cc` and
`disk_interface.cc`, CMake through its bundled libuv and KWSys, libunwind's
`dl_iterate_phdr` use) and from the FreeBSD shell and utilities. Each row is confirmed by
building the program against the sysroot in Stage 1 (§4.10): a missing symbol is the test.

| Group | Interfaces | Needed by | Maps onto |
|---|---|---|---|
| File descriptors | `open`, `openat`, `close`, `read`, `write`, `pread`, `pwrite`, `lseek`, `dup`, `dup2`, `fcntl` (`F_GETFD`/`F_SETFD`/`F_GETFL`/`F_SETFL`/`F_DUPFD_CLOEXEC`), `ftruncate`, `fsync` | everything | §4.2 fd table over Storage Kit node capabilities |
| Metadata | `stat`, `fstat`, `lstat`, `fstatat`, `utimensat`, `futimens`, `chmod`, `fchmod`, `access`, `faccessat` | LLVM, CMake, Ninja (mtimes), utilities | vfs node info (HLD-06). Mode bits are stored and reported; access is decided by capabilities (§4.3) |
| Directories | `opendir`, `readdir`, `closedir`, `fdopendir`, `mkdir`, `mkdirat`, `rmdir`, `unlink`, `unlinkat`, `rename`, `renameat`, `link`, `symlink`, `readlink`, `realpath`, `getcwd`, `chdir`, `fchdir` | all | vfs; cwd is libroot state (§4.3) |
| Memory | `mmap`, `munmap`, `mprotect`, `madvise` (advice only), `msync` | LLVM (`MemoryBuffer`, LLD output files), libc allocator | Kernel Kit areas: `Memory` + `vm_map` (HLD-02). File mappings use the fs server's `Paged` memory |
| Processes | `posix_spawn`, `posix_spawnp`, file actions (open, close, dup2, chdir), attributes (sigmask, setpgroup), `waitpid`, `wait`, `_exit`, `exit`, `getpid`, `getppid`, `kill` (to own children) | Clang driver, Ninja, CMake, shell | §4.4 |
| Pipes and polling | `pipe`, `pipe2`, `poll`, `select` | Ninja, CMake (libuv), shell | §4.6: a pipe is a ring pair; `poll` is a `Wait_Set` |
| Threads | `pthread_create`/`join`/`detach`/`self`/`equal`, mutexes, condition variables, rwlocks, `once`, keys (TLS), `pthread_sigmask`, `sched_yield`, `pthread_setname_np` | LLVM (ThreadPool), LLD (parallel link), libc++, CMake | Kernel Kit threads; locks on `addr_wait` (HLD-02) |
| Time | `clock_gettime` (`REALTIME`, `MONOTONIC`, `PROCESS_CPUTIME_ID`), `nanosleep`, `gettimeofday`, `time`, `localtime_r`, `gmtime_r`, `strftime`, `getrusage` (user/system time) | Ninja, CMake, LLVM `-ftime-trace`, `make`-like tools | Support page counter (Athanor 07 §3); time zones from the Locale Kit's tz database |
| Environment | `getenv`, `setenv`, `unsetenv`, `environ`, `getopt`, `sysconf` (`_SC_NPROCESSORS_ONLN`, `_SC_PAGESIZE`) | all | libroot; core count from the support page |
| Signals | `sigaction`, `signal`, `sigprocmask`, `raise`, `kill`, `sigemptyset` etc.; `SIGINT`, `SIGTERM`, `SIGCHLD`, `SIGPIPE`, `SIGSEGV`/`SIGBUS`/`SIGILL`/`SIGFPE` (crash reports), `SIGABRT` | Clang (crash recovery, `SIGPIPE`), Ninja (`SIGINT`), shell (job control subset) | §4.5 |
| Terminal | `isatty`, `tcgetattr`, `tcsetattr`, `tcgetpgrp`, `tcsetpgrp`, `ioctl(TIOCGWINSZ)` | Clang/Ninja colour and width; shell line editing | Terminal's pty server (HLD-07); a pty is a ring pair with a control channel |
| Dynamic loading | `dlopen`, `dlsym`, `dlclose`, `dlerror`, `dl_iterate_phdr`, `dladdr` | libunwind (`dl_iterate_phdr`), LLVM plugins (optional), CMake none | runtime_loader (HLD-03) |
| Users | `getuid`, `geteuid`, `getpwuid_r`, `getlogin` | CMake, shell prompt, `ls -l` | One fixed user per session: uid 1000, name from the user profile. No `setuid` |
| Locale | `setlocale` (C and C.UTF-8 only), `nl_langinfo(CODESET)`, `wchar` and multibyte functions for UTF-8 | libc++ `<locale>`, shell | UTF-8 always (KD-14); richer locales go through the Locale Kit, not POSIX |
| Misc | `uname`, `gethostname`, `getpagesize`, `mkstemp`, `mkdtemp`, `tmpfile`, `rand`/`arc4random`, `getentropy`, `fnmatch`, `glob`, `regcomp` | LLVM (temp files, `getentropy` for hashing seeds), CMake (`glob`, `regex`), shell | libroot; entropy from the kernel's source (HLD-02) |

**Not provided** in this version: `fork`, `vfork`, `exec*` replacing the image (spawn only;
a shell `exec` builtin is emulated by spawn-and-wait-and-exit, §4.8), `setuid` family, SysV
IPC, `mq_*`, POSIX shared-memory names (`shm_open`; LLVM does not need it), `aio_*`,
sockets (none of §5.2 needs them; HLD-09 provides them when a program does), `pthread_cancel`,
`ptrace`, `syslog` (maps to the log ring later), `flock`/`fcntl` record locks (§10 Q-10.3).

### 4.2 The file-descriptor table

POSIX descriptors are a **per-team table in libroot**, not a kernel object. Each entry holds:

| Field | Meaning |
|---|---|
| kind | file, directory, pipe end, pty, null, socket (later) |
| object | the capability: a node session (HLD-06), a ring pair, or a pty session |
| offset | current offset for a file, kept in libroot |
| flags | `O_APPEND`, `O_NONBLOCK`, `FD_CLOEXEC` |

Descriptors 0–2 are set up by the spawner from its file actions. The table is protected by
one benaphore; `read`/`write` take the entry, not the table. Duplicated descriptors share an
**open-file record** (offset and status flags), as POSIX requires, reference-counted in
libroot.

Shared offsets across teams (a parent and a spawned child both writing one inherited
descriptor) are needed by shells redirecting `>>` into a log, and by Ninja's output. They
are kept correct because the only cross-team sharing the toolchain does is `O_APPEND` writes
and pipes, both offset-free. A file inherited without `O_APPEND` gets **a copy of the offset
at spawn**; later moves are not shared. This departure is listed (§8 HLD-10-D5).

### 4.3 Paths, the working directory and permissions

- A team's **namespace** is a table of directory capabilities its launcher installed (HLD-03,
  HLD-06). Absolute paths resolve against the namespace root; `..` never leaves it.
- The **current directory** is a directory capability held by libroot; `chdir` resolves a
  path and swaps the capability. `*at()` calls take a descriptor's directory capability.
- **Permissions.** Mode bits are stored on nodes and returned by `stat` so that `ls -l` and
  CMake's install rules work. **They grant nothing**: whether a write succeeds is decided by
  the rights on the capability. `chmod` changes the stored bits, and setting the execute bit
  is how a file becomes launchable from the shell (the vfs checks it).
- `realpath` resolves within the namespace and returns namespace paths, which are what a
  program will pass back.

### 4.4 Processes: spawn and wait

`posix_spawn` is libroot code that calls the runtime_loader's `load_image` (HLD-03):

1. Create the child domain with the **parent's namespace** (or what the spawn attributes
   narrow it to), its environment and argument block.
2. Apply file actions to a **child descriptor table built in the parent**, then pass each
   surviving descriptor's capability into the child with `cap_copy` and a table image in its
   start block. Descriptors with `FD_CLOEXEC` are not passed.
3. Start the child's main thread. The child's libroot rebuilds its table from the image.

A **pid** is the domain's koid, for which the parent holds a `Domain` handle ([LLD-10.3](../lld/10.3-spawn.md)).
Children end with their parent, unless started with `SETSID` through `init`'s domain factory. `waitpid` waits
on the domain through a `Wait_Set` (Athanor 03 §5: a domain's bit 0 means it has ended) and
reads the exit code with `domain_info`. `getppid` returns the pid the parent passed in the
start block, or 1. A child's own children are invisible to its parent, as POSIX requires.
Process groups exist only in libroot, for the shell's job control (§4.8).

### 4.5 Signals, emulated

There is no kernel signal. libroot provides POSIX signal semantics for the subset in §4.1:

- **Each team has a control signal**, a kernel `Signal` whose sticky bits are its pending set, and a
  **signal thread**, created at the first `sigaction` or when a child is spawned, that waits on it and on
  the team's children ([LLD-10.2](../lld/10.2-signals.md)).
- **`kill(pid, sig)`** raises a bit of the target's control signal. Only the parent holds a handle for
  it. The terminal signals the shell, which passes the signal to its foreground group. There is no
  system-wide `kill`.
- **Delivery.** Default actions (terminate, ignore) are taken by the signal thread directly:
  termination calls `domain_kill` on its own domain with the code 2³² + `sig`, which cannot be
  mistaken for an exit status. For a child without a signal thread the parent does it. A handler is run
  **on the signal thread**, not by interrupting another thread, for `SIGINT`, `SIGTERM`,
  `SIGCHLD`, `SIGWINCH`. This differs from POSIX's "some thread is interrupted";
  the programs in §5.2 install handlers that set a flag or write to a self-pipe, which are
  correct either way. `EINTR` is returned only by calls that wait for events: `sigsuspend`, `poll`,
  `waitpid`, `nanosleep`, a terminal's `read` (LLD-10.2 §4.6).
- **Synchronous signals.** A fault (`SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`) is a kernel fault
  call to the team's fault endpoint (Athanor 01 §6). While a handler for one is installed, libroot binds
  that endpoint to a second helper thread, the **fault thread**, which answers "resume at a new pc"
  so that the handler **runs on the faulting thread** with a `ucontext`, as Clang's
  `CrashRecoveryContext` expects. A fault without a handler goes to the `debug_server`.
- `SIGPIPE`: a `write` to a pipe whose reader has gone (`PEER_GONE`) raises `SIGPIPE` in the writing
  thread and returns `EPIPE`.
- `sigprocmask` / `pthread_sigmask` mask delivery to the signal thread's handler dispatch;
  masked signals are held pending, one bit each.

### 4.6 Pipes, ptys and `poll`

A **pipe** is a queue in one shared `Memory` with a doorbell each way, for any number of writers and
readers in any teams; one that is killed half way does not stop the others
([LLD-10.4](../lld/10.4-pipes-and-ptys.md)). Its capacity is 64 KiB.
End-of-file is `PEER_GONE` with the queue empty. A **pty** is a pair of pipes to the terminal, a page
with its attributes, and an endpoint for `tc*` control. `poll` and `select` build a `Wait_Set` over the
descriptors' signals, check readiness first (no lost wakeup, Athanor 03 §5), then wait.
Files are always ready.

### 4.7 The C library base (answers Q-3)

| Option | Licence | For | Against |
|---|---|---|---|
| **LLVM libc** | Apache-2.0 WITH LLVM-exception | Same project and licence as the rest of the toolchain; written in C++; designed to be built in pieces with an OS layer the port supplies; already a full-build target on Linux riscv64; we must patch LLVM anyway | Younger: some areas (locale, `printf` corner cases, `stdio` on non-Linux) are less complete; its OS layer assumes Linux syscalls and must be rewritten for KaOS |
| FreeBSD libc | BSD-2/3-Clause mostly; some files differ (gdtoa, regex, tz, `contrib/`) | Mature, permissive, complete stdio/locale/regex | Large; built around FreeBSD's kernel interface and its build system; a long tail of per-file licence checks |
| musl | MIT | Small, clean, complete, well understood | Its internals assume Linux syscalls throughout; a non-Linux port means rewriting `src/` pieces anyway; C only |
| Own | BSD-2-Clause | Exactly what we need | `printf`, `strtod`, `regex`, `qsort`, math are years of correctness work |

**Recommendation (HLD-10-D1): LLVM libc for the OS-independent parts** (string, ctype,
stdlib, math, `printf`/`scanf` cores, `strtod`, time arithmetic), **built in overlay-free
"full build" mode with a KaOS OS layer we write** (file I/O, threads, time, spawn, signals,
`mmap`: §4.1–4.6 over libsys and the Kernel Kit). Where LLVM libc is missing a function the
toolchain needs, take it from **FreeBSD libc** file by file (each file's SPDX checked and
recorded in the manifest, KD-17), and offer the function upstream to LLVM libc when it
can be written cleanly. The fallback, if LLVM libc's coverage blocks Stage 1, is to take
FreeBSD's `stdio`, `regex` and `locale` wholesale.

### 4.8 Shell and utilities

| Need | Choice | Licence |
|---|---|---|
| POSIX shell for CMake-generated scripts and interactive use | **FreeBSD `sh`** (`bin/sh`) | BSD-3-Clause |
| Core utilities (`ls`, `cp`, `mv`, `rm`, `mkdir`, `cat`, `echo`, `test`, `sed`, `grep`, `find`, `xargs`, `sort`, `head`, `tail`, `wc`, `tr`, `cut`, `env`, `date`, `touch`, `diff`) | **FreeBSD utilities**, ported one at a time | BSD-2/3-Clause; each file checked |
| Line editing | FreeBSD `libedit` | BSD-3-Clause |
| Alternative for size | toybox | 0BSD |

FreeBSD `sh` uses `fork` for subshells and pipelines. The port replaces each fork site with
spawn of a fresh `sh` given the subshell's text, or with an in-process evaluation where the
shell already supports it (builtins in pipelines). This is the largest single patch in the
port; toybox's shell is the alternative if it proves too large (Q-10.1). Job control is kept
to `&`, `wait`, `jobs`, `fg`, `bg` and `^C`/`^Z` through the pty's foreground group.

### 4.9 The installed layout and `find_directory()`

BeOS put everything under `/boot` (`/boot/beos/system`, `/boot/home`, `/boot/apps`). Haiku
kept `/boot` with packaged and non-packaged trees. KaOS keeps one boot volume but names
directories by role, and the vfs presents each team's namespace with these names:

| Path | Contents | `find_directory()` constant |
|---|---|---|
| `/system/lib` | libroot, kits, runtime_loader (`/system/lib/runtime_loader`) | `B_SYSTEM_LIB_DIRECTORY` |
| `/system/servers` | servers | `B_SYSTEM_SERVERS_DIRECTORY` |
| `/system/add-ons/<kind>` | translators, media add-ons, input devices, drivers | `B_SYSTEM_ADDONS_DIRECTORY` |
| `/system/bin` | shell, utilities, toolchain | `B_SYSTEM_BIN_DIRECTORY` |
| `/system/data` | fonts, Unicode data, time zones, MIME database defaults | `B_SYSTEM_DATA_DIRECTORY` |
| `/system/develop` | headers, static libraries, crt objects: the sysroot (§4.11) | `B_SYSTEM_DEVELOP_DIRECTORY` |
| `/apps` | bundled applications | `B_APPS_DIRECTORY` |
| `/home` | the user's home | `B_USER_DIRECTORY` |
| `/home/config/settings` | per-application settings | `B_USER_SETTINGS_DIRECTORY` |
| `/home/config/add-ons`, `/home/config/bin`, `/home/config/lib` | user-installed parts | `B_USER_*_DIRECTORY` |
| `/var/log` | the system log (HLD-03 §4.11) | `B_SYSTEM_LOG_DIRECTORY` |
| `/var/lib` | state of the system's servers, such as the registrar's roster | — |
| `/opened` | files given to a program that takes paths (LLD-03.4 §4.4) | — |
| `/var/tmp`, `/tmp` | temporary files (`/tmp` per session) | `B_SYSTEM_TEMP_DIRECTORY` |
| `/dev` | the device namespace (HLD-05) | — |

`/system` is read-only to every team but the installer. A program's namespace contains only
the subset its manifest names (HLD-03); `find_directory()` returns `B_ENTRY_NOT_FOUND` for a
directory it was not given.

### 4.10 Stages to self-hosting (Charter P5, G-6)

| Stage | Where | Result |
|---|---|---|
| **0** | Linux host | Upstream Clang/LLD with the KaOS patch set (§4.11) cross-compiles the kernel (freestanding triple `riscv64-unknown-none-elf`) |
| **1** | Linux host | The patched Clang builds libroot (LLVM libc + KaOS layer), libc++, libc++abi, libunwind, compiler-rt builtins for `riscv64-unknown-kaos` into a sysroot. Every missing symbol in §4.1 found by linking §5.2's programs |
| **2** | Linux host → QEMU | Cross-built `clang`, `lld`, `llvm-ar`, `llvm-objcopy`, `ninja`, `sh`, utilities installed into a disk image; they compile "hello" and a kit test in QEMU |
| **3** | QEMU, then board | CMake cross-built; Ninja + CMake + Clang on KaOS build a small KaOS project (a kit test suite) |
| **4** | Board | KaOS-built Clang builds Clang (stage-2 bootstrap), compared with the cross-built one by output of a fixed test set |
| **Stretch** | Board | Python 3 (PSF licence, permissive) for LLVM's CMake configuration step and `lit` |

### 4.11 The toolchain port

**Triples.** `riscv64-unknown-none-elf` for the kernel and boot code (no patch needed);
`riscv64-unknown-kaos` for user space. The OS name `kaos` is added to LLVM's `Triple`.

**The patch set** (target: upstreamable, kept in `third_party/llvm-patches/` with a series
file):

| Component | Change |
|---|---|
| `llvm/TargetParser/Triple` | `Triple::KaOS` OS kind, parse and print `kaos` |
| `clang/lib/Basic/Targets` | `KaOSTargetInfo<RISCVTargetInfo>`: predefines `__KAOS__`, `__ELF__`, `__unix__` **not** defined (it is not Unix; programs test feature macros) |
| `clang/lib/Driver/ToolChains/KaOS.cpp` | A `ToolChain` subclass: default linker `ld.lld`, default C++ library `libc++`, runtime library `compiler-rt`, unwind library `libunwind`, sysroot default `/system/develop` on KaOS and `$prefix/sysroots/kaos` when cross, header and library paths, PIE by default, `-z relro -z now`, build ID |
| crt objects | `crt1.o` (entry: calls libroot's `__libc_start_main` equivalent), `crti.o`/`crtn.o` not used (init arrays only), `crtbegin`/`crtend` from compiler-rt |
| Dynamic linker | `PT_INTERP` = `/system/lib/runtime_loader` |
| `llvm/lib/Support` | A `Unix`-family port where possible, with KaOS cases for process spawn (no `fork`), signals (§4.5), and memory mapping |
| libc++ | Configured with LLVM libc as its C library; threads through pthreads; `<filesystem>` on §4.1; locale "C" and "C.UTF-8" only |
| libunwind | `dl_iterate_phdr` from runtime_loader; DWARF CFI unwinding (RISC-V has no other) |
| compiler-rt | builtins (soft-float not needed: LP64D), `crtbegin/end`; sanitizers and profile later |

**ELF and code model.** ELF64, RV64 psABI **LP64D**, `-march=rv64gc_zba_zbb` baseline (KD-2),
`medany` code model, PIE executables and shared libraries, `DT_RELR` relocations, `.init_array`
only. **TLS:** variant I as the psABI defines, with `tp` pointing at the thread control block;
initial-exec for libroot and the kits, local-exec in executables, general-dynamic for `dlopen`ed
add-ons, all supported by the runtime_loader. Thread pointer is set by `thread_create`
(Athanor 00 §6). Vector code is dispatched at run time from the support page's ISA word
(`ifunc`-style resolvers resolved by runtime_loader; HLD-11 §4.7).

**Resources** (KD-13) live in a section `.kaos.rsrc`; `llvm-objcopy` adds them; the
`rc`/`xres` tools that write them are KaOS tools in `tools/`.

## 5. Interfaces

| This HLD uses | From |
|---|---|
| libsys calls, rings, `addr_wait` locks | HLD-02 |
| `load_image`, namespaces, manifests, the team control endpoint | HLD-03 |
| Node sessions, path resolution, `Paged` file memory | HLD-06 |
| Pty server | HLD-07 (Terminal) |
| Sockets (later) | HLD-09 |

| This HLD provides | To |
|---|---|
| The POSIX subset in libroot | ported programs |
| The `riscv64-unknown-kaos` toolchain and sysroot | HLD-12's builds, users |
| The directory layout and `find_directory()` constants | HLD-03, HLD-06, HLD-11 |

## 6. Targets

Identical on QEMU, the K1 and the K3: the POSIX layer sees only libsys. Vector-dispatched
routines (`memcpy`, `strlen`) choose RVV on the X60 and X100 (VLEN 256) through the support
page; the A100 harts are off (KD-19). On the K1 a self-hosted LLVM build (Stage 4) is
memory-bound: boards with 8 GB are assumed.

## 7. Testing

| Tier | What |
|---|---|
| Host | The POSIX layer built against libsys-host (KD-16); LLVM libc's own unit tests built with the KaOS OS layer; a conformance subset from FreeBSD's `lib/libc/tests` (BSD) for the groups in §4.1 |
| Host | Signal emulation, spawn file actions, the fd table: model-checked where threads race (signal thread vs `waitpid`) with the interleaving checker (HLD-12) |
| QEMU | Stage 2 and 3 runs; a test per §4.1 group; the shell's own test suite (FreeBSD `bin/sh/tests`) |
| Board | Stage 4, timed |
| Link test | For each §5.2 program, the cross-link of its unmodified objects against the sysroot must have no undefined symbol (a check in HLD-12) |

## 8. Decisions

| # | Decision | Alternatives | Why |
|---|---|---|---|
| HLD-10-D1 | **LLVM libc for portable parts, FreeBSD libc to fill gaps, a KaOS OS layer** | FreeBSD libc whole; musl; own | §4.7 |
| HLD-10-D2 | **No `fork`; `posix_spawn`; `exec` emulated in the shell** | `fork` by copy-on-write clone (Athanor `mem_clone_cow`) | R-10.4; fork must decide inheritance of every capability implicitly; nothing in §5.2 needs it |
| HLD-10-D3 | **Signals emulated in libroot**, handlers on a signal thread except synchronous faults | Kernel signals | Athanor has none, and adding one would add an asynchronous kernel path for a porting layer |
| HLD-10-D4 | **Mode bits stored and reported, not enforced** | Enforce Unix permissions | Two authority systems would disagree; capabilities decide (KD-8) |
| HLD-10-D5 | **Offsets shared across teams only for `O_APPEND` and pipes** | A file-offset server shared between teams | Cost on every read; no listed program needs more |
| HLD-10-D6 | **FreeBSD `sh` and utilities**, toybox as fallback | mksh, NetBSD sh | Most mature permissive tree, already local (`../freebsd-src`) |
| HLD-10-D7 | **Layout `/system`, `/apps`, `/home`** | BeOS `/boot/beos`; Haiku `/boot/system` | Names by role; every team sees a namespace, so `/boot` as a prefix carries no meaning |
| HLD-10-D8 | **A named OS triple `riscv64-unknown-kaos`** carried as an upstreamable patch set | Reuse `riscv64-unknown-elf` with flags | R-10.6; a triple lets the driver find sysroot, linker and runtimes |

## 9. LLDs needed

| LLD | Must settle |
|---|---|
| LLD-10.1 The KaOS OS layer of libroot | Every §4.1 function's mapping, errno values, the fd table and open-file record layout |
| LLD-10.2 Signal emulation | The control signal, fault-to-handler frame layout for RV64 (`ucontext_t`), masks, pending set |
| LLD-10.3 Spawn | `posix_spawn`, children, `waitpid`, process groups. The start block is LLD-03.1's |
| LLD-10.4 Pipes and ptys | Ring formats, EOF and `EPIPE`, pty control messages and `termios` subset |
| LLD-10.5 The Clang/LLD port | The patch series, driver paths, crt contents, `runtime_loader` interface for TLS and `dl_iterate_phdr` |

## 10. Open questions

| # | Question | Leaning |
|---|---|---|
| Q-10.1 | Is replacing FreeBSD `sh`'s fork sites tractable, or is toybox's shell (spawn-friendlier) the better start? | Try FreeBSD `sh` in Stage 2; measure the patch size |
| Q-10.2 | Does CMake's bundled libuv need more than §4.1 (it uses `socketpair` for its signal pipe, and `epoll`/`kqueue`)? | A KaOS libuv backend over `poll`; confirm in Stage 3 |
| Q-10.3 | Record locks (`fcntl(F_SETLK)`): does any §5.2 program need them? LLVM refers to them, and takes a failed lock (LLD-10.5 §5.2) | `fcntl` answers `ENOLCK` until a program needs more |
| Q-10.4 | Should `__unix__` be defined for portability despite KaOS not being Unix? | No; revisit if many ports need it |
| Q-10.5 | LLVM libc's maturity for `stdio` on a non-Linux OS at the pinned LLVM version | Measure in Stage 1 before committing to D1's split |

## 11. References

- POSIX.1-2024 (IEEE Std 1003.1-2024), The Open Group Base Specifications Issue 8.
- A. Baumann, J. Appavoo, O. Krieger, T. Roscoe, "A fork() in the road", HotOS 2019.
- RISC-V ELF psABI specification (riscv-non-isa/riscv-elf-psabi-doc).
- LLVM project: libc, libc++, libunwind, compiler-rt documentation (llvm.org/docs).
- FreeBSD source tree, `bin/sh`, `lib/libc` (`../freebsd-src`).
- Be Inc., *The Be Book*, Kernel Kit and "POSIX" chapters.
