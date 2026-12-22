// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What P1's freestanding test programs have for a runtime (LLD-12.6 §4.2): lines through
// log_write, and nothing else.
#pragma once

#include <cstdint>
#include <kaos/abi/calls.h>
#include <kaos/abi/start.h>
#include <kaos/abi/status.h>
#include <kaos/abi/support.h>
#include <kaos/abi/syscall.h>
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

[[noreturn]] inline void exit(u64 code)
{
	(void)call(KAOS_SYS_THREAD_EXIT, code);
	__builtin_trap();
}

} // namespace p1
