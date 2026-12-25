// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The control area of a program's process (LLD-12.2 §3): what the kernel's process and the
// program's own share, besides the RAM.
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define KAOS_SYSHOST_TSAN 1
#endif
#if __has_feature(address_sanitizer)
#define KAOS_SYSHOST_ASAN 1
#endif
#endif
#ifndef KAOS_SYSHOST_TSAN
#define KAOS_SYSHOST_TSAN 0
#endif
#ifndef KAOS_SYSHOST_ASAN
#define KAOS_SYSHOST_ASAN 0
#endif

namespace kaos::syshost {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline constexpr u64 kPageBytes = 4096;
inline constexpr u64 kWindowBytes = u64{1} << 40;
// Outside each sanitizer's shadow.
inline constexpr u64 kWindowBase = KAOS_SYSHOST_TSAN ? 0x0100'0000'0000 : 0x2000'0000'0000;
// At its top, as on RV64: the support page, and above it the clock's, where RV64 has a hole.
inline constexpr u64 kWindowEnd = kWindowBase + kWindowBytes - 2 * kPageBytes;
inline constexpr u64 kSupportVa = kWindowEnd, kClockVa = kWindowEnd + kPageBytes;
inline constexpr u32 kSlotsPerDomain = 1024;

enum class SlotState : u32 { Kernel, User, Claimed, Dead };
enum class Entry : u32 { Syscall, Fault, Tick, Gone };
enum class Resume : u32 { Return, At, Leave };
// Leave it alone; step it to its next instruction of KaOS code; park it where it is.
enum class Force : u32 { No, Step, Park };
enum class Access : u64 { Read, Write, Execute };
enum class Op : u32 { Map, Unmap, Thread, Finish, Detach };
enum class ClockMode : u8 { Warp, Real, Manual };
enum class Build : u32 { Plain, Asan, Tsan };
inline constexpr Build kBuild = KAOS_SYSHOST_TSAN   ? Build::Tsan
                                : KAOS_SYSHOST_ASAN ? Build::Asan
                                                    : Build::Plain;

inline constexpr u32 kMagic = 0x484F534B; // "KSOH"
inline constexpr u32 kVersion = 1;
inline constexpr int kAreaFd = 3, kRamFd = 4; // in a program's process
inline constexpr char kStubMagic[9] = "KHOSTPG1";
inline constexpr u32 kStubBytes = 256;

// Calls that only the runtime makes, answered by the port and not by the kernel: the koid of what a
// handle's calls synchronise on (§4.10).
inline constexpr u64 kCallSyncKey = 0x4B4F'0001;
// A register (§4.9): its address, size, value and 1 to write. r1: the value read. Status 1: nothing
// is mapped there.
inline constexpr u64 kCallMmio = 0x4B4F'0002;
// kaos/syshost/host_io.h: a HostIo, the file, the place there or the device's address, the
// program's memory, and the bytes. r1: what was done, or -1.
inline constexpr u64 kCallHostIo = 0x4B4F'0003;
enum class HostIo : u64 { Size, Read, Write, DmaRead, DmaWrite };
inline constexpr u64 kHostIoBytes = 65536; // most in one call

// The tests' controls that are in the program's process.
enum Flaw : u32 {
	kFlawNoFlushOnFull = 1 << 0, // a full map is not flushed
	kFlawNoPcTest = 1 << 1,      // a tick parks a thread wherever it is
};

struct Header {
	u32 magic, version;
	u64 window_base, window_bytes;
	u64 support_at, clock_at; // in the RAM file
	u32 cores;
	Build build;
	u32 dead;            // futex: the process is gone
	u32 foreign_deliver; // faults outside the window go to the kernel
	u32 spin;            // before a sleep
	u32 flaws;
	u32 edges_off;  // §4.10's table: rows left out
	u32 parent;     // the kernel's process
	u32 max_maps;   // 0: the host's own limit; or the agent says ENOMEM after so many
	u32 stop_first; // SIGSTOP before the first thread, for a debugger
	u64 domain;     // its koid
	u8 reserved[256 - 88];
};
static_assert(sizeof(Header) == 256 && offsetof(Header, dead) == 48 &&
              offsetof(Header, domain) == 80);

// One at a time, under the domain's fill lock.
struct Request {
	u32 seq, ack; // futexes
	Op op;
	u32 slot;
	u64 va, ram_offset, bytes;
	u32 prot;
	std::int32_t result;
	u8 reserved[256 - 48];
};
static_assert(sizeof(Request) == 256 && offsetof(Request, va) == 16);

struct Slot {
	SlotState state; // futex
	Entry entry;
	u64 a[7]; // a call's number and a0-a5; a fault's address and access
	u64 r[5];
	Resume resume;
	Force force; // what the next tick does with a thread in host code
	u64 resume_pc, resume_sp, resume_a0;
	u32 tid;      // futex: 0 until the host thread waits here
	u32 declined; // ticks that found the thread in host code
	u64 start_pc, start_a0, start_a1, start_tp;
	u64 pc, sp, regs[6]; // where it stopped, and a0-a5's counterparts
	u64 koid;            // the KaOS thread's
	u64 exit_word;
};
static_assert(sizeof(Slot) == 256 && offsetof(Slot, r) == 64 && offsetof(Slot, resume) == 104 &&
              offsetof(Slot, tid) == 136 && offsetof(Slot, start_pc) == 144 &&
              offsetof(Slot, pc) == 176 && offsetof(Slot, koid) == 240);

struct Area {
	Header header;
	Request request;
	u8 reserved[0x1000 - 512];
	Slot slots[kSlotsPerDomain];
};
static_assert(offsetof(Area, slots) == 0x1000);

// §4.8, in a frame that every process maps.
struct ClockPage {
	u64 start_ns; // CLOCK_MONOTONIC at tick 0
	u64 warp_ns;
	u32 manual; // time is the warp alone
	u32 pad;
};
inline constexpr u64 kTickNs = 100; // 10 MHz

} // namespace kaos::syshost
