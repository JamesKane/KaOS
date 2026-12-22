// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The call self-test (LLD-02.1 §8 on QEMU). ucalls.S makes each call of kCases with a pattern in
// every register and stores what the call left; UCALLS_NEXT judges it here: the status, the
// results, and that only a0-a4 changed. Then a thread reads core 1's load words through the
// support page a million times while two others yield to each other there, and `rdtime` with the
// page's numbers must be the kernel's clock. It starts when the scheduler's self-test is over.
#include "kthreads.hpp"

#if KAOS_DEBUG

#include "boot.hpp"
#include "console.hpp"
#include "facts/facts.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "ucalls_layout.h"

#include <kaos/abi/calls.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/version.h>
#include <kaos/memory/frame.hpp>
#include <libc-min/string.h>

extern "C" {
extern const char ucalls_image[], uc_cases[], uc_exit[], uc_spin[], uc_yield[], uc_read[],
    ucalls_end[];
#if KAOS_TRAP_FLAWS
extern kaos::crucible::u32 g_trap_flaw;
#endif
}

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using object::Kind;
using object::Status;

// ---- What the test keeps ------------------------------------------------------------------------

enum Slot : u32 { Self, Me, Weak, Tmp, Ctx, Ctx2, Exiter, Spinner, kSlots }; // handles

constinit u64 g_handles[kSlots];    // in the test domain's own table
constinit object::CapTable g_table; // the kernel's side of the test
constinit u64 g_domain_handle, g_context_handle, g_thread_handle;
constinit core::object::DomainSlot* g_domain;
constinit ThreadSlot* g_main;
constinit u8* g_data;        // UCALLS_DATA, through the direct map
constinit u64 g_thread_koid; // the thread the last thread_create made
constinit u32 g_case, g_failed;
constinit bool g_asked; // g_case has been handed out
constinit u64 g_since;  // of a case that is repeated until it holds
constinit bool g_torn;  // the control: the reader ignores the sequence
constinit u64 g_memory_seq;
constinit ThreadSlot* g_yielders[2];

constexpr u64 kReads = 1'000'000;
constexpr u64 kSecond = 1'000'000'000;

// ---- User addresses -----------------------------------------------------------------------------

constexpr u64 kBuffer = UCALLS_DATA + UCALLS_BUFFERS;
constexpr u64 kArgs = kBuffer, kConfig = kBuffer + 0x100, kOut = kBuffer + 0x200,
              kText = kBuffer + 0x300;
constexpr u64 kVm = 0x300000; // where the memory cases map
constexpr u64 kUnmapped = 0x500000, kKernel = layout::DMAP_BASE_SV39;
constexpr u64 kFixedRw = u64(KAOS_PROT_READ) | KAOS_PROT_WRITE | KAOS_MAP_FIXED;
constexpr u64 kPageEnd = UCALLS_DATA + 4096;

template <class T> T& at(u64 va)
{
	return *reinterpret_cast<T*>(g_data + (va - UCALLS_DATA));
}
u64 uva(const char* label)
{
	return UCALLS_CODE + u64(reinterpret_cast<uptr>(label) - reinterpret_cast<uptr>(ucalls_image));
}

// ---- The cases ----------------------------------------------------------------------------------

constexpr u64 kRef = u64(0x5AFE) << 48;        // an argument that is a handle of g_handles
constexpr u64 kReadOnly = kRef | u64(1) << 32; // the support page's address
constexpr u64 ref(Slot s)
{
	return kRef | s;
}
u64 argument(u64 a)
{
	if (a >> 48 != kRef >> 48) {
		return a;
	}
	return a == kReadOnly ? layout::support_page(g_vm_mode) : g_handles[u32(a)];
}

struct Case {
	u64 number;
	u64 a[6];
	u32 want;
	u32 save;                  // the slot a1 goes to, or kSlots
	void (*prepare)();         // may be null
	bool (*check)(const u64*); // a0-a4 as the user saw them; repeated for a second until true
};
constexpr Case plain(u64 number, u32 want, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0, u64 a3 = 0)
{
	return {number, {a0, a1, a2, a3, 0, 0}, want, kSlots, nullptr, nullptr};
}
constexpr Case vm_map(u32 want, u64 memory, u64 first, u64 pages, u64 hint, u64 prot)
{
	return {KAOS_SYS_VM_MAP, {ref(Self), memory, first, pages, hint, prot}, want, kSlots, nullptr,
	        nullptr};
}
constexpr Case save(Slot s, Case c)
{
	c.save = s;
	return c;
}
constexpr Case before(void (*prepare)(), Case c)
{
	c.prepare = prepare;
	return c;
}
constexpr Case holds(Case c, bool (*check)(const u64*))
{
	c.check = check;
	return c;
}

constexpr u32 kSelfRights = KAOS_RIGHTS_COMMON;

void good_args()
{
	auto& a = at<kaos_thread_args>(kArgs) = {};
	a.sched = g_handles[Ctx];
	a.pc = uva(uc_exit);
	a.arg0 = 40;
	a.arg1 = 2;
	memcpy(a.name, "exiter", 6);
}
void good_config()
{
	auto& c = at<kaos_sched_config>(kConfig) = {};
	c.kind = KAOS_SCHED_FIXED;
	c.priority = 120;
}
bool all_zero(const u64* r)
{
	return (r[1] | r[2] | r[3] | r[4]) == 0;
}
bool exited(const u64*, std::int64_t code)
{
	const auto& i = at<kaos_thread_info>(kOut);
	return i.state == KAOS_THREAD_EXITED && i.exit_code == code;
}

constexpr Case kCases[] = {
    // Numbers and operations with nothing behind them.
    holds(plain(0, KAOS_UNSUPPORTED), all_zero),
    plain(KAOS_SYS_IPC_REPLY, KAOS_BAD_HANDLE), // the others have the short frame: ipc.qtest
    plain(KAOS_SYS_SUPPLY, KAOS_UNSUPPORTED),
    plain(KAOS_SYS_SIGNAL_CTL, KAOS_UNSUPPORTED),
    plain(KAOS_SYS_BADGE_REVOKE, KAOS_UNSUPPORTED),
    plain(KAOS_SYS_THREAD_CTL + 1, KAOS_UNSUPPORTED),
    plain(KAOS_CALL_MAX, KAOS_UNSUPPORTED),
    plain(KAOS_CALL_MAX + 1, KAOS_UNSUPPORTED),
    plain(u64(1) << 32 | KAOS_SYS_CAP_CLOSE, KAOS_UNSUPPORTED, ref(Self)),
    plain(~u64(0), KAOS_UNSUPPORTED),
    plain(KAOS_SYS_SCHED, KAOS_UNSUPPORTED, 4),
    plain(KAOS_SYS_SCHED, KAOS_UNSUPPORTED, u64(1) << 32 | KAOS_SCHED_OP_YIELD),
    plain(KAOS_SYS_THREAD_CTL, KAOS_UNSUPPORTED, 2, ref(Me)),

    // cap_info, and every kind of bad out-buffer.
    holds(plain(KAOS_SYS_CAP_INFO, KAOS_BAD_HANDLE), all_zero),
    holds(plain(KAOS_SYS_CAP_INFO, KAOS_OK, ref(Self)),
	      [](const u64* r) {
	          return r[1] == u64(Kind::domain) && r[2] == kSelfRights &&
			         r[3] == g_domain->header.koid && r[4] == 0;
          }),
    holds(plain(KAOS_SYS_CAP_INFO, KAOS_OK, ref(Self), kOut),
	      [](const u64* r) {
	          const auto& i = at<kaos_cap_info>(kOut);
	          return i.koid == r[3] && i.rights == r[2] && i.kind == r[1] &&
			         i.aux0 == KAOS_DOMAIN_LIVE;
          }),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kUnmapped),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kOut + 4),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kReadOnly),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kKernel),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kPageEnd - 8),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), ~u64(7)),

    // Copies only shrink; a stale handle names nothing.
    save(Weak, plain(KAOS_SYS_CAP_COPY, KAOS_OK, ref(Self), KAOS_RIGHT_INSPECT)),
    save(Tmp, plain(KAOS_SYS_CAP_COPY, KAOS_OK, ref(Self), KAOS_RIGHT_INSPECT | KAOS_RIGHT_GRANT,
	                ref(Self))),
    plain(KAOS_SYS_CAP_COPY, KAOS_NO_RIGHTS, ref(Self), KAOS_RIGHT_KILL),
    plain(KAOS_SYS_CAP_COPY, KAOS_NO_RIGHTS, ref(Weak), KAOS_RIGHT_INSPECT),
    plain(KAOS_SYS_CAP_COPY, KAOS_NO_RIGHTS, ref(Self), KAOS_RIGHT_INSPECT, ref(Weak)),
    plain(KAOS_SYS_CAP_COPY, KAOS_INVALID, ref(Self), 1 << 5),
    plain(KAOS_SYS_CAP_COPY, KAOS_INVALID, ref(Self), u64(1) << 32),
    plain(KAOS_SYS_CAP_COPY, KAOS_BAD_HANDLE, 0, 1 << 5),
    plain(KAOS_SYS_CAP_ATTENUATE, KAOS_NO_RIGHTS, ref(Tmp), KAOS_RIGHT_MANAGE),
    plain(KAOS_SYS_CAP_ATTENUATE, KAOS_INVALID, ref(Tmp), 1 << 7),
    plain(KAOS_SYS_CAP_ATTENUATE, KAOS_BAD_HANDLE, 0, KAOS_RIGHT_INSPECT),
    plain(KAOS_SYS_CAP_ATTENUATE, KAOS_OK, ref(Tmp), KAOS_RIGHT_INSPECT),
    plain(KAOS_SYS_CAP_COPY, KAOS_NO_RIGHTS, ref(Tmp), KAOS_RIGHT_INSPECT),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_INVALID, ref(Tmp), 2),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_NO_RIGHTS, ref(Tmp), KAOS_CAP_CLOSE_DESTROY),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Tmp)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_REVOKED, ref(Tmp)),

    // Memory: made, mapped, written by the kernel's copies, weakened, cut and gone.
    plain(KAOS_SYS_MEM_CREATE, KAOS_INVALID, 0),
    plain(KAOS_SYS_MEM_CREATE, KAOS_NO_RIGHTS, 1, KAOS_MEM_EXEC),
    plain(KAOS_SYS_MEM_CREATE, KAOS_UNSUPPORTED, 1, KAOS_MEM_CONTIGUOUS),
    save(Tmp, plain(KAOS_SYS_MEM_CREATE, KAOS_OK, 300, KAOS_MEM_EAGER)),
    holds(plain(KAOS_SYS_CAP_INFO, KAOS_OK, ref(Tmp), kOut),
	      [](const u64* r) {
	          const auto& i = at<kaos_cap_info>(kOut);
	          return i.aux0 == 300 && i.aux1 == KAOS_MEM_EAGER &&
			         r[2] == (kSelfRights | KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE);
          }),
    vm_map(KAOS_BAD_HANDLE, ref(Self), 0, 1, kVm, KAOS_PROT_READ),
    vm_map(KAOS_NO_RIGHTS, ref(Tmp), 0, 1, kVm, KAOS_PROT_EXEC),
    vm_map(KAOS_INVALID, ref(Tmp), 0, 1, kVm + 1, KAOS_PROT_READ),
    vm_map(KAOS_OUT_OF_RANGE, ref(Tmp), 300, 1, kVm, KAOS_PROT_READ),
    vm_map(KAOS_OK, ref(Tmp), 0, 300, kVm, kFixedRw),
    vm_map(KAOS_CONFLICT, ref(Tmp), 0, 1, kVm, u64(KAOS_PROT_READ) | KAOS_MAP_FIXED),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Tmp)), // the mapping keeps it
    plain(KAOS_SYS_CAP_INFO, KAOS_OK, ref(Self), kVm + 4096 - 16),
    plain(KAOS_SYS_VM_PROTECT, KAOS_NO_RIGHTS, ref(Self), kVm, 300, KAOS_PROT_EXEC),
    plain(KAOS_SYS_VM_PROTECT, KAOS_INVALID, ref(Self), kVm, 301, KAOS_PROT_READ),
    plain(KAOS_SYS_VM_PROTECT, KAOS_OK, ref(Self), kVm, 2, KAOS_PROT_READ),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kVm),
    plain(KAOS_SYS_VM_UNMAP, KAOS_OK, ref(Self), kVm + 4096, 1),
    plain(KAOS_SYS_VM_UNMAP, KAOS_INVALID, ref(Self), kVm + 4096, 1),
    plain(KAOS_SYS_VM_UNMAP, KAOS_OK, ref(Self), kVm, 400),
    plain(KAOS_SYS_CAP_INFO, KAOS_BAD_ADDRESS, ref(Self), kVm),

    // Scheduling contexts. The domain has no REALTIME.
    plain(KAOS_SYS_SCHED_CREATE, KAOS_NO_RIGHTS, KAOS_SCHED_FIXED, 200),
    plain(KAOS_SYS_SCHED_CREATE, KAOS_INVALID, KAOS_SCHED_FIXED, 256),
    plain(KAOS_SYS_SCHED_CREATE, KAOS_INVALID, 9, 100),
    save(Ctx, plain(KAOS_SYS_SCHED_CREATE, KAOS_OK, KAOS_SCHED_FIXED, 160)),
    save(Ctx2, plain(KAOS_SYS_CAP_COPY, KAOS_OK, ref(Ctx), KAOS_RIGHT_INSPECT)),
    holds(plain(KAOS_SYS_SCHED, KAOS_OK, KAOS_SCHED_OP_INFO, ref(Ctx2), kOut),
	      [](const u64*) {
	          const auto& c = at<kaos_sched_config>(kOut);
	          return c.kind == KAOS_SCHED_FIXED && c.priority == 160;
          }),
    plain(KAOS_SYS_SCHED, KAOS_BAD_ADDRESS, KAOS_SCHED_OP_INFO, ref(Ctx), kReadOnly),
    plain(KAOS_SYS_SCHED, KAOS_BAD_HANDLE, KAOS_SCHED_OP_INFO, ref(Self), kOut),
    before(good_config,
	       plain(KAOS_SYS_SCHED, KAOS_NO_RIGHTS, KAOS_SCHED_OP_CONFIGURE, ref(Ctx2), kConfig)),
    plain(KAOS_SYS_SCHED, KAOS_BAD_ADDRESS, KAOS_SCHED_OP_CONFIGURE, ref(Ctx), kUnmapped),
    before([] { at<kaos_sched_config>(kConfig).reserved0 = 1; },
	       plain(KAOS_SYS_SCHED, KAOS_INVALID, KAOS_SCHED_OP_CONFIGURE, ref(Ctx), kConfig)),
    before(good_config, plain(KAOS_SYS_SCHED, KAOS_OK, KAOS_SCHED_OP_CONFIGURE, ref(Ctx), kConfig)),
    plain(KAOS_SYS_SCHED, KAOS_NO_RIGHTS, KAOS_SCHED_OP_BIND, ref(Me), ref(Ctx2)),
    plain(KAOS_SYS_SCHED, KAOS_BAD_HANDLE, KAOS_SCHED_OP_BIND, ref(Me), 0),
    plain(KAOS_SYS_SCHED, KAOS_OK, KAOS_SCHED_OP_BIND, ref(Me), ref(Ctx)),
    holds(plain(KAOS_SYS_SCHED, KAOS_OK, KAOS_SCHED_OP_YIELD), all_zero),

    // A thread from its creation to its exit code.
    before(good_args, plain(KAOS_SYS_THREAD_CREATE, KAOS_NO_RIGHTS, ref(Weak), kArgs)),
    plain(KAOS_SYS_THREAD_CREATE, KAOS_BAD_HANDLE, ref(Ctx), kArgs),
    plain(KAOS_SYS_THREAD_CREATE, KAOS_BAD_ADDRESS, ref(Self), kPageEnd - 16),
    plain(KAOS_SYS_THREAD_CREATE, KAOS_BAD_ADDRESS, ref(Self), kArgs + 1),
    before([] { at<kaos_thread_args>(kArgs).flags = 1; },
	       plain(KAOS_SYS_THREAD_CREATE, KAOS_INVALID, ref(Self), kArgs)),
    before([] { good_args(), at<kaos_thread_args>(kArgs).sched = 0; },
	       plain(KAOS_SYS_THREAD_CREATE, KAOS_BAD_HANDLE, ref(Self), kArgs)),
    before([] { good_args(), at<kaos_thread_args>(kArgs).msg_memory = g_handles[Self]; },
	       plain(KAOS_SYS_THREAD_CREATE, KAOS_BAD_HANDLE, ref(Self), kArgs)),
    before(good_args,
	       save(Exiter, holds(plain(KAOS_SYS_THREAD_CREATE, KAOS_OK, ref(Self), kArgs),
	                          [](const u64* r) { return g_thread_koid = r[2], r[2] != 0; }))),
    holds(plain(KAOS_SYS_THREAD_INFO, KAOS_OK, ref(Exiter), kOut),
	      [](const u64*) {
	          const auto& i = at<kaos_thread_info>(kOut);
	          return i.state == KAOS_THREAD_CREATED && i.koid == g_thread_koid &&
			         i.domain_koid == g_domain->header.koid && i.priority == 120 &&
			         memcmp(i.name, "exiter\0", 7) == 0;
          }),
    plain(KAOS_SYS_THREAD_INFO, KAOS_BAD_ADDRESS, ref(Exiter), kReadOnly),
    plain(KAOS_SYS_THREAD_INFO, KAOS_BAD_HANDLE, ref(Self), kOut),
    before([] { memcpy(&at<char>(kText), "renamed", 7); },
	       plain(KAOS_SYS_THREAD_CTL, KAOS_OK, KAOS_THREAD_OP_SET_NAME, ref(Exiter), kText, 7)),
    plain(KAOS_SYS_THREAD_CTL, KAOS_INVALID, KAOS_THREAD_OP_SET_NAME, ref(Exiter), kText, 33),
    plain(KAOS_SYS_THREAD_CTL, KAOS_BAD_ADDRESS, KAOS_THREAD_OP_SET_NAME, ref(Exiter), kPageEnd - 3,
	      7),
    plain(KAOS_SYS_THREAD_START, KAOS_BAD_HANDLE),
    plain(KAOS_SYS_THREAD_START, KAOS_OK, ref(Exiter)),
    plain(KAOS_SYS_THREAD_START, KAOS_INVALID, ref(Exiter)),
    holds(plain(KAOS_SYS_THREAD_INFO, KAOS_OK, ref(Exiter), kOut),
	      [](const u64* r) {
	          return exited(r, 42) && memcmp(at<kaos_thread_info>(kOut).name, "renamed\0", 8) == 0;
          }),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Exiter)),

    // One that is killed.
    before([] { good_args(), at<kaos_thread_args>(kArgs).pc = uva(uc_spin); },
	       save(Spinner, plain(KAOS_SYS_THREAD_CREATE, KAOS_OK, ref(Self), kArgs))),
    save(Tmp, plain(KAOS_SYS_CAP_COPY, KAOS_OK, ref(Spinner), KAOS_RIGHT_INSPECT)),
    plain(KAOS_SYS_THREAD_START, KAOS_NO_RIGHTS, ref(Tmp)),
    plain(KAOS_SYS_THREAD_CTL, KAOS_NO_RIGHTS, KAOS_THREAD_OP_KILL, ref(Tmp), 9),
    plain(KAOS_SYS_THREAD_CTL, KAOS_NO_RIGHTS, KAOS_THREAD_OP_SET_NAME, ref(Tmp), kText, 1),
    plain(KAOS_SYS_THREAD_START, KAOS_OK, ref(Spinner)),
    plain(KAOS_SYS_THREAD_CTL, KAOS_INVALID, KAOS_THREAD_OP_KILL, ref(Me), 9),
    plain(KAOS_SYS_THREAD_CTL, KAOS_OK, KAOS_THREAD_OP_KILL, ref(Spinner), 9),
    holds(plain(KAOS_SYS_THREAD_INFO, KAOS_OK, ref(Tmp), kOut),
	      [](const u64* r) { return exited(r, 9); }),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Spinner), KAOS_CAP_CLOSE_DESTROY),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Tmp)),

    // A destroyed object: its other handles are REVOKED, and can still be closed.
    save(Spinner, plain(KAOS_SYS_SCHED_CREATE, KAOS_OK, KAOS_SCHED_TIMESHARE, 37)),
    save(Tmp, plain(KAOS_SYS_CAP_COPY, KAOS_OK, ref(Spinner), KAOS_RIGHTS_COMMON)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Spinner), KAOS_CAP_CLOSE_DESTROY),
    plain(KAOS_SYS_SCHED, KAOS_REVOKED, KAOS_SCHED_OP_INFO, ref(Tmp), kOut),
    plain(KAOS_SYS_CAP_COPY, KAOS_REVOKED, ref(Tmp), KAOS_RIGHT_INSPECT),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Tmp)),

    // The domain and its log.
    holds(plain(KAOS_SYS_DOMAIN_INFO, KAOS_OK, ref(Weak), kOut),
	      [](const u64*) {
	          const auto& i = at<kaos_domain_info>(kOut);
	          return i.koid == g_domain->header.koid && i.state == KAOS_DOMAIN_LIVE &&
			         i.live_threads == 1 && i.authorities == KAOS_AUTH_LOG;
          }),
    plain(KAOS_SYS_DOMAIN_INFO, KAOS_BAD_ADDRESS, ref(Weak), kUnmapped),
    plain(KAOS_SYS_DOMAIN_INFO, KAOS_BAD_HANDLE, ref(Me), kOut),
    plain(KAOS_SYS_DOMAIN_KILL, KAOS_BAD_HANDLE),
    plain(KAOS_SYS_DOMAIN_KILL, KAOS_BAD_HANDLE, ref(Me), 1),
    plain(KAOS_SYS_DOMAIN_KILL, KAOS_NO_RIGHTS, ref(Weak), 1),
    before([] { memcpy(&at<char>(kText), "KaOS calls: a line from U-mode\n", 31); },
	       plain(KAOS_SYS_LOG_WRITE, KAOS_OK, kText, 31)),
    plain(KAOS_SYS_LOG_WRITE, KAOS_OK, 0, 0),
    plain(KAOS_SYS_LOG_WRITE, KAOS_INVALID, kText, KAOS_LOG_WRITE_MAX + 1),
    plain(KAOS_SYS_LOG_WRITE, KAOS_BAD_ADDRESS, kPageEnd - 3, 7),
    before([] { g_domain->authorities = 0; }, plain(KAOS_SYS_LOG_WRITE, KAOS_NO_RIGHTS, kText, 31)),

    // Its handle to itself would keep the domain.
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Ctx)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Ctx2)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Weak)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Me)),
    plain(KAOS_SYS_CAP_CLOSE, KAOS_OK, ref(Self)),
};
constexpr u32 kCaseCount = sizeof(kCases) / sizeof(kCases[0]);

// ---- Judging ------------------------------------------------------------------------------------

void fail(const char* what, u64 a, u64 b)
{
	g_failed++;
	console::printf("KaOS calls: case %u call=0x%llx %s %llu, %llu selftest=FAIL\n", g_case,
	                g_case < kCaseCount ? ull(kCases[g_case].number) : 0, what, ull(a), ull(b));
}

// The pattern of register `i` (32 on: the FP ones) before case `c`.
constexpr u64 pattern(u32 c, u32 i)
{
	return (u64(c) + 1) * 0x9E37'79B9'7F4A'7C15 ^ (u64(i) + 1) * 0xC2B2'AE3D'27D4'EB4F;
}

// False: it does not hold yet; the same case again.
bool judge()
{
	const Case& c = kCases[g_case];
	const u64* in = &at<u64>(UCALLS_DATA + UCALLS_IN);
	const u64* out = &at<u64>(UCALLS_DATA + UCALLS_OUT);
	for (u32 i = 1; i < 64; i++) {
		if ((i < 10 || i > 14) && out[i] != in[i]) {
			fail("changed a register:", i, out[i]);
			return true;
		}
	}
	if (out[10] != c.want) {
		fail("status, want", out[10], c.want);
		return true;
	}
	if (c.save != kSlots) {
		g_handles[c.save] = out[11];
	}
	if (c.check != nullptr && !c.check(out + 10)) {
		const u64 now = core_clock().now();
		g_since = g_since == 0 ? now : g_since;
		if (now - g_since < kSecond) {
			return false;
		}
		fail("results, a1 and a2:", out[11], out[12]);
	}
	return true;
}
// False: there are no more.
bool next()
{
	if (g_asked && judge()) {
		g_case++;
		g_since = 0;
	}
	g_asked = true;
	if (g_case == kCaseCount) {
		return false;
	}
	const Case& c = kCases[g_case];
	if (c.prepare != nullptr) {
		c.prepare();
	}
	u64* in = &at<u64>(UCALLS_DATA + UCALLS_IN);
	for (u32 i = 0; i < 64; i++) {
		in[i] = pattern(g_case, i);
	}
	in[2] = UCALLS_DATA; // sp: where it stores the rest
	for (u32 i = 0; i < 6; i++) {
		in[10 + i] = argument(c.a[i]);
	}
	in[17] = c.number;
	return true;
}

// ---- Threads ------------------------------------------------------------------------------------

object::ObjectHeader& named(u64 h)
{
	ObjectKernel::Pinned p;
	if (g_objects.lookup(g_table, h, 0, 0, p) != Status::ok) {
		kpanic("call self-test: a handle", h);
	}
	return *p.obj; // the handle keeps it
}
ThreadSlot& make(const core::sched::ThreadEntry& e, u32 core, u64& h)
{
	if (KernelThreads::thread_create(*g_domain, core::sched::context_of(named(g_context_handle)), e,
	                                 KAOS_RIGHTS_COMMON, g_table, core_koids(), h) != Status::ok) {
		kpanic("call self-test: no thread", core);
	}
	ThreadSlot& t = core::sched::thread_of(named(h));
	t.tflags |= core::sched::kPinned;
	t.core = u16(core);
	return t;
}
void map_page(u64 va, u8 prot, const void* from, u64 n)
{
	const u32 p = frame_alloc(true);
	void* page = phys_to_virt(mem::pa_of(p));
	memcpy(page, from, n);
	if (va == UCALLS_DATA) {
		g_data = static_cast<u8*>(page);
	}
	KernelPhys ph;
	FrameTables al;
	if (sv::map(g_domain->space, ph, al, va, mem::pa_of(p), 4096, prot, sv::Attr::Cached, 0,
	            false) != sv::Status::ok) {
		kpanic("call self-test: no mapping", va);
	}
}

u32 load_core() // whose words are read
{
	return (started_cores() & 2) != 0 ? 1 : 0;
}
void start_readers()
{
	u64 h = 0;
	for (ThreadSlot*& y : g_yielders) { // their handles go with g_table
		y = &make({.pc = uva(uc_yield)}, load_core(), h);
		(void)KernelSched::start(*y);
	}
	g_memory_seq = __atomic_load_n(&support().mem_seq, __ATOMIC_RELAXED);
	const u64 words = layout::support_page(g_vm_mode) +
	                  __builtin_offsetof(kaos_support_page, core_load) +
	                  load_core() * sizeof(kaos_core_load);
	core::sched::ThreadEntry e{.pc = uva(uc_read), .arg0 = words, .arg1 = kReads};
	ThreadSlot& r = make(e, 0, h);
	frame_arg(KernelThreads::saved(r).frame, 2) = g_torn ? 1 : 0;
	(void)KernelSched::start(r);
}

// The reader's report. False: read on, core 0 has not counted the memory again yet.
bool read_done(Frame& f)
{
	const kaos_support_page& p = support();
	const u64 now = core_clock().now();
	const u64 seq = __atomic_load_n(&p.mem_seq, __ATOMIC_ACQUIRE);
	g_since = g_since == 0 ? now : g_since;
	const u64 bad = frame_arg(f, 0);
	if ((seq == g_memory_seq && now - g_since < 2 * kSecond) ||
	    (g_torn && bad == 0 && now - g_since < 20 * kSecond)) { // the control: until one is torn
		return false;
	}
	const u64 different = frame_arg(f, 1), ticks = frame_arg(f, 2);
	const u64 user =
	    u64((static_cast<unsigned __int128>(ticks) * p.ticks_to_ns_mult) >> p.ticks_to_ns_shift);
	const char* why = nullptr;
	if (g_failed != 0) {
		why = "a case";
	} else if (bad != 0) {
		why = "torn load words";
	} else if (different < 2) {
		why = "the load words stand still";
	} else if (user > now || now - user > kSecond) {
		why = "rdtime is not the clock";
	} else if (seq == g_memory_seq) {
		why = "the memory words stand still";
	} else if (p.frames_total != frames_total() || p.frames_free == 0 ||
	           p.frames_free > p.frames_total) {
		why = "the memory words";
	}
	console::printf("KaOS calls: cases=%u reads=%llu different=%llu torn=%llu frames=%llu/%llu%s%s "
	                "selftest=%s\n",
	                kCaseCount, ull(kReads), ull(different), ull(bad), ull(p.frames_free),
	                ull(p.frames_total), why ? " bad=" : "", why ? why : "", why ? "FAIL" : "ok");
	return true;
}

bool test_call(u32, ThreadSlot& t, Frame& f)
{
	switch (frame_call_number(f)) {
	case UCALLS_NEXT:
		if (!next()) {
			start_readers();
			KernelSched::exit_self(t, 0);
		}
		return true;
	case UCALLS_READ:
		if (read_done(f)) {
			for (ThreadSlot* y : g_yielders) {
				KernelSched::kill(*y, 0);
			}
			set_test_call(nullptr);
			object::table_release<KernelObjectWorld>(g_table);
			vm_selftest_start();
			KernelSched::exit_self(t, 0);
		}
		return true;
	default:
		return false;
	}
}

} // namespace

void calls_selftest(const boot::BootFacts& f)
{
	char v[8] = "";
	g_torn = test_option(f, "kaos.test.calls=", v, sizeof(v)) && v[0] == 't';
#if KAOS_TRAP_FLAWS
	if (test_option(f, "kaos.test.stray=", v, sizeof(v))) {
		g_trap_flaw = 11; // the control: cap_info of a good handle says BUSY
	}
#endif
	if (object::table_init<KernelObjectWorld>(g_table) != Status::ok ||
	    KernelThreads::domain_create(0, KAOS_AUTH_LOG, KAOS_RIGHTS_COMMON, g_table, core_koids(),
	                                 g_domain_handle) != Status::ok) {
		kpanic("call self-test: no domain", 0);
	}
	g_domain = &core::object::domain_of(named(g_domain_handle));
	map_page(UCALLS_CODE, sv::ProtR | sv::ProtX, ucalls_image, uva(ucalls_end) - UCALLS_CODE);
	map_page(UCALLS_DATA, sv::ProtR | sv::ProtW, nullptr, 0);
	kaos_sched_config cfg{};
	cfg.kind = KAOS_SCHED_FIXED;
	cfg.priority = 150;
	if (KernelSched::context_create(cfg, false, 0, KAOS_RIGHTS_COMMON, g_table, core_koids(),
	                                g_context_handle) != KAOS_OK) {
		kpanic("call self-test: no context", 0);
	}
	g_main = &make({.pc = uva(uc_cases)}, 0, g_thread_handle);
	const auto give = [](object::ObjectHeader& o, Slot s) {
		if (g_objects.install(g_domain->table, o, object::generation(o.state), kSelfRights, true,
		                      g_handles[s]) != Status::ok) {
			kpanic("call self-test: no handle", s);
		}
	};
	give(g_domain->header, Self);
	give(g_main->header, Me);
}

void calls_selftest_start()
{
	set_test_call(test_call);
	(void)KernelSched::start(*g_main);
}

} // namespace kaos::crucible

#endif
