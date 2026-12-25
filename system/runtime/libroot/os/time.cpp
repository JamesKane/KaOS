// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Clocks and sleeping (LLD-10.1 §4.8). Both clocks are read without a kernel call.
#include "signal/signal.hpp"

#include <sys/time.h>
#include <time.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr uint64_t kSecond = 1'000'000'000;
constexpr uint64_t kNever = UINT64_MAX; // as a time: centuries away

uint64_t ticks()
{
	uint64_t t = 0;
	__asm__ volatile("rdtime %0" : "=r"(t));
	return t;
}

uint64_t to_ns(uint64_t t)
{
	const kaos_support_page& p = *g_team.support;
	return static_cast<uint64_t>((unsigned __int128){t} * p.ticks_to_ns_mult >>
	                             p.ticks_to_ns_shift);
}

bool valid(const timespec* t)
{
	return t != nullptr && t->tv_nsec >= 0 && t->tv_nsec < static_cast<int64_t>(kSecond);
}

// A time that does not fit is as good as never.
uint64_t to_ns(const timespec& t)
{
	if (t.tv_sec < 0) {
		return 0;
	}
	uint64_t ns = 0;
	if (__builtin_mul_overflow(static_cast<uint64_t>(t.tv_sec), kSecond, &ns) ||
	    __builtin_add_overflow(ns, static_cast<uint64_t>(t.tv_nsec), &ns)) {
		return kNever;
	}
	return ns;
}

uint64_t sum(uint64_t a, uint64_t b)
{
	uint64_t r = 0;
	return __builtin_add_overflow(a, b, &r) ? kNever : r;
}

timespec to_timespec(uint64_t ns)
{
	return {.tv_sec = static_cast<time_t>(ns / kSecond),
	        .tv_nsec = static_cast<int64_t>(ns % kSecond)};
}

// The kernel's deadline for a time on its clock: 0 and 1 mean something else there.
uint64_t deadline(uint64_t ns)
{
	return ns < 2 ? 2 : ns;
}

// 0, or an errno value.
int read_clock(clockid_t clock, uint64_t& ns)
{
	switch (clock) {
	case CLOCK_REALTIME:
		ns = realtime_ns();
		return 0;
	case CLOCK_MONOTONIC:
		ns = monotonic_ns();
		return 0;
	case CLOCK_PROCESS_CPUTIME_ID:
		ns = team_cpu_ns();
		return 0;
	case CLOCK_THREAD_CPUTIME_ID: {
		kaos_thread_info info{};
		const uint64_t s =
		    call(KAOS_SYS_THREAD_INFO, kaos_this_tcb()->thread, to_word(&info)).status;
		ns = info.cpu_time_ns;
		return kaos_root_status_to_errno(s);
	}
	default:
		return EINVAL;
	}
}

} // namespace

namespace kaos::root {

uint64_t monotonic_ns()
{
	return to_ns(ticks());
}

// The page's writer makes the sequence odd while it changes the numbers (LLD-02.1 §3.6).
uint64_t realtime_ns()
{
	const kaos_support_page& p = *g_team.support;
	for (;;) {
		const uint64_t before = __atomic_load_n(&p.utc_seq, __ATOMIC_ACQUIRE);
		const uint64_t seconds = __atomic_load_n(&p.utc_seconds, __ATOMIC_RELAXED);
#ifdef KAOS_ROOT_FLAW_TORN_CLOCK
		sleep_until(monotonic_ns() + 20'000); // on one hart too, a writer gets in here
#endif
		const uint64_t nanoseconds = __atomic_load_n(&p.utc_nanoseconds, __ATOMIC_RELAXED);
		const uint64_t at = __atomic_load_n(&p.utc_ticks_at, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		bool whole = (before & 1) == 0 && __atomic_load_n(&p.utc_seq, __ATOMIC_RELAXED) == before;
#ifdef KAOS_ROOT_FLAW_TORN_CLOCK
		whole = whole || before != 0;
#endif
		if (whole) {
			return seconds * kSecond + nanoseconds + to_ns(ticks() - at);
		}
	}
}

// For libroot's own waits: nothing ends it.
void sleep_until(uint64_t deadline_ns)
{
	static const uint32_t word = 0;
	while (monotonic_ns() < deadline_ns) {
		(void)call(KAOS_SYS_ADDR_WAIT, to_word(&word), 0, deadline(deadline_ns));
	}
}

uint64_t sleep_or_signal(uint64_t deadline_ns)
{
	const Seen first = event_now();
	for (Seen seen = first;; seen = event_now()) {
		const uint64_t now = monotonic_ns();
		if (now >= deadline_ns) {
			return 0;
		}
		if (handler_ran(first)) {
			return deadline_ns - now;
		}
		event_wait(seen, deadline_ns);
	}
}

} // namespace kaos::root

extern "C" {

int kaos_root_clock_gettime(int clock, struct timespec* out)
{
	uint64_t ns = 0;
	const int r = read_clock(clock, ns);
	if (r == 0) {
		*out = to_timespec(ns);
	}
	return r;
}

int kaos_root_futex_wait(const uint32_t* word, uint32_t expected, const struct timespec* limit,
                         bool realtime)
{
	uint64_t until = kForever;
	if (limit != nullptr) {
		if (!valid(limit)) {
			return EINVAL;
		}
		uint64_t at = to_ns(*limit);
		if (realtime) {
			// The same moment on the kernel's clock. Setting the clock meanwhile does not move it.
			const uint64_t now = realtime_ns();
			at = at > now ? sum(monotonic_ns(), at - now) : 0;
		}
		until = deadline(at);
	}
	const uint64_t s = call(KAOS_SYS_ADDR_WAIT, to_word(word), expected, until).status;
	return s == KAOS_WOULD_BLOCK ? 0 : kaos_root_status_to_errno(s);
}

int kaos_root_futex_wake(const uint32_t* word, uint32_t count)
{
	const kaos_sysret r = call(KAOS_SYS_ADDR_WAKE, to_word(word), count == UINT32_MAX ? 0 : count);
	return r.status == KAOS_OK ? static_cast<int>(r.r1) : kaos_root_status_to_errno(r.status);
}

int clock_gettime(clockid_t clock, struct timespec* out) noexcept
{
	const int r = kaos_root_clock_gettime(clock, out);
	return r == 0 ? 0 : fail(r);
}

int clock_getres(clockid_t clock, struct timespec* out) noexcept
{
	uint64_t ns = 0;
	if (const int r = read_clock(clock, ns); r != 0) {
		return fail(r);
	}
	if (out != nullptr) {
		const uint64_t tick =
		    (kSecond + g_team.support->timebase_hz - 1) / g_team.support->timebase_hz;
		*out = to_timespec(tick);
	}
	return 0;
}

int clock_settime(clockid_t, const struct timespec*) noexcept
{
	return fail(EPERM); // the user sets the clock, in the preferences
}

// Answers its error, and leaves errno.
int clock_nanosleep(clockid_t clock, int flags, const struct timespec* time,
                    struct timespec* remaining) noexcept
{
	if (!valid(time) || (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)) {
		return EINVAL;
	}
	const uint64_t ns = to_ns(*time);
	if ((flags & TIMER_ABSTIME) == 0) {
		if (time->tv_sec < 0) {
			return EINVAL;
		}
		const uint64_t left = sleep_or_signal(sum(monotonic_ns(), ns));
		if (left != 0 && remaining != nullptr) {
			*remaining = to_timespec(left);
		}
		return left != 0 ? EINTR : 0;
	}
	if (clock == CLOCK_MONOTONIC) {
		return sleep_or_signal(ns) != 0 ? EINTR : 0;
	}
	{
		// Looked at again each second at most: somebody may set the clock.
		for (uint64_t now = realtime_ns(); now < ns; now = realtime_ns()) {
			const uint64_t left = ns - now;
			if (sleep_or_signal(sum(monotonic_ns(), left < kSecond ? left : kSecond)) != 0) {
				return EINTR;
			}
		}
	}
	return 0;
}

int nanosleep(const struct timespec* time, struct timespec* remaining) noexcept
{
	const int r = clock_nanosleep(CLOCK_MONOTONIC, 0, time, remaining);
	return r == 0 ? 0 : fail(r);
}

unsigned int sleep(unsigned int seconds) noexcept
{
	const uint64_t left = sleep_or_signal(sum(monotonic_ns(), seconds * kSecond));
	return static_cast<unsigned int>((left + kSecond - 1) / kSecond);
}

int usleep(useconds_t microseconds) noexcept
{
	const uint64_t until = sum(monotonic_ns(), uint64_t{microseconds} * 1000);
	return sleep_or_signal(until) == 0 ? 0 : fail(EINTR);
}

time_t time(time_t* out) noexcept
{
	const auto t = static_cast<time_t>(realtime_ns() / kSecond);
	if (out != nullptr) {
		*out = t;
	}
	return t;
}

int gettimeofday(struct timeval* out, void*) noexcept
{
	const uint64_t ns = realtime_ns();
	out->tv_sec = static_cast<time_t>(ns / kSecond);
	out->tv_usec = static_cast<suseconds_t>(ns % kSecond / 1000);
	return 0;
}

int timespec_get(struct timespec* out, int base) noexcept
{
	if (base != TIME_UTC) {
		return 0;
	}
	*out = to_timespec(realtime_ns());
	return base;
}

clock_t clock(void) noexcept
{
	return static_cast<clock_t>(team_cpu_ns() / (kSecond / CLOCKS_PER_SEC));
}

} // extern "C"
