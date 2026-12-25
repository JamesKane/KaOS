// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "pipe.hpp"

#include <fcntl.h>
#include <new>
#include <stdlib.h>
#include <unistd.h>

namespace kaos::root {

namespace {

// A reader or a writer of one file, for kaos/pipe/end.hpp.
class End
{
  public:
	End(OpenFile& file, PipeEnd& end, Interrupt::By by, uint64_t deadline)
	    : end_(end), file_(&file), deadline_(deadline), asleep_(&file_, 1, nullptr, by)
	{
	}

	bool interrupted() { return asleep_.interrupted(); }
	bool gone() const { return end_.gone(); }
	bool peer_gone_now() { return end_.peer_gone_now(); }
	void ring(PipeSide side) { end_.ring(side); }
	template <class Look> pipe::Slept sleep(PipeSide, Look&& look)
	{
		Source sources[2];
		const uint32_t n = end_.sources(sources);
		const uint64_t before = monotonic_ns();
		const bool more = asleep_.round(sources, n, true, deadline_, look);
#ifdef KAOS_ROOT_FLAW_LIMIT_SHOWN
		if (asleep_.refused) {
			return pipe::Slept::Interrupted;
		}
#endif
		(void)end_.peer_gone_now();
		if (!more || asleep_.interrupted()) {
			return pipe::Slept::Interrupted;
		}
		return monotonic_ns() - before >= kSleepMostNs ? pipe::Slept::TimeOver : pipe::Slept::Woken;
	}

  private:
	PipeEnd& end_;
	OpenFile* const file_;
	const uint64_t deadline_;
	Asleep asleep_;
};

int64_t answer_of(const pipe::Answer& a)
{
	switch (a.said) {
	case pipe::Said::Bytes:
		return static_cast<int64_t>(a.bytes);
	case pipe::Said::Again:
		return EAGAIN;
	case pipe::Said::Gone:
		return EPIPE;
	case pipe::Said::Interrupted:
		return EINTR;
	default:
		return EIO;
	}
}

} // namespace

// ---- An end -------------------------------------------------------------------------------------

PipeEnd::PipeEnd(PipeQueue queue, std::byte* at, const PipeHandles& handles, bool writer)
    : queue_(queue), at_(at), handles_(handles), writer_(writer)
{
}

PipeEnd* PipeEnd::open(const PipeHandles& handles, bool writer)
{
	std::byte* const at = pty::map_pipe(g_team.domain, handles.at[pty::kMemory]);
	if (at == nullptr) {
		return nullptr;
	}
	const auto queue = PipeQueue::attach({at, pty::kPipeBytes});
	void* const room = queue ? malloc(sizeof(PipeEnd)) : nullptr;
	if (!queue || room == nullptr) {
		pty::unmap_pipe(g_team.domain, at);
		return nullptr;
	}
	return new (room) PipeEnd(*queue, at, handles, writer);
}

void PipeEnd::close(PipeEnd* end)
{
	pty::unmap_pipe(g_team.domain, end->at_);
	end->handles_.close();
	free(end);
}

uint64_t PipeEnd::copy_handles(PipeHandles& out) const
{
	uint64_t status = KAOS_OK;
	for (uint32_t i = 0; i < pty::kPipeHandles && status == KAOS_OK; i++) {
		const kaos_sysret r = call(KAOS_SYS_CAP_COPY, handles_.at[i], pty::pipe_rights(writer_, i));
		status = r.status;
		out.at[i] = status == KAOS_OK ? r.r1 : 0;
	}
	return status;
}

bool PipeEnd::peer_gone_now()
{
	if (!gone() && pty::peer_gone(handles_)) {
		__atomic_store_n(&gone_, true, __ATOMIC_RELEASE);
	}
	return gone();
}

uint32_t PipeEnd::sources(Source (&out)[2], bool bell_only) const
{
	out[0] = {.handle = handles_.at[pty::kManager], .bits = KAOS_WS_PEER_GONE, .is_signal = false};
	out[1] = {.handle = handles_.at[pty::kSignal], .bits = pty::kPipeBit, .is_signal = true};
	return bell_only ? 1 : 2;
}

// ---- Making one ---------------------------------------------------------------------------------

namespace {

int open_end(PipeHandles& handles, bool writer, uint32_t status_flags, Ref& out)
{
	Ref file(new_file(writer ? Kind::PipeWrite : Kind::PipeRead));
	PipeEnd* const end = file ? PipeEnd::open(handles, writer) : nullptr;
	if (end == nullptr) {
		handles.close();
		return ENOMEM;
	}
	file->pipe = end;
	file->readable = !writer;
	file->writable = writer;
	file->status_flags = status_flags;
	out = static_cast<Ref&&>(file);
	return 0;
}

} // namespace

int make_pipe(Ref& reader, Ref& writer, uint32_t status_flags)
{
	const Critical whole;
	PipeHandles of_reader, of_writer;
	if (const uint64_t s = pty::make_pipe(g_team.domain, of_reader, of_writer); s != KAOS_OK) {
		return s == KAOS_LIMIT ? EMFILE : ENOMEM;
	}
	if (const int r = open_end(of_reader, false, status_flags, reader); r != 0) {
		of_writer.close();
		return r;
	}
	const int r = open_end(of_writer, true, status_flags, writer);
	if (r != 0) {
		reader.reset();
	}
	return r;
}

// ---- Reading and writing ------------------------------------------------------------------------

int64_t read_pipe(OpenFile& file, PipeEnd& from, void* data, size_t size, const ReadPipe& how)
{
	const Critical whole;
	End end(file, from, how.by, how.deadline);
	const pipe::Answer a = pipe::read(from.queue(), end, {static_cast<std::byte*>(data), size},
	                                  {.no_wait = how.no_wait, .one_entry = how.one_entry});
	return a.said == pipe::Said::Interrupted && !end.interrupted() ? 0 : answer_of(a);
}

int64_t write_pipe(OpenFile& file, PipeEnd& to, const void* data, size_t size, bool no_wait)
{
	const Critical whole;
	End end(file, to, Interrupt::By::Nothing, kNoDeadline); // no signal ends it (LLD-10.2 §4.6)
	return answer_of(
	    pipe::write(to.queue(), end, {static_cast<const std::byte*>(data), size}, no_wait));
}

} // namespace kaos::root

using namespace kaos::root;

extern "C" {

int pipe2(int* fds, int flags) noexcept
{
	constexpr int kKnown = O_CLOEXEC | O_NONBLOCK;
	if (fds == nullptr) {
		return fail(EFAULT);
	}
	if ((flags & ~kKnown) != 0) {
		return fail(EINVAL);
	}
	Ref reader, writer;
	if (const int r = make_pipe(reader, writer, static_cast<uint32_t>(flags) & O_NONBLOCK);
	    r != 0) {
		return fail(r);
	}
	const uint32_t closing = (flags & O_CLOEXEC) != 0 ? FD_CLOEXEC : 0;
	const int from = fd_install(reader, closing, 0);
	if (from < 0) {
		return fail(from);
	}
	const int to = fd_install(writer, closing, 0);
	if (to < 0) {
		(void)close(from);
		return fail(to);
	}
	fds[0] = from;
	fds[1] = to;
	return 0;
}

int pipe(int* fds) noexcept
{
	return pipe2(fds, 0);
}

} // extern "C"
