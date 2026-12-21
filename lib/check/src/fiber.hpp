// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Stackful fibers for the checker (LLD-02.8 §4.1): one OS thread runs the checker and every
// fiber. The code under test sees an ordinary call stack, so a scheduling point can sit deep
// inside library code (a world call), which stackless C++20 coroutines cannot do.
#pragma once

#include <cstddef>

namespace kaos::check {

class Fiber
{
  public:
	static constexpr std::size_t kStackSize = std::size_t{256} * 1024;

	Fiber() = default;
	~Fiber();
	Fiber(const Fiber&) = delete;
	Fiber& operator=(const Fiber&) = delete;

	// Prepares a fresh context that will run entry(arg) on the first resume. An unfinished
	// previous run is dropped as it stands (no unwinding: model code holds no resources);
	// under ASan it is first resumed once more, to leave and free its fake stack.
	void start(void (*entry)(void*), void* arg);
	// Runs the fiber until it yields or finishes. True once it has finished.
	bool resume();
	// From inside a fiber: back to whoever resumed it.
	static void yield();

	void run_entry(); // the trampoline's target; not for callers

  private:
	void abandon();
	[[noreturn]] void leave();

	void* stack_ = nullptr; // the mapping, guard page first
	std::size_t mapped_ = 0;
	void* sp_ = nullptr;        // the fiber's saved stack pointer
	void* caller_sp_ = nullptr; // the resumer's
	void (*entry_)(void*) = nullptr;
	void* arg_ = nullptr;
	bool finished_ = false;
	// AddressSanitizer's fiber bookkeeping (unused otherwise). live_: entered and not yet
	// finished, so ASan may hold a fake stack for it; abandon_: its next return from yield()
	// leaves the fiber for good instead (see abandon()).
	[[maybe_unused]] bool live_ = false;
	[[maybe_unused]] bool abandon_ = false;
	[[maybe_unused]] void* fake_stack_ = nullptr;
	[[maybe_unused]] const void* caller_bottom_ = nullptr;
	[[maybe_unused]] std::size_t caller_size_ = 0;
	// ThreadSanitizer's: this fiber's, and the resumer's to switch back to.
	[[maybe_unused]] void* tsan_fiber_ = nullptr;
	[[maybe_unused]] void* tsan_caller_ = nullptr;
};

} // namespace kaos::check
