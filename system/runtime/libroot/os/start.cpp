// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// A program's start and end (LLD-10.1 §4.10), with the lists of what runs at its end.
#include "root.hpp"
#include "signal/signal.hpp"

#include <dlfcn.h>
#include <kaos/crash.h>
#include <kaos/rld.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

using namespace kaos::root;

namespace kaos::root {

constinit Team g_team;

namespace {

// A crash that names itself (LLD-03.7 §3.3): debug_server reports it, or the kernel ends the team.
// Should anything resume the thread, the team ends here with the same code.
[[noreturn]] void crash(uint64_t magic, const char* text, uint64_t size, int signal)
{
	register uint64_t a0 __asm__("a0") = to_word(text);
	register uint64_t a1 __asm__("a1") = size;
	register uint64_t a7 __asm__("a7") = magic;
	__asm__ volatile("ebreak" : "+r"(a0) : "r"(a1), "r"(a7) : "memory");
	for (;;) {
		(void)call(KAOS_SYS_DOMAIN_KILL, g_team.domain, KAOS_EXIT_SIGNALED + signal);
		(void)call(KAOS_SYS_THREAD_EXIT, 0);
	}
}

struct Handler {
	void (*with_argument)(void*); // __cxa_atexit's
	void (*plain)();              // atexit's
	void* argument;
	const void* image; // where the image starts whose handler it is; null: unknown
};

// The handlers in the order they came. Blocks are not freed: exit may be running through them.
struct Block {
	static constexpr uint32_t kHandlers = 32;
	Block* before = nullptr;
	uint32_t count = 0;
	Handler handlers[kHandlers] = {};
};

class AtExit
{
  public:
	bool add(const Handler& h)
	{
		const Hold l(lock_);
		if (last_->count == Block::kHandlers) {
			auto* const b = static_cast<Block*>(calloc(1, sizeof(Block)));
			if (b == nullptr) {
				return false;
			}
			b->before = last_;
			last_ = b;
		}
		last_->handlers[last_->count++] = h;
		return true;
	}

	// The last first, each once, with those that a handler adds. `image`: only that image's.
	void run(const void* image)
	{
		for (;;) {
			Handler h{};
			if (!take(image, h)) {
				return;
			}
			if (h.with_argument != nullptr) {
				h.with_argument(h.argument);
			} else {
				h.plain();
			}
		}
	}

  private:
	bool take(const void* image, Handler& out)
	{
		const Hold l(lock_);
		for (Block* b = last_; b != nullptr; b = b->before) {
			for (uint32_t i = b->count; i-- > 0;) {
				Handler& h = b->handlers[i];
				if ((h.with_argument != nullptr || h.plain != nullptr) &&
				    (image == nullptr || h.image == image)) {
					out = h;
					h = {};
					trim();
					return true;
				}
			}
		}
		return false;
	}
	// Empty places at the end are used again; those in the middle wait for exit.
	void trim()
	{
		while (last_->count != 0) {
			const Handler& h = last_->handlers[last_->count - 1];
			if (h.with_argument != nullptr || h.plain != nullptr) {
				return;
			}
			last_->count--;
		}
	}

	Lock lock_;
	Block first_;
	Block* last_ = &first_;
};

constinit AtExit g_at_exit, g_at_quick_exit;

const void* image_of(const void* address)
{
	Dl_info info{};
	return address != nullptr && dladdr(address, &info) != 0 ? info.dli_fbase : nullptr;
}

} // namespace

} // namespace kaos::root

extern "C" {

void* __dso_handle = nullptr; // libroot's own; no destructor of its is registered with it

[[noreturn]] void kaos_root_exit(int status)
{
	write_usage();
	(void)call(KAOS_SYS_DOMAIN_KILL, g_team.domain, static_cast<uint64_t>(status) & 0xff);
	// It is only slow to end, or has no right to: then at least this thread ends.
	for (;;) {
		(void)call(KAOS_SYS_THREAD_EXIT, static_cast<uint64_t>(status) & 0xff);
	}
}

[[noreturn]] void _exit(int status)
{
	kaos_root_exit(status);
}

[[noreturn]] void _Exit(int status)
{
	kaos_root_exit(status);
}

// LLD-10.2 §4.7. A handler may leave it with siglongjmp().
[[noreturn]] void kaos_root_abort(void)
{
	abort_handler();
	static constexpr char kText[] = "abort() called\n";
	kaos_root_log(kText, sizeof kText - 1);
	crash(KAOS_ABORT_MAGIC, kText, sizeof kText - 2, SIGABRT);
}

[[noreturn]] void abort(void)
{
	kaos_root_abort();
}

[[noreturn]] void __stack_chk_fail(void)
{
	static constexpr char kText[] = "stack overflow: a function's stack guard was changed\n";
	kaos_root_log(kText, sizeof kText - 1);
	crash(KAOS_ABORT_MAGIC, kText, sizeof kText - 2, SIGABRT);
}

// For the system's own servers and libraries: the startup block (LLD-03.1), as it came.
const void* __kaos_startup(void)
{
	return &g_team.startup.header();
}

int __cxa_atexit(void (*destructor)(void*), void* object, void* dso)
{
	return g_at_exit.add({.with_argument = destructor,
	                      .plain = nullptr,
	                      .argument = object,
	                      .image = image_of(dso)})
	           ? 0
	           : -1;
}

int atexit(void (*handler)(void)) noexcept
{
	return g_at_exit.add({.with_argument = nullptr,
	                      .plain = handler,
	                      .argument = nullptr,
	                      .image = image_of(reinterpret_cast<const void*>(handler))})
	           ? 0
	           : fail(ENOMEM);
}

int at_quick_exit(void (*handler)(void)) noexcept
{
	return g_at_quick_exit.add(
	           {.with_argument = nullptr, .plain = handler, .argument = nullptr, .image = nullptr})
			   ? 0
			   : fail(ENOMEM);
}

// crtend's, when an image goes; it names the image by its __dso_handle.
void __cxa_finalize(void* dso)
{
	const void* const image = image_of(dso);
	if (dso == nullptr || image != nullptr) {
		g_at_exit.run(image);
	}
}

[[noreturn]] void exit(int status) noexcept
{
	// A second thread waits for the first to end the team; a handler that calls exit goes on with
	// the handlers that are left.
	static Lock lock;
	static __kaos_thread* owner = nullptr;
	auto* const me = static_cast<__kaos_thread*>(kaos_this_tcb()->self);
	if (__atomic_load_n(&owner, __ATOMIC_RELAXED) != me) {
		lock.lock();
		__atomic_store_n(&owner, me, __ATOMIC_RELAXED);
	}
	run_thread_destructors();
	g_at_exit.run(nullptr);
	__kaos_rld_run_fini();
	kaos_root_flush_files(); // last: what the images' own ends still wrote
	kaos_root_exit(status);
}

[[noreturn]] void quick_exit(int status) noexcept
{
	g_at_quick_exit.run(nullptr);
	kaos_root_exit(status);
}

// crt1's one call (LLD-10.5 §4.4).
[[noreturn]] void __libroot_start_main(int (*main)(int, char**, char**), const void* block,
                                       const kaos_support_page* support)
{
	if (kaos::startup_open(block, g_team.startup) != kaos::StartupError::Ok) {
		__builtin_trap(); // runtime_loader has read it already
	}
	const kaos_startup_header& h = g_team.startup.header();
	g_team.support = support;
	g_team.domain = g_team.startup.slot(KAOS_SLOT_DOMAIN);
	kaos_domain_info info{};
	(void)call(KAOS_SYS_DOMAIN_INFO, g_team.domain, to_word(&info));
	g_team.koid = info.koid;
	random_start();
	threads_start();
	children_start();
	signals_start();
	auto** const argv = static_cast<char**>(calloc(size_t{h.argc} + 1, sizeof(char*)));
	bool ok = argv != nullptr && files_start() && environ_start();
	for (uint32_t i = 0; ok && i < h.argc; i++) {
		argv[i] = strdup(g_team.startup.argument(i));
		ok = argv[i] != nullptr;
	}
	if (!ok) {
		static constexpr char kText[] = "not enough memory, or a descriptor is gone\n";
		kaos_root_log(kText, sizeof kText - 1);
		kaos_root_exit(KAOS_EXIT_NOT_STARTED);
	}
	terminal_start();
	__kaos_rld_run_init();
	exit(main(static_cast<int>(h.argc), argv, environ));
}

} // extern "C"
