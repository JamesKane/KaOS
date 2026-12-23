// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A program that ends badly (LLD-03.7 §8, `crash.report`, `crash.threads`): how, its argument says.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <kaos/abi/calls.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/crash.h>
#include <kaos/startup.h>
#include <unistd.h>

namespace {

struct Record {
	std::uint64_t before[3], field;
};

[[gnu::noinline]] void set(Record* r)
{
	// NOLINTNEXTLINE(clang-analyzer-core.NullDereference): the test
	*const_cast<volatile std::uint64_t*>(&r->field) = 1; // null: address 0x18
}
[[gnu::noinline]] void jump()
{
	static std::uint64_t data[2] = {0x0000'8082'0000'8082, 0};
	void (*volatile to)() = reinterpret_cast<void (*)()>(reinterpret_cast<std::uintptr_t>(data));
	to();
}
[[gnu::noinline]] void debugger(const char* text)
{
	register const char* a0 __asm__("a0") = text;
	register std::size_t a1 __asm__("a1") = std::strlen(text);
	register std::uint64_t a7 __asm__("a7") = KAOS_DEBUGGER_MAGIC;
	__asm__ volatile("ebreak" : : "r"(a0), "r"(a1), "r"(a7) : "memory");
}

// Threads that each make the next one and end. By system calls: libroot's locks would let all of
// them stop with the first.
constexpr unsigned kChains = 64, kStacks = 1024, kStackSize = 4096;
alignas(16) char g_stacks[kStacks][kStackSize];
unsigned g_next = 0;
kaos_handle_t g_domain, g_sched;

void chain(uint64_t);
[[gnu::no_stack_protector]] void make()
{
	const unsigned i = __atomic_fetch_add(&g_next, 1, __ATOMIC_RELAXED) % kStacks;
	kaos_thread_args a{};
	a.sched = g_sched;
	a.pc = reinterpret_cast<uint64_t>(chain);
	a.sp = reinterpret_cast<uint64_t>(g_stacks[i]) + kStackSize;
	const kaos_sysret r =
	    kaos_syscall(KAOS_SYS_THREAD_CREATE, g_domain, reinterpret_cast<uint64_t>(&a), 0, 0, 0, 0);
	(void)kaos_syscall(KAOS_SYS_THREAD_START, r.r1, 0, 0, 0, 0, 0);
	(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, r.r1, 0, 0, 0, 0, 0);
}
[[gnu::no_stack_protector]] void chain(uint64_t /*argument*/)
{
	for (const uint64_t from = kaos_rdtime(); kaos_rdtime() - from < 3000;) { // 0.3 ms
	}
	make();
	(void)kaos_syscall(KAOS_SYS_THREAD_EXIT, 0, 0, 0, 0, 0, 0);
}
[[gnu::noinline]] void threads()
{
	const auto* const h = static_cast<const kaos_startup_header*>(__kaos_startup());
	const auto* const slots =
	    reinterpret_cast<const kaos_startup_slot*>(reinterpret_cast<const char*>(h) + h->slots_off);
	g_domain = slots[KAOS_SLOT_DOMAIN].handle;
	// The idle band: chains at this thread's level would keep it from running (D-125).
	g_sched = kaos_syscall(KAOS_SYS_SCHED_CREATE, KAOS_SCHED_TIMESHARE, 0, 0, 0, 0, 0).r1;
	for (unsigned i = 0; i < kChains; i++) {
		make();
	}
	while (__atomic_load_n(&g_next, __ATOMIC_RELAXED) < 2 * kChains) {
		(void)usleep(100);
	}
	set(nullptr); // while more are made
}

[[gnu::noinline]] int end(const char* how)
{
	const auto is = [&](const char* s) { return std::strcmp(how, s) == 0; };
	if (is("null")) {
		set(nullptr);
	} else if (is("jump")) {
		jump();
	} else if (is("abort")) {
		std::abort();
	} else if (is("debugger")) {
		debugger("a \"quoted\" line\nand another");
	} else if (is("trap")) {
		__asm__ volatile("li a7, 0\n\tebreak" : : : "a7");
	} else if (is("illegal")) {
		__asm__ volatile("unimp");
	} else if (is("threads")) {
		threads();
	} else if (is("wait")) {
		(void)sleep(3); // for the others
		std::puts("crash: selftest=ok");
	}
	return 0;
}

} // namespace

int main(int argc, char** argv)
{
	return argc < 2 ? 2 : end(argv[1]);
}
