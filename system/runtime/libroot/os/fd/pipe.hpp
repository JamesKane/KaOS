// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One end of a pipe, as an open file has it (LLD-10.4 §3.3): the queue's memory, the signal of this
// side, the manager of that signal's bell, which hears when the other side has gone, and the other
// side's bell.
#pragma once

#include "asleep.hpp"

#include <kaos/pipe/end.hpp>
#include <kaos/ring/user_world.hpp>

namespace kaos::root {

struct PipeWorld : ring::UserWorld {
	using Order = kaos::sync::Order;
	static uint32_t load32(const uint32_t* p, Order o) { return __atomic_load_n(p, gnu(o)); }
	static void store32(uint32_t* p, uint32_t v, Order o) { __atomic_store_n(p, v, gnu(o)); }
	static uint32_t fetch_add32(uint32_t* p, uint32_t v, Order o)
	{
		return __atomic_fetch_add(p, v, gnu(o));
	}
	static uint32_t fetch_or32(uint32_t* p, uint32_t v, Order o)
	{
		return __atomic_fetch_or(p, v, gnu(o));
	}
	static uint32_t exchange32(uint32_t* p, uint32_t v, Order o)
	{
		return __atomic_exchange_n(p, v, gnu(o));
	}
	static uint64_t fetch_or(void* p, uint64_t v, Order o)
	{
		return __atomic_fetch_or(at(p), v, gnu(o));
	}
	static uint64_t fetch_and(void* p, uint64_t v, Order o)
	{
		return __atomic_fetch_and(at(p), v, gnu(o));
	}
	static bool cas(void* p, uint64_t expected, uint64_t wanted, Order o)
	{
		return __atomic_compare_exchange_n(at(p), &expected, wanted, false, gnu(o),
		                                   __ATOMIC_RELAXED);
	}
};
using PipeQueue = pipe::Queue<PipeWorld>;
using PipeSide = pipe::Side;

inline constexpr uint32_t kPipeHandles = 4;
inline constexpr uint64_t kPipeBit = 1; // of its signals

class PipeEnd
{
  public:
	// The handles are the caller's until this succeeds. Null: no memory, or it is no pipe.
	static PipeEnd* open(const kaos_handle_t (&handles)[kPipeHandles], bool writer);
	static void close(PipeEnd* end); // with its handles
	PipeEnd(const PipeEnd&) = delete;
	PipeEnd& operator=(const PipeEnd&) = delete;

	bool is_writer() const { return writer_; }
	PipeQueue& queue() { return queue_; }
	// For a child; into handles that are to be closed, 0 for one that could not be made.
	uint64_t copy_handles(kaos_handle_t (&out)[kPipeHandles]) const;
	static uint32_t rights(bool writer, uint32_t which);

	// Heard before: nobody has the other end. It stays so.
	bool gone() const { return __atomic_load_n(&gone_, __ATOMIC_ACQUIRE); }
	bool peer_gone_now();
	void ring(PipeSide side);
	// What wakes this side; `bell_only`: just the other side's end.
	uint32_t sources(Source (&out)[2], bool bell_only = false) const;

  private:
	PipeEnd(PipeQueue queue, void* at, const kaos_handle_t (&handles)[kPipeHandles], bool writer);
	~PipeEnd() = default;

	PipeQueue queue_;
	void* const at_;
	kaos_handle_t handles_[kPipeHandles]{}; // memory, signal, manager, ringer
	const bool writer_;
	bool gone_ = false;
};

// Two open files. 0, or an errno value.
int make_pipe(Ref& reader, Ref& writer, uint32_t status_flags);
// Bytes, or an errno value. A write that nobody will read has raised SIGPIPE.
int64_t read_pipe(OpenFile& file, void* data, size_t size, bool no_wait);
int64_t write_pipe(OpenFile& file, const void* data, size_t size, bool no_wait);

} // namespace kaos::root
