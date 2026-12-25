// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// One end of a pipe, as an open file has it (LLD-10.4 §3.3): the queue's memory, the signal of this
// side, the manager of that signal's bell, which hears when the other side has gone, and the other
// side's bell.
#pragma once

#include "asleep.hpp"

#include <kaos/pipe/end.hpp>
#include <kaos/pty/pipe_objects.hpp>

namespace kaos::root {

using PipeQueue = pipe::UserQueue;
using PipeSide = pipe::Side;
using PipeHandles = pty::PipeHandles;

class PipeEnd
{
  public:
	// The handles are the caller's until this succeeds. Null: no memory, or it is no pipe.
	static PipeEnd* open(const PipeHandles& handles, bool writer);
	static void close(PipeEnd* end); // with its handles
	PipeEnd(const PipeEnd&) = delete;
	PipeEnd& operator=(const PipeEnd&) = delete;

	bool is_writer() const { return writer_; }
	PipeQueue& queue() { return queue_; }
	// For a child; into handles that are to be closed, 0 for one that could not be made.
	uint64_t copy_handles(PipeHandles& out) const;

	// Heard before: nobody has the other end. It stays so.
	bool gone() const { return __atomic_load_n(&gone_, __ATOMIC_ACQUIRE); }
	bool peer_gone_now();
	void ring(PipeSide side) { pty::ring(handles_, writer_, side); }
	// What wakes this side; `bell_only`: just the other side's end.
	uint32_t sources(Source (&out)[2], bool bell_only = false) const;

  private:
	PipeEnd(PipeQueue queue, std::byte* at, const PipeHandles& handles, bool writer);
	~PipeEnd() = default;

	PipeQueue queue_;
	std::byte* const at_;
	PipeHandles handles_;
	const bool writer_;
	bool gone_ = false;
};

// Two open files. 0, or an errno value.
int make_pipe(Ref& reader, Ref& writer, uint32_t status_flags);
// Bytes, or an errno value.
struct ReadPipe {
	bool no_wait = false;
	bool one_entry = false; // a terminal's
	Interrupt::By by = Interrupt::By::Nothing;
	uint64_t deadline = kNoDeadline; // then there are none
};
int64_t read_pipe(OpenFile& file, PipeEnd& end, void* data, size_t size, const ReadPipe& how);
int64_t write_pipe(OpenFile& file, PipeEnd& end, const void* data, size_t size, bool no_wait);

} // namespace kaos::root
