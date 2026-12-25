// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
#include "pipe.hpp"

#include "../signal/signal.hpp"

#include <fcntl.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <new>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

namespace kaos::root {

namespace {

constexpr size_t kBytes = pipe::Layout<pipe::Standard>::kSize;
constexpr uint32_t kReadWrite = uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;

void close_all(const kaos_handle_t (&handles)[kPipeHandles])
{
	for (const kaos_handle_t h : handles) {
		if (h != 0) {
			(void)call(KAOS_SYS_CAP_CLOSE, h);
		}
	}
}

// A reader or a writer of one file, for kaos/pipe/end.hpp.
class End
{
  public:
	explicit End(OpenFile& file) : end_(*file.pipe), file_(&file) {}

	bool gone() const { return end_.gone(); }
	bool peer_gone_now() { return end_.peer_gone_now(); }
	void ring(PipeSide side) { end_.ring(side); }
	template <class Look> pipe::Slept sleep(PipeSide, Look&& look)
	{
		Source sources[2];
		const uint32_t n = end_.sources(sources);
		const uint64_t before = monotonic_ns();
		(void)asleep_.round(sources, n, true, kNoDeadline, look);
#ifdef KAOS_ROOT_FLAW_LIMIT_SHOWN
		if (asleep_.refused) {
			return pipe::Slept::Interrupted;
		}
#endif
		(void)end_.peer_gone_now();
		return monotonic_ns() - before >= kSleepMostNs ? pipe::Slept::TimeOver : pipe::Slept::Woken;
	}

  private:
	PipeEnd& end_;
	OpenFile* const file_;
	Asleep asleep_{&file_, 1, nullptr, Interrupt::By::Nothing}; // no signal ends it (LLD-10.2 §4.6)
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

PipeEnd::PipeEnd(PipeQueue queue, void* at, const kaos_handle_t (&handles)[kPipeHandles],
                 bool writer)
    : queue_(queue), at_(at), writer_(writer)
{
	for (uint32_t i = 0; i < kPipeHandles; i++) {
		handles_[i] = handles[i];
	}
}

PipeEnd* PipeEnd::open(const kaos_handle_t (&handles)[kPipeHandles], bool writer)
{
	const uint64_t at =
	    call(KAOS_SYS_VM_MAP, g_team.domain, handles[0], 0, kBytes / kPage, 0, kReadWrite).r1;
	if (at == 0) {
		return nullptr;
	}
	auto* const bytes = reinterpret_cast<std::byte*>(at);
	const auto queue = PipeQueue::attach({bytes, kBytes});
	void* const room = queue ? malloc(sizeof(PipeEnd)) : nullptr;
	if (room == nullptr) {
		(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, at, kBytes / kPage);
		return nullptr;
	}
	return new (room) PipeEnd(*queue, bytes, handles, writer);
}

void PipeEnd::close(PipeEnd* end)
{
	(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, to_word(end->at_), kBytes / kPage);
	close_all(end->handles_);
	free(end);
}

uint32_t PipeEnd::rights(bool writer, uint32_t which)
{
	switch (which) {
	case 0:
		return uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE | KAOS_RIGHT_GRANT;
	case 1: // a writer that gives chunks back rings for the other writers
		return uint32_t{KAOS_RIGHT_WAIT} | KAOS_RIGHT_GRANT |
		       (writer ? uint32_t{KAOS_RIGHT_RAISE} : 0);
	case 2:
		return uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT;
	default:
		return uint32_t{KAOS_RIGHT_SIGNAL} | KAOS_RIGHT_GRANT;
	}
}

uint64_t PipeEnd::copy_handles(kaos_handle_t (&out)[kPipeHandles]) const
{
	uint64_t status = KAOS_OK;
	for (uint32_t i = 0; i < kPipeHandles; i++) {
		const kaos_sysret r = status == KAOS_OK
		                          ? call(KAOS_SYS_CAP_COPY, handles_[i], rights(writer_, i))
		                          : kaos_sysret{};
		status = status == KAOS_OK ? r.status : status;
		out[i] = status == KAOS_OK ? r.r1 : 0;
	}
	return status;
}

bool PipeEnd::peer_gone_now()
{
	if (gone()) {
		return true;
	}
	kaos_cap_info info{};
	if (call(KAOS_SYS_CAP_INFO, handles_[2], to_word(&info)).status != KAOS_OK ||
	    (info.aux0 & KAOS_WS_PEER_GONE) == 0) {
		return false;
	}
	__atomic_store_n(&gone_, true, __ATOMIC_RELEASE);
	return true;
}

void PipeEnd::ring(PipeSide side)
{
	if ((side == PipeSide::Writers) == writer_) {
		(void)call(KAOS_SYS_SIGNAL_RAISE, handles_[1], kPipeBit);
	} else {
		(void)call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, handles_[3]);
	}
}

uint32_t PipeEnd::sources(Source (&out)[2], bool bell_only) const
{
	out[0] = {.handle = handles_[2], .bits = KAOS_WS_PEER_GONE, .is_signal = false};
	out[1] = {.handle = handles_[1], .bits = kPipeBit, .is_signal = true};
	return bell_only ? 1 : 2;
}

// ---- Making one ---------------------------------------------------------------------------------

namespace {

int open_end(const kaos_handle_t (&handles)[kPipeHandles], bool writer, uint32_t status_flags,
             Ref& out)
{
	Ref file(new_file(writer ? Kind::PipeWrite : Kind::PipeRead));
	PipeEnd* const end = file ? PipeEnd::open(handles, writer) : nullptr;
	if (end == nullptr) {
		close_all(handles);
		return ENOMEM;
	}
	file->pipe = end;
	file->readable = !writer;
	file->writable = writer;
	file->status_flags = status_flags;
	out = static_cast<Ref&&>(file);
	return 0;
}

bool format(kaos_handle_t memory)
{
	const uint64_t at =
	    call(KAOS_SYS_VM_MAP, g_team.domain, memory, 0, kBytes / kPage, 0, kReadWrite).r1;
	if (at == 0) {
		return false;
	}
	const bool ok = PipeQueue::format({reinterpret_cast<std::byte*>(at), kBytes});
	(void)call(KAOS_SYS_VM_UNMAP, g_team.domain, at, kBytes / kPage);
	return ok;
}

} // namespace

int make_pipe(Ref& reader, Ref& writer, uint32_t status_flags)
{
	const Critical whole;
	kaos_handle_t of_reader[kPipeHandles]{}, of_writer[kPipeHandles]{};
	uint64_t status = KAOS_OK;
	const auto made = [&](const kaos_sysret& r) {
		status = status == KAOS_OK ? r.status : status;
		return status == KAOS_OK ? r : kaos_sysret{};
	};
	const auto keep_only = [&](kaos_handle_t h, bool of, uint32_t which) {
		(void)made(call(KAOS_SYS_CAP_ATTENUATE, h, PipeEnd::rights(of, which)));
	};
	of_reader[0] = made(call(KAOS_SYS_MEM_CREATE, kBytes / kPage)).r1;
	of_reader[1] = made(call(KAOS_SYS_SIGNAL_CREATE)).r1;
	of_writer[1] = made(call(KAOS_SYS_SIGNAL_CREATE)).r1;
	if (status == KAOS_OK) {
		of_writer[0] = made(call(KAOS_SYS_CAP_COPY, of_reader[0], PipeEnd::rights(true, 0))).r1;
		const kaos_sysret data =
		    made(call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, of_reader[1], kPipeBit));
		of_reader[2] = data.r1;
		of_writer[3] = data.r2;
		const kaos_sysret space =
		    made(call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, of_writer[1], kPipeBit));
		of_writer[2] = space.r1;
		of_reader[3] = space.r2;
	}
	if (status == KAOS_OK) {
		keep_only(of_reader[0], false, 0);
		keep_only(of_reader[1], false, 1);
		keep_only(of_writer[1], true, 1);
	}
	if (status != KAOS_OK || !format(of_reader[0])) {
		close_all(of_reader);
		close_all(of_writer);
		return status == KAOS_LIMIT ? EMFILE : ENOMEM;
	}
	if (const int r = open_end(of_reader, false, status_flags, reader); r != 0) {
		close_all(of_writer);
		return r;
	}
	const int r = open_end(of_writer, true, status_flags, writer);
	if (r != 0) {
		reader.reset();
	}
	return r;
}

// ---- Reading and writing ------------------------------------------------------------------------

int64_t read_pipe(OpenFile& file, void* data, size_t size, bool no_wait)
{
	const Critical whole;
	End end(file);
	return answer_of(pipe::read(file.pipe->queue(), end, {static_cast<std::byte*>(data), size},
	                            {.no_wait = no_wait}));
}

int64_t write_pipe(OpenFile& file, const void* data, size_t size, bool no_wait)
{
	int64_t n = 0;
	{
		const Critical whole;
		End end(file);
		n = answer_of(pipe::write(file.pipe->queue(), end,
		                          {static_cast<const std::byte*>(data), size}, no_wait));
	}
	if (n == EPIPE) {
		raise_here(SIGPIPE, SI_USER);
	}
	return n;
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
