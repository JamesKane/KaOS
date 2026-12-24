// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What the Kernel Kit's parts share: BeOS's time limits, names, and the use of an object by number.
#pragma once

#include "../sync/sys.hpp"
#include "../sync/table.hpp"

#include <OS.h>
#include <stdlib.h>
#include <string.h>

namespace kaos::root {

enum Use : uint32_t { kUsesNothing, kUsesSem, kUsesPort };

int64_t team_koid();
status_t from_status(uint64_t kernel_status);

inline uint64_t add_us(uint64_t now_ns, bigtime_t us)
{
	uint64_t ns = 0;
	return __builtin_mul_overflow(uint64_t(us), uint64_t{1000}, &ns) ||
	               __builtin_add_overflow(ns, now_ns, &ns)
	           ? sync::kNoLimit
			   : ns;
}

// BeOS's flags and timeout as a deadline of the kernel's: none, at once, or a time.
inline uint64_t deadline_of(uint32 flags, bigtime_t timeout)
{
	if ((flags & (B_RELATIVE_TIMEOUT | B_ABSOLUTE_TIMEOUT)) == 0 || timeout == B_INFINITE_TIMEOUT) {
		return sync::kNoLimit;
	}
	if ((flags & B_RELATIVE_TIMEOUT) != 0) {
		return timeout <= 0 ? sync::kPoll : add_us(monotonic_ns(), timeout);
	}
	constexpr uint64_t kPast = 2; // over, but no poll
	if ((flags & B_TIMEOUT_REAL_TIME_BASE) != 0) {
		const auto now = int64_t(realtime_ns() / 1000);
		return timeout <= now ? kPast : add_us(monotonic_ns(), timeout - now);
	}
	return timeout <= 0 ? kPast : add_us(0, timeout);
}

inline status_t to_status(sync::Answer a, status_t gone)
{
	switch (a) {
	case sync::Answer::ok:
		return B_OK;
	case sync::Answer::gone:
		return gone;
	case sync::Answer::would_block:
		return B_WOULD_BLOCK;
	case sync::Answer::timed_out:
		return B_TIMED_OUT;
	case sync::Answer::interrupted:
		return B_INTERRUPTED;
	case sync::Answer::no_memory:
		return B_NO_MEMORY;
	default:
		return B_BAD_VALUE;
	}
}

inline void copy_name(char (&to)[B_OS_NAME_LENGTH], const char* from)
{
	const size_t n = from != nullptr ? strnlen(from, sizeof to - 1) : 0;
	memcpy(to, from != nullptr ? from : "", n);
	memset(to + n, 0, sizeof to - n);
}

// While it lives, the object does. T has `static Table table`, `static void free(T*)`, `kUse`.
template <class T> class InUse
{
  public:
	explicit InUse(int32_t id) : id_(id)
	{
		T* gone = nullptr;
		sync::Sys::enter();
		object_ = T::table.enter(id, gone);
		if (object_ != nullptr) {
			this_note().used = id;
			this_note().use = T::kUse;
		}
		sync::Sys::leave();
		T::free(gone);
	}
	~InUse()
	{
		if (object_ != nullptr) {
			sync::Sys::enter();
			this_note().use = kUsesNothing;
			T* const gone = T::table.leave(id_);
			sync::Sys::leave();
			T::free(gone);
		}
	}
	InUse(const InUse&) = delete;
	InUse& operator=(const InUse&) = delete;

	explicit operator bool() const { return object_ != nullptr; }
	T* operator->() const { return object_; }

  private:
	int32_t id_;
	T* object_;
};

// What a killed thread was in.
void leave_sem(int32_t id);
void leave_port(int32_t id);

// A mailbox is a port that nobody finds (§4.7).
port_id create_hidden_port(int32 capacity);
status_t write_from(port_id id, thread_id sender, int32 code, const void* buffer, size_t size);
ssize_t read_with_sender(port_id id, thread_id* sender, int32* code, void* buffer, size_t size);

} // namespace kaos::root
