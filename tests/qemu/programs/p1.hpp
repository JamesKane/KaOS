// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What P1's freestanding test programs have for a runtime (LLD-12.6 §4.2): lines through
// log_write, checks that print one, and threads of their own.
#pragma once

#include <cstdint>
#include <kaos/abi/calls.h>
#include <kaos/abi/start.h>
#include <kaos/abi/status.h>
#include <kaos/abi/support.h>
#include <kaos/abi/syscall.h>
#include <kaos/abi/version.h>
#include <kstd/str_view.hpp>

namespace p1 {

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

inline kaos_sysret call(u64 number, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0, u64 a3 = 0, u64 a4 = 0,
                        u64 a5 = 0)
{
	return kaos_syscall(number, a0, a1, a2, a3, a4, a5);
}

// ipc_call, ipc_recv and ipc_reply_recv (LLD-02.1 §5.2): nothing in a register survives but
// a0-a4, sp, gp and tp.
inline kaos_sysret call_short(u64 number, u64 a0 = 0, u64 a1 = 0, u64 a2 = 0, u64 a3 = 0,
                              u64 a4 = 0)
{
	return kaos_syscall_short(number, a0, a1, a2, a3, a4);
}

// One line of the log, written whole when it ends.
class Line
{
  public:
	Line() = default;
	Line(const Line&) = delete;
	Line& operator=(const Line&) = delete;
	~Line()
	{
		text_[n_++] = '\n';
		(void)call(KAOS_SYS_LOG_WRITE, reinterpret_cast<u64>(text_), n_);
	}
	Line& operator<<(kstd::StrView s)
	{
		for (u64 i = 0; i < s.size(); i++) {
			put(s[i]);
		}
		return *this;
	}
	Line& operator<<(const char* s)
	{
		while (*s != 0) {
			put(*s++);
		}
		return *this;
	}
	Line& operator<<(u64 v)
	{
		char d[20];
		u32 n = 0;
		do {
			d[n++] = char('0' + v % 10);
			v /= 10;
		} while (v != 0);
		while (n != 0) {
			put(d[--n]);
		}
		return *this;
	}

  private:
	void put(char c)
	{
		if (n_ < sizeof(text_) - 1) {
			text_[n_++] = c;
		}
	}
	char text_[256]{};
	u32 n_ = 0;
};

extern const kaos_start_info* g_start;

[[noreturn]] inline void exit(u64 code)
{
#if defined(__riscv)
	// The end of the first program is the kernel's panic INIT_ENDED: its first thread waits
	// instead.
	const u64 here = reinterpret_cast<u64>(&code);
	if (g_start != nullptr && g_start->bootfs != 0 &&
	    here - g_start->stack_base < g_start->stack_size) {
		const u32 word = 0;
		for (;;) {
			(void)call(KAOS_SYS_ADDR_WAIT, reinterpret_cast<u64>(&word), 0, 0);
		}
	}
#endif
	(void)call(KAOS_SYS_THREAD_EXIT, code);
	__builtin_trap();
}

inline constexpr u64 kPage = KAOS_PAGE_SIZE;
inline constexpr u32 kReadWrite = u32{KAOS_PROT_READ} | KAOS_PROT_WRITE;

extern const char* const kProgram; // each program's own: what its lines start with
extern const kaos_support_page* g_support;
extern u32 g_bad;

void check(bool ok, const char* what); // counts what is wrong, and says it
// The program's last line: `<program>: selftest=FAIL`, if it cannot go on.
[[noreturn]] void give_up(const char* what);

// `memory`'s pages in this program's space; 0: refused.
u64 map(kaos_handle_t memory, u64 first, u64 pages, u32 prot);
void unmap(u64 va, u64 pages);
template <class T> const T* view(kaos_handle_t memory, u64 pages)
{
	const u64 va = map(memory, 0, pages, KAOS_PROT_READ);
	if (va == 0) {
		give_up("a start handle cannot be mapped");
	}
	return reinterpret_cast<const T*>(va);
}
void close(kaos_handle_t h);
// What `h` must be; its aux0.
u64 handle(kaos_handle_t h, u32 kind, u32 rights, const char* what);
u64 frames_used(); // charged to this program's domain
void yield();
u64 now(); // timebase ticks

// A core for each of `threads` threads, which all call this with a number of their own from 0 and a
// handle to themselves. The kernel puts a thread that wakes on the core with the least to do, and
// does not move it again (LLD-02.5 §4.7): one that finds itself on another's core sleeps, and wakes
// elsewhere. The core.
u32 core_of(kaos_handle_t thread);
u32 spread(u32 me, u32 threads, kaos_handle_t self);

// The exit code of `thread`, once it has one.
std::int64_t wait(kaos_handle_t thread);
// Does a thread that runs `body(a0)`, one of start.S's, get past it?
bool survives(void (*body)(), u64 a0);

} // namespace p1

// ---- start.S ----------------------------------------------------------------------------------
extern "C" {
void _start();
// It calls this with a0 and a1 as at the entry, and every other register's bits in `others`.
[[noreturn]] void p1_main(const kaos_start_info* start, const kaos_support_page* support,
                          p1::u64 others);
void try_clean();
void try_flush();
void try_inval();
void try_zero();
void try_store();
void try_load();
void try_jump();
p1::u64 leaf(p1::u64);
// Makes call r->x[17] with a0-a4 from r->x[10..14], register n holding 0x100 + n and FP register
// n holding 0x200 + n; then writes all of them to r.
struct CallRegs {
	p1::u64 x[32], f[32];
};
void call_with_regs(CallRegs* r);
}
