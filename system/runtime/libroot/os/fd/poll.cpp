// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// poll, select and their like (LLD-10.4 §4.6).
#include "../signal/signal.hpp"
#include "../thread/thread.hpp"
#include "terminal.hpp"

#include <poll.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/time.h>

using namespace kaos::root;

namespace {

constexpr nfds_t kFilesMost = 4096;
constexpr uint32_t kFew = 16; // their files are held on the stack
constexpr int kIn = POLLIN | POLLRDNORM, kOut = POLLOUT | POLLWRNORM;

bool ready(PipeEnd& p)
{
	return p.is_writer() ? p.queue().writable() : p.queue().readable();
}

// What of a file can make somebody wait.
struct Ends {
	PipeEnd* at[2];
	explicit Ends(OpenFile& f)
	    : at{f.terminal != nullptr ? &f.terminal->input() : f.pipe,
		     f.terminal != nullptr ? &f.terminal->output() : nullptr}
	{
	}
	bool none() const { return at[0] == nullptr; }
};

// What is so of `events`, and what is told unasked.
int look_at_end(PipeEnd& p, int events)
{
	const int asked = events & (p.is_writer() ? kOut : kIn);
	int now = asked != 0 && ready(p) ? asked : 0;
	if (now != 0 && !p.is_writer()) {
		return now | (p.gone() ? POLLHUP : 0);
	}
	if (p.peer_gone_now()) { // its last bytes may have come since the look
		now = asked != 0 && ready(p) ? asked : 0;
		return now | (p.is_writer() ? POLLERR : POLLHUP);
	}
	return now;
}
int look(OpenFile& file, int events)
{
	int now = 0;
	const Ends ends(file);
	for (PipeEnd* const p : ends.at) {
		now |= p != nullptr ? look_at_end(*p, events) : 0;
	}
	// Whoever provided the terminal has gone.
	now = file.terminal != nullptr && (now & POLLERR) != 0 ? (now & ~POLLERR) | POLLHUP : now;
	return ends.none() ? events & (kIn | kOut) : now;
}

class Poll
{
  public:
	Poll(struct pollfd* fds, uint32_t count, OpenFile** files)
	    : fds_(fds), count_(count), files_(files)
	{
	}

	// Takes the files of the numbers that are asked for.
	void open()
	{
		for (uint32_t i = 0; i < count_; i++) {
			files_[i] = fds_[i].fd >= 0 ? fd_get(fds_[i].fd).take() : nullptr;
		}
	}
	void close()
	{
		for (uint32_t i = 0; i < count_; i++) {
			const Ref file(files_[i]);
		}
	}
	// How many have something to tell.
	int look_at_all()
	{
		int n = 0;
		for (uint32_t i = 0; i < count_; i++) {
			struct pollfd& f = fds_[i];
			f.revents = 0;
			if (f.fd >= 0) {
				f.revents = static_cast<short>(files_[i] != nullptr ? look(*files_[i], f.events)
				                                                    : POLLNVAL);
			}
			n += f.revents != 0;
		}
		return n;
	}
	// Only when nothing is ready: so all of them are pipes and terminals. False: the deadline came.
	bool sleep(Asleep& asleep, uint64_t deadline)
	{
		Source sources[kSourcesMax];
		uint32_t n = 0;
		bool all = true;
		for (uint32_t i = 0; i < count_; i++) {
			if (files_[i] == nullptr) {
				continue;
			}
			for (PipeEnd* const p : Ends(*files_[i]).at) {
				Source two[2];
				const uint32_t of = p != nullptr ? p->sources(two, !asked(i, *p)) : 0;
				if (n + of > kSourcesMax) {
					all = false;
					break;
				}
				for (uint32_t k = 0; k < of; k++) {
					sources[n++] = two[k];
				}
			}
		}
		return asleep.round(sources, n, all, deadline, [&] {
			bool nothing = true;
			for (uint32_t i = 0; i < count_; i++) {
				if (files_[i] == nullptr) {
					continue;
				}
				for (PipeEnd* const p : Ends(*files_[i]).at) {
					if (p != nullptr && asked(i, *p)) {
						const PipeSide side =
						    p->is_writer() ? PipeSide::Writers : PipeSide::Readers;
						nothing = p->queue().prepare_wait(side) && nothing;
					}
				}
			}
			return nothing;
		});
	}

  private:
	bool asked(uint32_t i, const PipeEnd& p) const
	{
		return (fds_[i].events & (p.is_writer() ? kOut : kIn)) != 0;
	}

	struct pollfd* const fds_;
	const uint32_t count_;
	OpenFile** const files_;
};

// Below zero: an errno value. `mask`: the caller's, for as long as this takes.
int poll_until(struct pollfd* fds, nfds_t count, uint64_t deadline, const sigset_t* mask)
{
	if (count > kFilesMost) {
		return EINVAL;
	}
	if (fds == nullptr && count != 0) {
		return EFAULT;
	}
	OpenFile* few[kFew];
	void* const block = count > kFew ? calloc(count, sizeof(OpenFile*)) : nullptr;
	if (count > kFew && block == nullptr) {
		return ENOMEM;
	}
	OpenFile** const files = block != nullptr ? static_cast<OpenFile**>(block) : few;
	const auto n = static_cast<uint32_t>(count);
	const uint64_t before = self()->signal_mask;
	int found = 0;
#ifdef KAOS_ROOT_FLAW_POLL_DEAF
	constexpr Interrupt::By kBy = Interrupt::By::Nothing;
#else
	constexpr Interrupt::By kBy = Interrupt::By::Handler;
#endif
	Asleep asleep(files, n, block, kBy);
	if (mask != nullptr) {
		set_mask(mask->__signals[0]); // a handler that runs here ends the wait as well
	}
	{
		const Critical whole;
		Poll p(fds, n, files);
		p.open();
		for (bool more = true;;) {
			found = p.look_at_all();
			if (found != 0 || !more) {
				break;
			}
			if (asleep.interrupted()) {
				found = EINTR;
				break;
			}
			more = deadline > monotonic_ns() && p.sleep(asleep, deadline);
		}
		p.close();
	}
	if (mask != nullptr) {
		set_mask(before);
	}
	free(block);
	return found;
}

uint64_t from_now(uint64_t ns)
{
	uint64_t at = 0;
	return __builtin_add_overflow(monotonic_ns(), ns, &at) ? kNoDeadline : at;
}

// False: it is no time.
bool deadline_of(const struct timespec* limit, uint64_t& out)
{
	out = kNoDeadline;
	if (limit == nullptr) {
		return true;
	}
	if (limit->tv_sec < 0 || limit->tv_nsec < 0 || limit->tv_nsec >= 1'000'000'000) {
		return false;
	}
	uint64_t ns = 0;
	if (!__builtin_mul_overflow(static_cast<uint64_t>(limit->tv_sec), 1'000'000'000, &ns) &&
	    !__builtin_add_overflow(ns, static_cast<uint64_t>(limit->tv_nsec), &ns)) {
		out = from_now(ns);
	}
	return true;
}

int select_until(int count, fd_set* read, fd_set* write, fd_set* except, uint64_t deadline,
                 const sigset_t* mask)
{
	if (count < 0 || count > FD_SETSIZE) {
		return EINVAL;
	}
	const auto most = static_cast<size_t>(count);
	auto* const fds = static_cast<struct pollfd*>(calloc(most + 1, sizeof(struct pollfd)));
	if (fds == nullptr) {
		return ENOMEM;
	}
	const auto in = [](int fd, const fd_set* set) { return set != nullptr && FD_ISSET(fd, set); };
	nfds_t n = 0;
	int r = 0;
	for (int fd = 0; fd < count; fd++) {
		const int events = (in(fd, read) ? POLLIN : 0) | (in(fd, write) ? POLLOUT : 0);
		if (events != 0 || in(fd, except)) {
			if (!fd_get(fd)) {
				r = EBADF;
				break;
			}
			fds[n++] = {.fd = fd, .events = static_cast<short>(events), .revents = 0};
		}
	}
	r = r == 0 ? poll_until(fds, n, deadline, mask) : r;
	if (r >= 0) {
		r = 0;
		for (nfds_t i = 0; i < n; i++) {
			const struct pollfd& f = fds[i];
			const auto keep = [&](fd_set* set, int asked, int events) {
				if (!in(f.fd, set)) {
					return;
				}
				if ((f.events & asked) != 0 && (f.revents & events) != 0) {
					r++;
				} else {
					FD_CLR(f.fd, set);
				}
			};
			keep(read, POLLIN, POLLIN | POLLHUP | POLLERR);
			keep(write, POLLOUT, POLLOUT | POLLERR);
			keep(except, 0, 0);
		}
	}
	free(fds);
	return r;
}

int answer(int r)
{
	return r < 0 ? fail(r) : r;
}

} // namespace

extern "C" {

int poll(struct pollfd* fds, nfds_t count, int timeout_ms) noexcept
{
	const uint64_t until =
	    timeout_ms < 0 ? kNoDeadline : from_now(static_cast<uint64_t>(timeout_ms) * 1'000'000);
	return answer(poll_until(fds, count, until, nullptr));
}

int ppoll(struct pollfd* fds, nfds_t count, const struct timespec* __restrict limit,
          const sigset_t* __restrict mask) noexcept
{
	uint64_t until = 0;
	return deadline_of(limit, until) ? answer(poll_until(fds, count, until, mask)) : fail(EINVAL);
}

int pselect(int count, fd_set* __restrict read, fd_set* __restrict write, fd_set* __restrict except,
            const struct timespec* __restrict limit, const sigset_t* __restrict mask) noexcept
{
	uint64_t until = 0;
	return deadline_of(limit, until) ? answer(select_until(count, read, write, except, until, mask))
	                                 : fail(EINVAL);
}

int select(int count, fd_set* __restrict read, fd_set* __restrict write, fd_set* __restrict except,
           struct timeval* __restrict limit) noexcept
{
	struct timespec t{};
	if (limit != nullptr) {
		if (limit->tv_usec < 0 || limit->tv_usec >= 1'000'000) {
			return fail(EINVAL);
		}
		t.tv_sec = limit->tv_sec;
		t.tv_nsec = limit->tv_usec * 1000;
	}
	return pselect(count, read, write, except, limit != nullptr ? &t : nullptr, nullptr);
}

} // extern "C"
