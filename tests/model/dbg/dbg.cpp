// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.7 §8's models: stops and register access on the kernel's own scheduler, its call path and
// its address waits; with them LLD-02.2's `ipc.k59-read`. The kit is wait/kit.hpp's.
//
// Thread 1, the target, runs on core 0 and nowhere else: model thread 0 is that core, in the kernel
// and in the target's program. The others are debuggers, killers and servers: core 1 with its
// thread 2, and one that is no core of the scheduler's.
#include "../wait/kit.hpp"

#include <algorithm>
#include <ipc/fault.hpp>

namespace {

using namespace kaos::model::kit;
using kaos::model::Case;
using K = obj::Kind;
using kaos::crucible::Frame;

constexpr uint32_t kCall = KAOS_RIGHT_CALL, kReply = KAOS_RIGHT_REPLY;
constexpr uint64_t kEcall = 0x1000, kAfter = kEcall + 4; // the target's one call
constexpr uint64_t kOut = 0xDEAD;                        // a frame whose thread is in user mode

template <class W> using Bench = Kit<W, Cores>;
template <class W> using Debug = kaos::core::debug::Debug<Platform<W>>;

struct Seen {
	std::array<uint32_t, 2> held; // stops of a thread that is known to have stopped
	uint32_t returned;            // how often the target's call returned
	uint32_t again;               // and how often it was made again
};
Seen g_seen_by;

// ---- The model
// ---------------------------------------------------------------------------------------

Model debugged(const char* name, const Kinds& kinds)
{
	Model m = model(name, kinds);
	for (uint32_t c = 0; c < kCores; c++) {
		m.regions.push_back(words(g_machine.cores[c].kick_pending, 8, "kick_pending"));
		m.regions.push_back(words(thread(c + 1).header, sizeof(obj::ObjectHeader), "thread"));
		const auto orders = reinterpret_cast<uintptr_t>(&thread(c + 1).orders) & ~uintptr_t{7};
		m.regions.push_back(words(*reinterpret_cast<uint64_t*>(orders), 8, "orders"));
		m.regions.push_back(words(
		    reinterpret_cast<sched::WaitRecord*>(g_contexts[c].bytes.data() + 2048)->blocked_ref, 8,
		    "blocked_ref"));
	}
	return m;
}
void goes_on(uint32_t /*core*/, ThreadSlot& t)
{
	const uint32_t i = &t == &thread(1) ? 1 : 2;
	ck::expect(g_seen_by.held[i - 1] == 0, "a stopped thread runs");
	g_machine.runs++;
}
template <class T> void begin()
{
	T::reset();
	thread(1).tflags |= sched::kPinned;
	for (uint32_t i = 1; i <= kCores; i++) {
		(void)T::k().add_ref(thread(i).header); // a debugger's
		// The context they share, which the kit does not count.
		(void)T::k().add_ref(slot(K::sched_context, 1));
		sched::context_of(slot(K::sched_context, 1)).bound_threads++;
	}
	g_machine.goes_on = goes_on;
	g_seen_by = {};
}
// The trap entry's part of a call of the target's.
void ecall()
{
	Frame& f = frame(1);
	f.pc = kAfter;
	f.flags = FLAG_SYSCALL;
}
// Core 0 from here on: the target's `program` each time it is in user mode, until it has no more
// to do; then it computes, and takes what kicks there are.
template <class T, class Fn> void core0(Fn&& program)
{
	bool more = true;
	for (;;) {
		T::S::schedule(0);
		if (g_machine.current[0] != &thread(1)) {
			return;
		}
		more = more && program();
		if (!more && !T::P::idle(0)) {
			return;
		}
	}
}
template <class T> void core0_computes()
{
	core0<T>([] { return false; });
}

template <class T> void stop(uint32_t i)
{
	uint32_t count = 0;
	ck::expect(T::S::stop(thread(i), count) == obj::Status::ok, "a stop's status");
}
template <class T> void resume(uint32_t i)
{
	uint32_t count = 0;
	ck::expect(T::S::resume(thread(i), count) == obj::Status::ok, "a resume's status");
}
bool parked(uint32_t i)
{
	return ck::peek(&sched::wait_record(thread(i)).blocked_ref) >> 56 == uint8_t(K::thread);
}
// As a debugger finds it out: from then on it does not run until it is resumed.
template <class W> bool found_parked(uint32_t i)
{
	const obj::TicketGuard<W> g(&thread(i).lock, obj::kRankObject);
	const bool p = W::load(&sched::wait_record(thread(i)).blocked_ref, Order::relaxed) >> 56 ==
	               uint8_t(K::thread);
	g_seen_by.held[i - 1] += p ? 1 : 0;
	return p;
}
template <class W> void stop_and_resume()
{
	using T = Bench<W>;
	stop<T>(1);
	const bool p = found_parked<W>(1);
	ck::step("look");
	g_seen_by.held[0] -= p ? 1 : 0;
	resume<T>(1);
}

// An endpoint, a handle to receive and one to call.
template <class T> struct Service {
	typename T::Name e;
	uint64_t server = 0, client = 0;
	void make()
	{
		e = T::make(K::endpoint, kReply);
		ipc::endpoint_of(T::at(e)).limit = 4;
		(void)T::k().add_ref(T::at(e));
		server = T::handle(e, kReply);
		client = T::handle(e, kCall);
	}
};
// The target has called and thread 2 has the call: its token. `asleep`: core 0 has let it go.
template <class T> uint64_t taken(const Service<T>& s)
{
	g_setup_core = 1;
	(void)T::enter(2, KAOS_SYS_IPC_RECV, s.server, 1);
	g_setup_core = 0;
	return kaos::crucible::frame_result(frame(2), 4);
}
template <class T> uint32_t reply(uint64_t token, uint64_t tag, uint64_t meta = 0)
{
	(void)T::enter(2, KAOS_SYS_IPC_REPLY, token, tag, meta);
	return uint32_t(kaos::crucible::frame_result(frame(2), 0));
}

// ---- Stops
// -------------------------------------------------------------------------------------------

// A stop meets a thread that computes, or goes to sleep to receive, or sleeps. It parks, and its
// receive will be made again.
template <class W> Result stop_vs_waits()
{
	using T = Bench<W>;
	static Service<T> s;
	Model m = debugged("dbg.stop-vs-waits", {{K::endpoint, 1}});
	m.reset = [] {
		begin<T>();
		s.make();
	};
	m.threads = {[] {
		             core0<T>([] {
			             ck::expect(!g_machine.saved || (frame(1).flags & FLAG_REWOUND) == 0,
						            "a stopped thread's call was made again");
			             ecall();
			             (void)T::enter(1, KAOS_SYS_IPC_RECV, s.server, 0);
			             return true;
		             });
	             },
	             [] { stop<T>(1); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1] || !parked(1)) {
			return "a thread sleeps on, with a stop pending";
		}
		const Frame& f = frame(1);
		const bool rewound = (f.flags & FLAG_REWOUND) != 0;
		if (f.pc != 0 && (!rewound || f.pc != kEcall)) {
			return "a call that is not to be made again";
		}
		return ipc::endpoint_of(T::at(s.e)).recv_count == 0 ? Why{}
		                                                    : Why{"a parked thread's receive"};
	};
	return ck::check(m);
}

// The target's call has been taken; it is answered as a stop comes, and perhaps before the target
// sleeps. It parks with its answer.
template <class W> Result stop_late_reply()
{
	using T = Bench<W>;
	static Service<T> s;
	static uint64_t token;
	Model m = debugged("dbg.stop-late-reply", {{K::endpoint, 1}, {K::reply_token, 1}});
	m.preemption_bound = kFullBound;
	m.reset = [] {
		begin<T>();
		s.make();
		ecall();
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
		token = taken(s);
	};
	m.threads = {core0_computes<T>,
	             [] { ck::expect(reply<T>(token, 7) == KAOS_OK, "a stop ended a call"); },
	             [] { stop<T>(1); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1] || !done[2] || !parked(1)) {
			return "a thread sleeps on, with a stop pending";
		}
		Frame& f = frame(1);
		return f.pc == kAfter && (f.flags & FLAG_REWOUND) == 0 &&
		               kaos::crucible::frame_result(f, 0) == KAOS_OK &&
		               kaos::crucible::frame_result(f, 1) == 7
		           ? Why{}
				   : Why{"a parked thread's answer"};
	};
	return ck::check(m);
}

// Two debuggers stop and resume one thread. While one of them knows it stopped, it does not run.
template <class W> Result two_holders()
{
	using T = Bench<W>;
	Model m = debugged("dbg.two-holders", {});
	m.preemption_bound = kFullBound;
	m.reset = [] { begin<T>(); };
	m.threads = {core0_computes<T>, stop_and_resume<W>, stop_and_resume<W>};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1] || !done[2] || parked(1) || g_machine.current[0] != &thread(1)) {
			return "a thread that nobody stops does not run";
		}
		return thread(1).stop_count == 0 ? Why{} : Why{"a stop was lost"};
	};
	return ck::check(m);
}

// A kill and a stop meet a thread that computes: it ends, parked or not.
template <class W> Result kill_parked()
{
	using T = Bench<W>;
	Model m = debugged("dbg.kill-parked", {{K::sched_context, 1}});
	m.regions.push_back(words(g_reclaim[0].lock, 8, "reclaim"));
	m.preemption_bound = kFullBound;
	m.reset = [] {
		begin<T>();
		thread(1).domain = 0;
	};
	m.threads = {core0_computes<T>, [] { T::S::kill(thread(1), 5); }, [] { stop<T>(1); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return done[1] && done[2] && thread(1).state == sched::State::Exited
		           ? Why{}
				   : Why{"a killed thread stays parked"};
	};
	return ck::check(m);
}

// Two threads stop each other; whoever is outside kills both.
template <class W> Result mutual_stop()
{
	using T = Bench<W>;
	Model m = debugged("dbg.mutual-stop", {{K::sched_context, 1}});
	m.regions.push_back(words(g_reclaim[0].lock, 8, "reclaim"));
	m.regions.push_back(words(g_reclaim[1].lock, 8, "reclaim"));
	m.preemption_bound = kFullBound;
	m.reset = [] {
		begin<T>();
		thread(1).domain = thread(2).domain = 0;
	};
	static constexpr auto core = [](uint32_t c) {
		stop<T>(2 - c);
		do {
			T::S::schedule(c);
		} while (g_machine.current[c] != nullptr && T::P::idle(c));
	};
	m.threads = {[] { core(0); }, [] { core(1); },
	             [] {
		             T::S::kill(thread(1), 5);
		             T::S::kill(thread(2), 5);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return done[2] && thread(1).state == sched::State::Exited &&
		               thread(2).state == sched::State::Exited
		           ? Why{}
				   : Why{"a killed thread stays parked"};
	};
	return ck::check(m);
}

// The target waits for a word to change, and is stopped twice over. It makes its call again after
// each time, and that is the same call.
template <class W> Result rewind_once()
{
	using T = Bench<W>;
	Model m = debugged("dbg.rewind-once", {});
	m.preemption_bound = kFullBound;
	m.reset = [] { begin<T>(); };
	m.threads = {[] {
		             core0<T>([] {
			             Frame& f = frame(1);
			             const bool rewound = (f.flags & FLAG_REWOUND) != 0;
			             ck::expect(f.pc == (f.pc == 0 || rewound ? f.pc & kEcall : kAfter),
						            "a call was rewound twice");
			             if (f.pc == kAfter) {
				             g_seen_by.returned++;
				             return false;
			             }
			             g_seen_by.again += rewound ? 1 : 0;
			             ecall();
			             const uint32_t st = T::Addr::wait(thread(1), domain(1), 0, 0, 0);
			             if (st == wait::kWaits) {
				             T::S::block(0, thread(1));
			             }
			             return st == wait::kWaits;
		             });
	             },
	             stop_and_resume<W>, stop_and_resume<W>};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1] || !done[2] || parked(1)) {
			return "a thread that nobody stops is parked";
		}
		if (g_seen_by.returned != 0 || g_seen_by.again > 2) {
			return "a sleep that nobody ended";
		}
		// Asleep in its call, or on its way there: it stands behind it.
		return frame(1).pc == kAfter && (frame(1).flags & FLAG_REWOUND) == 0
		           ? Why{}
				   : Why{"the call was not made again"};
	};
	return ck::check(m);
}

// ---- Registers (K.59)
// --------------------------------------------------------------------------------

// The target is answered, and runs: from then on its frame is not its registers.
void leaves_its_frame(uint32_t core, ThreadSlot& t)
{
	goes_on(core, t);
	if (&t == &thread(1)) {
		std::ranges::fill(frame(1).x, kOut);
	}
}
template <class W> Result frame_read(const char* name)
{
	using T = Bench<W>;
	static Service<T> s;
	static uint64_t token;
	Model m = debugged(name, {{K::endpoint, 1}, {K::reply_token, 1}});
	m.preemption_bound = kFullBound;
	m.reset = [] {
		begin<T>();
		g_machine.goes_on = leaves_its_frame;
		s.make();
		ecall();
		std::ranges::fill(frame(1).x, 3);
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
		token = taken(s);
	};
	m.threads = {core0_computes<T>,
	             [] { ck::expect(reply<T>(token, 7) == KAOS_OK, "a reply's status"); },
	             [] {
		             kaos_regs r{};
		             typename Debug<W>::Seen seen;
		             const uint32_t st = Debug<W>::regs_get(thread(1), r, seen);
		             ck::observe(st);
		             ck::observe(r.x[9]);
		             ck::observe(r.x[19]);
		             ck::expect(st == KAOS_OK || st == KAOS_BUSY || st == KAOS_NOT_STOPPED,
					            "REGS_GET's status");
		             // Its a1, the call's tag, is the answer's tag once it is answered.
		             ck::expect(st != KAOS_OK || (r.x[19] == 3 && r.x[10] == 1 &&
					                              seen.wait_kind == KAOS_WAIT_COMMITTED),
					            "registers of a thread that has run since");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		return done[1] && done[2] && g_machine.current[0] == &thread(1) ? Why{} : Why{"no answer"};
	};
	return ck::check(m);
}

// The target waits for the answer to its fault, which says where it is to go on, while a debugger
// writes its registers.
template <class W> Result set_fault_wait()
{
	using T = Bench<W>;
	static Service<T> s;
	static uint64_t token;
	static uint32_t set;
	static std::array<uint64_t, 4> went; // pc, sp, a0 and another, as it went on
	Model m = debugged("dbg.set-fault-wait", {{K::endpoint, 1}, {K::reply_token, 1}});
	m.preemption_bound = kFullBound;
	m.reset = [] {
		begin<T>();
		ipc::Faults<typename T::P>::init();
		g_machine.goes_on = [](uint32_t core, ThreadSlot& t) {
			const Frame& f = frame(1);
			went = {f.pc, f.x[1], f.x[9], f.x[19]};
			leaves_its_frame(core, t);
		};
		s.make();
		frame(1).pc = kEcall;
		std::ranges::fill(frame(1).x, 3);
		ck::expect(T::Ipc::kernel_call(0, thread(1), s.e.index, s.e.gen, 0, sched::KCall::Fault, 0,
		                               nullptr, 0) == KAOS_OK,
		           "no fault");
		token = taken(s);
		uint64_t* w = T::P::message_words(2);
		w[0] = w[1] = w[2] = 8;
		set = ~0u;
		went = {};
	};
	m.threads = {core0_computes<T>,
	             [] {
		             ck::expect(reply<T>(token, KAOS_VERDICT_RESUME_AT, 3) == KAOS_OK,
					            "a verdict's status");
	             },
	             [] {
		             kaos_regs r{};
		             r.pc = 9;
		             std::ranges::fill(r.x, 9);
		             typename Debug<W>::Seen seen;
		             set = Debug<W>::regs_set(thread(1), r, seen);
		             ck::observe(set);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[1] || !done[2] || g_machine.runs != 1) {
			return "no verdict";
		}
		// The verdict comes last: a debugger that is late is told so.
		if (went[0] != 8 || went[1] != 8 || went[2] != 8 || went[3] != (set == KAOS_OK ? 9 : 3)) {
			return "a frame that nobody wrote";
		}
		return frame(1).x[19] == kOut ? Why{} : Why{"a write to a thread that runs"};
	};
	return ck::check(m);
}

// ---- The cases
// --------------------------------------------------------------------------------------

using Sound = World<Flaws{}>;
template <sched::SchedFlaws F> using StopFlaw = World<Flaws{.sched = F}>;
template <kaos::core::debug::DebugFlaws F> using DebugFlaw = World<Flaws{.debug = F}>;
using S = sched::SchedFlaws;
using D = kaos::core::debug::DebugFlaws;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"dbg.stop-vs-waits", E::pass, stop_vs_waits<Sound>, nullptr, true},
    {"dbg.stop-vs-waits.flaw.stop-unsettled", E::flaw,
	 stop_vs_waits<StopFlaw<S{.stop_unsettled = true}>>, "sleeps on"},
    {"dbg.stop-late-reply", E::pass, stop_late_reply<Sound>, nullptr, true},
    {"dbg.stop-late-reply.flaw.stop-ends-calls", E::flaw,
	 stop_late_reply<StopFlaw<S{.stop_ends_calls = true}>>, "a parked thread's answer"},
    {"dbg.two-holders", E::pass, two_holders<Sound>, nullptr, true},
    {"dbg.two-holders.flaw.resume-blind", E::flaw, two_holders<StopFlaw<S{.resume_blind = true}>>,
	 "a stopped thread runs"},
    {"dbg.kill-parked", E::pass, kill_parked<Sound>, nullptr, true},
    {"dbg.kill-parked.flaw.leaves-parked", E::flaw,
	 kill_parked<StopFlaw<S{.kill_leaves_parked = true}>>, "stays parked"},
    {"dbg.mutual-stop", E::pass, mutual_stop<Sound>, nullptr, true},
    {"dbg.rewind-once", E::pass, rewind_once<Sound>, nullptr, true},
    {"dbg.rewind-once.flaw.rewind-blind", E::flaw, rewind_once<StopFlaw<S{.rewind_blind = true}>>,
	 "rewound twice"},
    {"dbg.frame-read", E::pass, [] { return frame_read<Sound>("dbg.frame-read"); }, nullptr, true},
    {"dbg.frame-read.flaw.ref-trusted", E::flaw,
	 [] { return frame_read<DebugFlaw<D{.ref_trusted = true}>>("dbg.frame-read"); },
	 "has run since"},
    {"ipc.k59-read", E::pass, [] { return frame_read<Sound>("ipc.k59-read"); }, nullptr, true},
    {"ipc.k59-read.flaw.frame-unlocked", E::flaw,
	 [] { return frame_read<DebugFlaw<D{.frame_unlocked = true}>>("ipc.k59-read"); },
	 "has run since"},
    {"dbg.set-fault-wait", E::pass, set_fault_wait<Sound>, nullptr, true},
    {"dbg.set-fault-wait.flaw.frame-unlocked", E::flaw,
	 set_fault_wait<DebugFlaw<D{.frame_unlocked = true}>>, "a frame that nobody wrote"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("dbg: an exception ended the run\n", stderr);
		return 2;
	}
}
