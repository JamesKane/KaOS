// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The states of the services (LLD-03.2 §4.2, §4.6, §4.8): order, readiness, restarts, safe mode and
// the way down. It makes no kernel call: `Host` launches, raises, kills and tells the time, so that
// the same code runs in host tests with a clock of theirs.
//
// One thread calls it. state() alone may be asked by any.
//
//   uint64_t now()
//   bool start(i)               launches it, and comes back when its thread runs or it failed; one
//                               of the volume is only asked for, and taken(), created() or
//                               start_failed() follow
//   bool give_up(i)             nobody may launch that one any more; true: its domain is there
//   void forget_volume()        the volume's services are out of the table
//   void raise(i, bits)         its control signal
//   void kill(i)                its domain; ended() follows
//   bool cleared()              ends what the factory made; false: something is still ending
//   void note(i, Note, value)   for the log
//   void over(Over, i)          every service has stopped, for good
#pragma once

#include <kaos/service/protocol.h>
#include <kaos/servicetable/servicetable.hpp>

namespace kaos::init {

using servicetable::Entry;
using servicetable::kServicesMax;
using servicetable::Origin;
using servicetable::Policy;

inline constexpr uint64_t kSecond = 1'000'000'000;
inline constexpr uint64_t kNever = ~uint64_t{0};
inline constexpr uint64_t kFailureWindow = 60 * kSecond;
inline constexpr uint32_t kFailures = 3;
inline constexpr uint64_t kShutdownMax = 90 * kSecond;
inline constexpr uint64_t kSafeStop = 2 * kSecond; // on the way to the safe profile
inline constexpr uint64_t kPollNs = 10'000'000;    // while the factory's domains end
inline constexpr uint32_t kBackOff[] = {0, 1, 2, 4, 8, 16, 32, 60};
inline constexpr uint32_t kBackOffs = sizeof kBackOff / sizeof kBackOff[0];

enum class State : uint32_t {
	Waiting = KAOS_SERVICE_WAITING,
	Starting = KAOS_SERVICE_STARTING,
	Up = KAOS_SERVICE_UP,
	Ready = KAOS_SERVICE_READY,
	Stopping = KAOS_SERVICE_STOPPING,
	Ended = KAOS_SERVICE_ENDED, // waits in its back-off
	Done = KAOS_SERVICE_DONE,
};
enum class Phase : uint8_t { Running, ToSafe, Down, Over };
enum class Over : uint8_t { PowerOff, Reset, CannotStart };
enum class Note : uint8_t {
	Ready,       // after so many ms
	Ended,       // code
	NotStarted,  // start() has said why
	Late,        // not ready after so many s: killed
	StopLate,    // still there after its stop time: killed
	BackOff,     // s until the next start
	SafeProfile, // because of this one
	Cannot,      // in the safe profile too
};

template <class Host> class Supervisor
{
  public:
	constexpr explicit Supervisor(Host& host) : host_(host) {}

	void begin(const Entry* table, uint32_t count, bool safe)
	{
		table_ = table;
		count_ = count;
		safe_ = safe;
		for (uint32_t i = 0; i < count; i++) {
			s_[i] = {};
			if (table[i].name == "vfs") {
				vfs_ = i;
			}
			if ((table[i].grants & servicetable::kLogRing) != 0) {
				log_ = i;
			}
		}
	}
	// Another table of the volume: its services that go or change were retired, and have ended.
	void extended(uint32_t count)
	{
		for (uint32_t i = 0; i < count || i < count_; i++) {
			if (of_volume(i) && (s_[i].retired || i >= count_)) {
				fresh(s_[i], !empty(i));
			}
		}
		count_ = count;
	}

	State state(uint32_t i) const
	{
		State s;
		__atomic_load(&s_[i].state, &s, __ATOMIC_ACQUIRE);
		return s;
	}
	bool running(uint32_t i) const
	{
		const State s = state(i);
		return s == State::Starting || s == State::Up || s == State::Ready || s == State::Stopping;
	}
	uint32_t starts(uint32_t i) const { return __atomic_load_n(&s_[i].starts, __ATOMIC_RELAXED); }
	int64_t last_code(uint32_t i) const { return __atomic_load_n(&s_[i].code, __ATOMIC_RELAXED); }
	// It failed often: it starts without what the user has put into it (§4.2).
	bool plain(uint32_t i) const { return __atomic_load_n(&s_[i].plain, __ATOMIC_RELAXED); }
	bool safe() const { return __atomic_load_n(&safe_, __ATOMIC_RELAXED); }
	Phase phase() const { return phase_; }

	// Everything whose time has come. Call it after each event, and at deadline().
	void run()
	{
		for (bool again = true; again;) {
			again = false;
			for (uint32_t i = 0; i < count_; i++) {
				again = step(i) || again;
			}
		}
		if (phase_ == Phase::ToSafe || phase_ == Phase::Down) {
			finish();
		}
	}
	uint64_t deadline() const
	{
		uint64_t first = poll_;
		for (uint32_t i = 0; i < count_; i++) {
			first = s_[i].at < first ? s_[i].at : first;
		}
		return first;
	}

	// What became of a start that the registrar has in hand. The caller compares attempts.
	void taken(uint32_t i)
	{
		if (s_[i].state == State::Starting) {
			s_[i].at = host_.now() + table_[i].ready * kSecond;
		}
	}
	void created(uint32_t i)
	{
		if (s_[i].state == State::Starting) {
			to(s_[i], State::Up); // its time runs already
		}
	}
	void start_failed(uint32_t i)
	{
		if (s_[i].state == State::Starting) {
			not_started(i);
		}
	}
	// It is to end for good, though the system goes on.
	void retire(uint32_t i)
	{
		One& s = s_[i];
		s.retired = true;
		if (s.state == State::Up || s.state == State::Ready) {
			s.at = host_.now() + table_[i].stop * kSecond;
			to(s, State::Stopping);
			host_.raise(i, KAOS_CONTROL_STOP);
		} else if (s.state == State::Starting && host_.give_up(i)) {
			to(s, State::Stopping);
			end(i);
		} else if (s.state != State::Stopping) {
			s.at = kNever;
			to(s, State::Done);
		}
	}

	void ready(uint32_t i)
	{
		One& s = s_[i];
		if (s.state != State::Up || s.killed) {
			return; // twice, or it is being stopped
		}
		s.misses = 0;
		s.at = kNever;
		to(s, State::Ready);
		host_.note(i, Note::Ready, (host_.now() - s.since) / 1'000'000);
		tell_others(i);
	}

	void ended(uint32_t i, int64_t code)
	{
		One& s = s_[i];
		const bool asked = s.state == State::Stopping;
		__atomic_store_n(&s.code, code, __ATOMIC_RELAXED);
		s.at = kNever;
		if (!asked || code != 0) {
			host_.note(i, Note::Ended, static_cast<uint64_t>(code));
		}
		if (asked || phase_ != Phase::Running) {
			to(s, State::Done);
		} else if (table_[i].policy == Policy::Once) {
			s.served = code == 0;
			to(s, State::Done);
		} else {
			failed(i);
		}
		tell_others(i);
	}

	// The way down. The second call does not make it longer.
	void shutdown(bool reset)
	{
		if (phase_ == Phase::Down || phase_ == Phase::Over) {
			return;
		}
		go_down(reset ? Over::Reset : Over::PowerOff, kNever32);
	}

  private:
	static constexpr uint32_t kNever32 = ~uint32_t{0};
	struct One {
		State state = State::Waiting;
		uint32_t starts = 0;
		int64_t code = 0;
		uint64_t since = 0;   // its thread's start
		uint64_t at = kNever; // when the state's time is over
		uint64_t failures[kFailures]{};
		uint32_t failure_count = 0, back_off = 0;
		uint32_t misses = 0;  // failures in a row in which it was never ready
		bool killed = false;  // it had its time; ended() comes
		bool served = false;  // `once`, and it ended well
		bool plain = false;   // see plain()
		bool retired = false; // the next table may have another entry here
	};

	static void to(One& s, State state) { __atomic_store(&s.state, &state, __ATOMIC_RELEASE); }
	bool empty(uint32_t i) const { return table_[i].name.size() == 0; }
	bool of_volume(uint32_t i) const { return table_[i].origin == Origin::Volume; }
	// But for `starts`: an attempt's number is never used twice.
	static void fresh(One& s, bool waits)
	{
		s.failure_count = s.back_off = s.misses = 0;
		s.killed = s.served = false;
		s.retired = !waits;
		s.at = kNever;
		__atomic_store_n(&s.plain, false, __ATOMIC_RELAXED);
		__atomic_store_n(&s.code, 0, __ATOMIC_RELAXED);
		to(s, waits ? State::Waiting : State::Done);
	}
	bool in_profile(uint32_t i) const
	{
		return (uint32_t(table_[i].profile) & (safe_ ? 2U : 1U)) != 0;
	}
	bool needs_met(uint32_t i) const
	{
#ifdef KAOS_INIT_FLAW_NEEDS
		return true;
#endif
		for (uint32_t n = 0; n < count_; n++) {
			if ((table_[i].needs >> n & 1) != 0 && s_[n].state != State::Ready && !s_[n].served) {
				return false;
			}
		}
		return true;
	}
	bool needed(uint32_t i) const // by one that runs
	{
#ifdef KAOS_INIT_FLAW_STOP_ORDER
		return false;
#endif
		for (uint32_t n = 0; n < count_; n++) {
			if ((table_[n].needs >> i & 1) != 0 && running(n)) {
				return true;
			}
		}
		return false;
	}
	void tell_others(uint32_t i)
	{
		for (uint32_t n = 0; n < count_; n++) {
			if (n != i && (s_[n].state == State::Up || s_[n].state == State::Ready)) {
				host_.raise(n, KAOS_CONTROL_SERVICES);
			}
		}
	}

	// True if another service may now do something that it could not before.
	bool step(uint32_t i)
	{
		One& s = s_[i];
		const uint64_t now = host_.now();
		if (phase_ != Phase::Running) {
			return step_down(i, now);
		}
		switch (s.state) {
		case State::Ended:
			if (now < s.at) {
				return false;
			}
			s.at = kNever;
			to(s, State::Waiting);
			[[fallthrough]];
		case State::Waiting:
			if (!in_profile(i) || !needs_met(i)) {
				return false;
			}
			start(i);
			return true;
		case State::Starting: // of the volume
			if (now >= s.at) {
				host_.note(i, Note::Late, table_[i].ready);
				if (host_.give_up(i)) {
					to(s, State::Up);
					end(i);
				} else {
					not_started(i);
					return true; // it may start again at once
				}
			}
			return false;
		case State::Up:
			if (now >= s.at) {
				host_.note(i, Note::Late, table_[i].ready);
				end(i);
			}
			return false;
		case State::Stopping: // retire()
			if (now >= s.at) {
				host_.note(i, Note::StopLate, 0);
				end(i);
			}
			return false;
		default:
			return false;
		}
	}
	void not_started(uint32_t i)
	{
		s_[i].at = kNever;
		host_.note(i, Note::NotStarted, 0);
		if (table_[i].policy == Policy::Once) {
			to(s_[i], State::Done);
		} else {
			failed(i);
		}
	}
	void start(uint32_t i)
	{
		One& s = s_[i];
#ifdef KAOS_INIT_FLAW_COUNT_LOST
		s.failure_count = s.misses = 0;
#endif
		s.killed = false;
		s.since = host_.now();
		__atomic_store_n(&s.starts, s.starts + 1, __ATOMIC_RELAXED);
		to(s, State::Starting);
		s.at = kNever;
		if (!host_.start(i)) {
			return not_started(i);
		}
		if (of_volume(i)) {
			return; // nobody has taken it yet, and until then its time does not run
		}
		s.at = host_.now() + table_[i].ready * kSecond;
		to(s, State::Up);
	}
	void end(uint32_t i)
	{
		s_[i].killed = true;
		s_[i].at = kNever;
		host_.kill(i);
	}

	void failed(uint32_t i)
	{
		One& s = s_[i];
		const uint64_t now = host_.now();
		if (s.state == State::Ready && now - s.since >= kFailureWindow) {
			s.back_off = 0;
		}
		s.misses++;
		s.failures[s.failure_count++ % kFailures] = now;
#ifndef KAOS_INIT_FLAW_COUNT_STAYS
		const uint64_t oldest = s.failures[s.failure_count % kFailures];
		const bool often = s.failure_count >= kFailures && now - oldest <= kFailureWindow;
#else
		const bool often = s.failure_count >= kFailures;
#endif
		if (table_[i].policy == Policy::Critical && (often || s.misses >= kFailures)) {
			to(s, State::Done);
			if (safe_) {
				host_.note(i, Note::Cannot, 0);
				go_down(Over::CannotStart, i);
			} else {
				host_.note(i, Note::SafeProfile, 0);
				phase_ = Phase::ToSafe;
				cause_ = i;
			}
			return;
		}
		if (of_volume(i) && often) {
			__atomic_store_n(&s.plain, true, __ATOMIC_RELAXED);
		}
		const uint32_t wait = kBackOff[s.back_off];
		s.back_off += s.back_off + 1 < kBackOffs ? 1 : 0;
		s.at = now + wait * kSecond;
		if (wait != 0) {
			host_.note(i, Note::BackOff, wait);
		}
		to(s, State::Ended);
	}

	// ---- The way down: nothing starts, and what nobody needs any more stops ----

	void go_down(Over why, uint32_t cause)
	{
		phase_ = Phase::Down;
		over_ = why;
		cause_ = cause;
		end_ = host_.now() + kShutdownMax;
	}
	uint64_t stop_time(uint32_t i, uint64_t now) const
	{
		const uint64_t own = table_[i].stop * kSecond;
		if (phase_ == Phase::ToSafe) {
			return now + (i == vfs_ ? own : (own < kSafeStop ? own : kSafeStop));
		}
		if (i == vfs_ || vfs_ == kNever32) {
			return now + own;
		}
		const uint64_t kept =
		    table_[vfs_].stop * kSecond; // the vfs gets its own time, whatever comes
		const uint64_t end = end_ > kept ? end_ - kept : 0;
		const uint64_t at = now + own < end ? now + own : end;
		return at > now ? at : now;
	}
	bool stays(uint32_t i) const // the log, on the way to the safe profile
	{
		return phase_ == Phase::ToSafe && i == log_ && i != cause_;
	}
	bool step_down(uint32_t i, uint64_t now)
	{
		One& s = s_[i];
		switch (s.state) {
		case State::Waiting:
		case State::Ended:
			s.at = kNever;
			to(s, State::Done);
			return true;
		case State::Starting:
			if (host_.give_up(i)) {
				to(s, State::Stopping);
				end(i);
				return false;
			}
			s.at = kNever;
			to(s, State::Done);
			return true;
		case State::Up:
		case State::Ready:
			if (stays(i) || needed(i)) {
				return false;
			}
			s.at = stop_time(i, now);
			to(s, State::Stopping);
			host_.raise(i, KAOS_CONTROL_STOP);
			return false;
		case State::Stopping:
			if (now >= s.at) {
				host_.note(i, Note::StopLate, 0);
				end(i);
			}
			return false;
		default:
			return false;
		}
	}
	void finish()
	{
		poll_ = kNever;
		for (uint32_t i = 0; i < count_; i++) {
			if (s_[i].state != State::Done && !stays(i)) {
				return;
			}
		}
		if (!host_.cleared()) {
			poll_ = host_.now() + kPollNs;
			return;
		}
		if (phase_ == Phase::Down) {
			phase_ = Phase::Over;
			host_.over(over_, cause_);
			return;
		}
		host_.forget_volume();
		for (uint32_t i = 0; i < count_; i++) {
			if (!stays(i) || s_[i].state == State::Done) {
				fresh(s_[i], !empty(i)); // others may ask for its state now
			}
		}
		__atomic_store_n(&safe_, true, __ATOMIC_RELAXED);
		phase_ = Phase::Running;
		run();
	}

	Host& host_;
	const Entry* table_ = nullptr;
	One s_[kServicesMax]{};
	uint64_t end_ = 0, poll_ = kNever;
	uint32_t count_ = 0, vfs_ = kNever32, log_ = kNever32, cause_ = kNever32;
	Phase phase_ = Phase::Running;
	Over over_ = Over::PowerOff;
	bool safe_ = false;
};

} // namespace kaos::init
