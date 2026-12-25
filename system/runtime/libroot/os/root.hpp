// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the parts of libroot's own layer share (LLD-10.1 §5.2). None of it is exported: the names
// are not in symbols.txt.
#pragma once

#include "errors.h"

#include "llvm/kaos_layer/system.h"

#include <errno.h>
#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/support.h>
#include <kaos/abi/syscall.h>
#include <kaos/startup.hpp>
#include <kaos/tcb.h>
#include <stddef.h>
#include <stdint.h>

struct __kaos_thread;

namespace kaos::root {
// thread/thread.cpp: no kill between them (LLD-04.4 §6).
void enter_critical();
void leave_critical();
} // namespace kaos::root

namespace kaos::root {

inline constexpr uint64_t kPage = 4096;
inline constexpr uint64_t kForever = 0; // a deadline of the kernel's

// Written once, before the first initialiser of any image runs.
struct Team {
	Startup startup;
	const kaos_support_page* support = nullptr;
	kaos_handle_t domain = 0;
	kaos_koid_t koid = 0;
};
extern Team g_team;

inline kaos_sysret call(uint64_t number, uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                        uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}

inline uint64_t to_word(const volatile void* p)
{
	return reinterpret_cast<uint64_t>(p);
}

// Sets errno and answers -1.
inline int fail(int error)
{
	errno = error;
	return -1;
}

inline uint64_t round_pages(uint64_t bytes)
{
	return (bytes + kPage - 1) / kPage;
}

// A lock of the layer's own: no owner, not recursive, no destructor.
class Lock
{
  public:
	constexpr Lock() = default;
	Lock(const Lock&) = delete;
	Lock& operator=(const Lock&) = delete;

	void lock()
	{
		uint32_t was = 0;
		if (__atomic_compare_exchange_n(&word_, &was, 1, false, __ATOMIC_ACQUIRE,
		                                __ATOMIC_RELAXED)) {
			return;
		}
		while (__atomic_exchange_n(&word_, 2, __ATOMIC_ACQUIRE) != 0) {
			(void)call(KAOS_SYS_ADDR_WAIT, to_word(&word_), 2, kForever);
		}
	}
	void unlock()
	{
		if (__atomic_exchange_n(&word_, 0, __ATOMIC_RELEASE) == 2) {
			(void)call(KAOS_SYS_ADDR_WAKE, to_word(&word_), 1);
		}
	}

  private:
	uint32_t word_ = 0; // 0 free, 1 taken, 2 taken and waited for
};

class Hold
{
  public:
	explicit Hold(Lock& lock) : lock_(lock)
	{
		enter_critical();
		lock_.lock();
	}
	~Hold()
	{
		lock_.unlock();
		leave_critical();
	}
	Hold(const Hold&) = delete;
	Hold& operator=(const Hold&) = delete;

  private:
	Lock& lock_;
};

// time.cpp
uint64_t monotonic_ns();
uint64_t realtime_ns();
void sleep_until(uint64_t deadline_ns);
// The same, ended by a signal's handler: what is left.
uint64_t sleep_or_signal(uint64_t deadline_ns);

// random.cpp: before anything asks for a number.
void random_start();

// fd/open_file.cpp: the block's mounts and descriptors.
bool files_start();

// fd/terminal.cpp: a team that was given the controller's slot becomes it, unless there is one.
void terminal_start();

// environ.cpp
bool environ_start();

// thread/thread.cpp
void threads_start();
// The running thread's thread_local destructors, before exit()'s handlers.
void run_thread_destructors();
uint64_t team_cpu_ns();

// spawn/children.cpp
void children_start();
void write_usage(); // for the parent, before the end
uint64_t children_cpu_ns();

// mem/mmap.cpp: mmap and munmap with an errno value for an answer.
int map_anonymous(size_t size, int prot, void*& out);

} // namespace kaos::root
