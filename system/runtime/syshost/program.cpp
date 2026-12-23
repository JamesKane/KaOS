// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A host program's start (LLD-12.2 §4.2): before its own constructors its process joins the test's
// kernel, and its first host thread becomes the domain's first thread. From there on, constructors
// included, it is KaOS code.
#include "rt.hpp"

#include <csignal>
#include <cstdlib>
#include <kaos/abi/calls.h>
#include <kaos/abi/syscall.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>

// The program's KaOS entry, with a0 and a1.
extern "C" void kaos_host_main(std::uint64_t a0, std::uint64_t a1);
// NOLINTBEGIN(bugprone-reserved-identifier): the sanitizers' names, and the C++ ABI's
extern "C" void __tsan_acquire(void*) __attribute__((weak));
extern "C" void __tsan_release(void*) __attribute__((weak));

using namespace kaos::syshost;

namespace {

constinit Area* g_area = nullptr;

__attribute__((constructor(101))) void join_the_kernel()
{
	if (sysconf(_SC_PAGESIZE) != long(kPageBytes)) {
		rt::die("the host's pages are not of 4 KiB");
	}
	void* p = mmap(nullptr, sizeof(Area), PROT_READ | PROT_WRITE, MAP_SHARED, kAreaFd, 0);
	if (p == MAP_FAILED) {
		rt::die("this is a KaOS program: a test, or tools/host-run, starts it");
	}
	g_area = static_cast<Area*>(p);
	(void)prctl(PR_SET_PDEATHSIG, SIGKILL);
	if (u32(getppid()) != g_area->header.parent) {
		rt::die("the test has gone");
	}
	if (const char* why = rt::attach(g_area, kRamFd); why != nullptr) {
		rt::die(why);
	}
	// Its end is reported with its last words. 1, not 0: the kernel then does not start the host's
	// collector of core dumps, which 0 does (core(5)).
	const rlimit none{1, 1};
	(void)setrlimit(RLIMIT_CORE, &none);
	if (g_area->header.stop_first != 0) {
		(void)raise(SIGSTOP);
	}
	rt::take(&g_area->slots[0]);
}

void entry(u64 a0, u64 a1)
{
	kaos_host_main(a0, a1);
	(void)kaos_syscall(KAOS_SYS_THREAD_EXIT, 0, 0, 0, 0, 0, 0);
}

// ---- Function-local statics (§4.6): their constructors may be preempted or make calls ----------
// The host's shared libraries have these too, and libc++ calls them before a sanitizer has begun:
// so they are not instrumented, and tell TSan nothing before the process has joined.
#define KAOS_GUARD __attribute__((disable_sanitizer_instrumentation))

enum Guard : u32 { kFree = 0, kDone = 1, kBusy = 2, kWaited = 3 };
KAOS_GUARD u32* word_of(u64* guard) // the ABI's byte 0 says it is done; ours is the upper half
{
	return reinterpret_cast<u32*>(guard) + 1;
}
KAOS_GUARD void guard_over(u64* guard, u32 to)
{
	u32* w = word_of(guard);
	if (__atomic_exchange_n(w, to, __ATOMIC_RELEASE) == kWaited) {
		(void)kaos_syscall(KAOS_SYS_ADDR_WAKE, reinterpret_cast<u64>(w), 0, 0, 0, 0, 0);
	}
}

} // namespace

int main()
{
	const Slot& s = g_area->slots[0];
	rt::run(entry, s.start_a0, s.start_a1);
	rt::park_forever(); // the process ends with its domain
}

extern "C" KAOS_GUARD int __cxa_guard_acquire(u64* guard)
{
	u32* w = word_of(guard);
	for (;;) {
		u32 seen = kFree;
		if (__atomic_compare_exchange_n(w, &seen, kBusy, false, __ATOMIC_ACQUIRE,
		                                __ATOMIC_ACQUIRE)) {
			return 1;
		}
		if (seen == kDone) {
			if (g_area != nullptr && __tsan_acquire != nullptr) {
				__tsan_acquire(guard);
			}
			return 0;
		}
		if (seen == kBusy && !__atomic_compare_exchange_n(w, &seen, kWaited, false,
		                                                  __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
			continue;
		}
		(void)kaos_syscall(KAOS_SYS_ADDR_WAIT, reinterpret_cast<u64>(w), kWaited, 0, 0, 0, 0);
	}
}
extern "C" KAOS_GUARD void __cxa_guard_release(u64* guard)
{
	if (g_area != nullptr && __tsan_release != nullptr) {
		__tsan_release(guard);
	}
	__atomic_store_n(reinterpret_cast<unsigned char*>(guard), 1, __ATOMIC_RELEASE);
	guard_over(guard, kDone);
}
extern "C" KAOS_GUARD void __cxa_guard_abort(u64* guard)
{
	guard_over(guard, kFree);
}
// NOLINTEND(bugprone-reserved-identifier)
