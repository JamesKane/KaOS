// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "fiber.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define KAOS_FIBER_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define KAOS_FIBER_ASAN 1
#endif

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define KAOS_FIBER_TSAN 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define KAOS_FIBER_TSAN 1
#endif

#ifdef KAOS_FIBER_ASAN
#include <sanitizer/asan_interface.h>
#include <sanitizer/common_interface_defs.h>
#endif
#ifdef KAOS_FIBER_TSAN
// ThreadSanitizer keeps a shadow stack and clocks per thread; a stack switch it does not know
// of corrupts them (the crashes of D-58). Each fiber is a TSan fiber, entered and left with
// __tsan_switch_to_fiber, which also orders the two sides as the cooperative switch does.
#include <sanitizer/tsan_interface.h>
#endif

extern "C" void kaos_fiber_switch(void** save_sp, void* load_sp);
extern "C" void kaos_fiber_trampoline();
extern "C" [[noreturn]] void kaos_fiber_main(kaos::check::Fiber* fiber);

namespace kaos::check {

namespace {
thread_local Fiber* current = nullptr;

std::size_t page_size()
{
	return static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
}
} // namespace

Fiber::~Fiber()
{
	abandon();
#ifdef KAOS_FIBER_TSAN
	if (tsan_fiber_ != nullptr) {
		__tsan_destroy_fiber(tsan_fiber_);
	}
#endif
	if (stack_ != nullptr) {
		munmap(stack_, mapped_);
	}
}

// ASan gives a fiber a fake stack (for detect_stack_use_after_return) and frees it only when
// the fiber itself switches away saying it is done: __sanitizer_start_switch_fiber with a null
// save slot. A run dropped mid-way never says so, and every such run leaked its fake stack:
// with thousands per check, one model case went from 53 MB to 10 GB. So a live fiber is
// resumed one last time, and its yield() leaves through leave() instead of returning.
void Fiber::abandon()
{
#ifdef KAOS_FIBER_ASAN
	if (!live_) {
		return;
	}
	abandon_ = true;
	resume();
	abandon_ = false;
#endif
}

void Fiber::leave()
{
#ifdef KAOS_FIBER_ASAN
	live_ = false;
	__sanitizer_start_switch_fiber(nullptr, caller_bottom_, caller_size_); // this stack is done
#endif
#ifdef KAOS_FIBER_TSAN
	__tsan_switch_to_fiber(tsan_caller_, 0);
#endif
	// Save into sp_, never a local: this frame may sit on the fake stack just released. A left
	// fiber is never resumed, and start() rewrites sp_.
	kaos_fiber_switch(&sp_, caller_sp_);
	__builtin_trap();
}

void Fiber::start(void (*entry)(void*), void* arg)
{
	abandon();
	if (stack_ == nullptr) {
		mapped_ = kStackSize + page_size();
		stack_ = mmap(nullptr, mapped_, PROT_READ | PROT_WRITE,
		              MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
		if (stack_ == MAP_FAILED) {
			std::perror("lib/check: fiber stack");
			std::abort();
		}
		mprotect(stack_, page_size(), PROT_NONE); // guard page: an overflow faults
	}
#ifdef KAOS_FIBER_ASAN
	// A dropped run leaves its frames' redzones poisoned on this stack.
	__asan_unpoison_memory_region(static_cast<char*>(stack_) + page_size(), kStackSize);
#endif
#ifdef KAOS_FIBER_TSAN
	// A fresh TSan fiber per run: a dropped run's shadow stack goes with the old one.
	if (tsan_fiber_ != nullptr) {
		__tsan_destroy_fiber(tsan_fiber_);
	}
	tsan_fiber_ = __tsan_create_fiber(0);
#endif
	entry_ = entry;
	arg_ = arg;
	finished_ = false;
	fake_stack_ = nullptr;

	auto top = reinterpret_cast<std::uintptr_t>(stack_) + mapped_;
	top &= ~std::uintptr_t{15};
	// The frame kaos_fiber_switch pops (fiber_<arch>.S).
#if defined(__x86_64__)
	// [sp+0] mxcsr, x87 control word; r15 r14 r13 r12 rbx rbp; return address. After the `ret`,
	// sp = top - 16: 16-aligned, so the trampoline's `call` gives the callee the ABI alignment.
	auto* frame = reinterpret_cast<std::uint64_t*>(top - 80);
	frame[0] = 0x1F80 | (std::uint64_t{0x037F} << 32);
	frame[1] = 0;                                     // r15
	frame[2] = 0;                                     // r14
	frame[3] = 0;                                     // r13
	frame[4] = reinterpret_cast<std::uint64_t>(this); // r12: the trampoline's argument
	frame[5] = 0;                                     // rbx
	frame[6] = 0;                                     // rbp
	frame[7] = reinterpret_cast<std::uint64_t>(&kaos_fiber_trampoline);
	sp_ = frame;
#else
#error "lib/check: no fiber switch for this host architecture (LLD-02.8 §4.1)"
#endif
}

bool Fiber::resume()
{
	if (finished_) {
		return true;
	}
	Fiber* outer = current;
	current = this;
#ifdef KAOS_FIBER_ASAN
	void* fake = nullptr;
	__sanitizer_start_switch_fiber(&fake, static_cast<char*>(stack_) + page_size(), kStackSize);
#endif
#ifdef KAOS_FIBER_TSAN
	tsan_caller_ = __tsan_get_current_fiber();
	__tsan_switch_to_fiber(tsan_fiber_, 0);
#endif
	kaos_fiber_switch(&caller_sp_, sp_);
#ifdef KAOS_FIBER_ASAN
	__sanitizer_finish_switch_fiber(fake, nullptr, nullptr);
#endif
	current = outer;
	return finished_;
}

void Fiber::yield()
{
	Fiber* self = current;
#ifdef KAOS_FIBER_ASAN
	__sanitizer_start_switch_fiber(&self->fake_stack_, self->caller_bottom_, self->caller_size_);
#endif
#ifdef KAOS_FIBER_TSAN
	__tsan_switch_to_fiber(self->tsan_caller_, 0);
#endif
	kaos_fiber_switch(&self->sp_, self->caller_sp_);
#ifdef KAOS_FIBER_ASAN
	__sanitizer_finish_switch_fiber(self->fake_stack_, &self->caller_bottom_, &self->caller_size_);
	if (self->abandon_) {
		self->leave();
	}
#endif
}

void Fiber::run_entry()
{
#ifdef KAOS_FIBER_ASAN
	__sanitizer_finish_switch_fiber(nullptr, &caller_bottom_, &caller_size_);
	live_ = true;
#endif
	entry_(arg_);
	finished_ = true;
	leave();
}

} // namespace kaos::check

extern "C" void kaos_fiber_main(kaos::check::Fiber* fiber)
{
	fiber->run_entry();
	__builtin_trap();
}
