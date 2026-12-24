// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.2 §8.2's models: the call path as the kernel has it, on its object kernel and one handle
// table; with them LLD-02.3's O-9 and LLD-02.8's `obj.badge-last-close`. `ipc.wake-before-block`
// and LLD-02.8's `wait.deadline-vs-wake` run on the kernel's own scheduler. The kit is
// wait/kit.hpp's.
#include "../wait/kit.hpp"

namespace {

using namespace kaos::model::kit;
using kaos::model::Case;
using K = obj::Kind;

constexpr uint32_t kCall = KAOS_RIGHT_CALL, kReply = KAOS_RIGHT_REPLY, kGrant = KAOS_RIGHT_GRANT;
constexpr uint64_t kLater = 5000; // a deadline

// `words` words, the last `caps` of them capabilities.
constexpr uint64_t message(uint32_t words, uint32_t caps)
{
	return words | uint64_t{caps} << 8;
}

uint64_t* page(uint32_t thread)
{
	return reinterpret_cast<uint64_t*>(g_messages[thread - 1].bytes.data());
}
// The word a queue's lock and a killer or a timer both look at.
void blocked_ref_of(Model& m, uint32_t t)
{
	m.regions.push_back(words(
	    reinterpret_cast<sched::WaitRecord*>(g_contexts[t - 1].bytes.data() + 2048)->blocked_ref, 8,
	    "blocked_ref"));
}
void orders_of(Model& m, uint32_t t)
{
	const auto at = reinterpret_cast<uintptr_t>(&thread(t).orders) & ~uintptr_t{7};
	m.regions.push_back(words(*reinterpret_cast<uint64_t*>(at), 8, "orders"));
}

// An endpoint with a handle for its server and one for its clients.
template <class T> struct Served {
	typename T::Name e;
	uint64_t server = 0, client = 0;

	void make(uint32_t limit = 4)
	{
		e = T::make(K::endpoint, kReply);
		at().limit = limit;
		(void)T::k().add_ref(T::at(e)); // the client handle's
		server = T::handle(e, kReply);
		client = T::handle(e, kCall | kGrant);
	}
	ipc::EndpointSlot& at() const { return ipc::endpoint_of(T::at(e)); }
};
template <class T> uint32_t refs(const typename T::Name& n)
{
	return uint32_t(ck::peek(&T::at(n).refs));
}

// ---- Calls (LLD-02.2 §8.2)
// --------------------------------------------------------------------------

// The caller's first call has a deadline and its second has none. The server answers one call.
template <class W> Result take_vs_expire()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint64_t first;
	Model m = model("ipc.take-vs-expire", {{K::endpoint, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	m.reset = [] {
		T::reset();
		s.make();
		first = ~0ull;
	};
	m.threads = {[] {
		             first = T::ipc(KAOS_SYS_IPC_CALL, s.client, 1, 0, kLater);
		             ck::expect(first == KAOS_TIMED_OUT || (first == KAOS_OK && T::answer(1) == 11),
					            "a call ended as neither taken nor late");
		             const uint64_t second = T::ipc(KAOS_SYS_IPC_CALL, s.client, 2, 0, 0);
		             ck::expect(second == KAOS_OK && T::answer(1) == 12,
					            "an expiry ended a call without a deadline");
	             },
	             [] {
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK, "no call");
		             const uint64_t tag = T::answer(1), token = T::answer(4);
		             ck::expect(T::ipc(KAOS_SYS_IPC_REPLY, token, tag + 10, 0) == KAOS_OK,
					            "a taken call was over");
	             },
	             [] {
		             ck::kernel_wait_above(int(kSaid), 0);
		             T::S::expire(thread(1));
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (!done[1]) {
			return "stranded: a server with a call";
		}
		if (done[0] != (first == KAOS_TIMED_OUT) || s.at().queued != (done[0] ? 0 : 1)) {
			return "a call without an outcome, or with two";
		}
		return wakes(c);
	};
	return ck::check(m);
}

// A BOUNDED call that is taken: its deadline against the reply, which has a capability. The caller
// then makes a call without one.
template <class W> Result bounded()
{
	using T = Kit<W>;
	static Served<T> s;
	static typename T::Name given;
	static uint64_t token, first, reply;
	Model m = model("ipc.bounded", {{K::signal, 1}, {K::endpoint, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	m.reset = [] {
		T::reset();
		s.make();
		given = T::make(K::signal);
		page(2)[0] = T::handle(given, kGrant);
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1, KAOS_META_BOUNDED, kLater);
		(void)T::enter(2, KAOS_SYS_IPC_RECV, s.server, 0);
		token = kaos::crucible::frame_result(frame(2), 4);
		first = reply = ~0ull;
	};
	m.threads = {[] {
		             T::sleep();
		             first = T::answer(0);
		             ck::expect(T::ipc(KAOS_SYS_IPC_CALL, s.client, 2, 0, 0) == KAOS_OK &&
					                T::answer(1) == 12,
					            "an expiry ended a call without a deadline");
	             },
	             [] {
		             reply = T::ipc(KAOS_SYS_IPC_REPLY, token, 7, message(1, 1));
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK &&
					                T::answer(1) == 2,
					            "a wrong call");
		             ck::expect(T::ipc(KAOS_SYS_IPC_REPLY, T::answer(4), 12, 0) == KAOS_OK,
					            "a call without a deadline was over");
	             },
	             [] { T::S::expire(thread(1)); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		if (first == KAOS_TIMED_OUT ? reply != KAOS_REVOKED
		                            : first != KAOS_OK || reply != KAOS_OK) {
			return "an answered call timed out, or neither";
		}
		return refs<T>(given) == (reply == KAOS_OK ? 2u : 1u)
		           ? Why{}
				   : Why{"a capability's reference was lost"};
	};
	return ck::check(m);
}

// A caller is killed while a server takes its call: it is on one queue or the other, or on none
// and the killer's.
template <class W> Result take_vs_kill()
{
	using T = Kit<W>;
	static Served<T> s;
	Model m = model("ipc.take-vs-kill", {{K::endpoint, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	orders_of(m, 1);
	m.reset = [] {
		T::reset();
		s.make();
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
	};
	m.threads = {[] {
		             T::sleep();
		             T::Ipc::thread_end(thread(1));
	             },
	             [] { (void)T::ipc(KAOS_SYS_IPC_RECV, s.server, 0); },
	             [] { (void)T::S::kill(thread(1)); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (!done[0] || !done[2]) {
			return "stranded: a killed thread sleeps for ever";
		}
		return s.at().queued == 0 ? wakes(c) : Why{"a dead thread's call"};
	};
	return ck::check(m);
}

// A reply with two capabilities, and the end of who waits for it.
template <class W> Result reply_vs_kill()
{
	using T = Kit<W>;
	static Served<T> s;
	static std::array<typename T::Name, 2> given;
	static uint64_t token, status;
	static bool ended;
	Model m = model("ipc.reply-vs-kill", {{K::signal, 2}, {K::endpoint, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	orders_of(m, 1);
	m.reset = [] {
		T::reset();
		s.make();
		for (uint32_t i = 0; i < given.size(); i++) {
			given[i] = T::make(K::signal);
			page(2)[i] = T::handle(given[i], kGrant);
		}
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
		(void)T::enter(2, KAOS_SYS_IPC_RECV, s.server, 0);
		token = kaos::crucible::frame_result(frame(2), 4);
		status = ~0ull;
		ended = false;
	};
	m.threads = {[] { T::sleep(); },
	             [] { status = T::ipc(KAOS_SYS_IPC_REPLY, token, 7, message(2, 2)); },
	             [] {
		             ended = T::S::kill(thread(1));
		             if (ended) {
			             T::Ipc::thread_end(thread(1));
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		if (status != (ended ? KAOS_REVOKED : KAOS_OK)) {
			return "a reply's status";
		}
		for (const auto& g : given) {
			if (refs<T>(g) != (ended ? 1u : 2u)) {
				return "a capability's reference was lost";
			}
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// The caller's next call is taken by whoever answered its first.
template <class W> Result token_unanswered()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint64_t token, reply, first;
	Model m = model("ipc.token-unanswered", {{K::endpoint, 1}, {K::reply_token, 1}});
	m.reset = [] {
		T::reset();
		s.make();
		(void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
		(void)T::enter(2, KAOS_SYS_IPC_RECV, s.server, 0);
		token = kaos::crucible::frame_result(frame(2), 4);
		reply = first = ~0ull;
	};
	m.threads = {[] {
		             T::sleep();
		             first = T::answer(0);
		             (void)T::ipc(KAOS_SYS_IPC_CALL, s.client, 2, 0, 0);
		             ck::expect(false, "a call nobody answered or closed is over");
	             },
	             [] {
		             reply = T::ipc(KAOS_SYS_IPC_REPLY, token, 7, 0);
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK &&
					                T::answer(1) == 2,
					            "a wrong call");
	             },
	             [] { (void)T::k().cap_close(T::table(), token, false); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (!done[1] || !done[2]) {
			return "stranded: a call was not taken";
		}
		if (first != (reply == KAOS_OK ? KAOS_OK : KAOS_CANCELED)) {
			return "an answered call was canceled, or neither";
		}
		return wakes(c);
	};
	return ck::check(m);
}

template <class W> Result dead_enqueue()
{
	using T = Kit<W>;
	static Served<T> s;
	Model m = model("ipc.dead-enqueue", {{K::endpoint, 1}, {K::reply_token, 1}});
	m.regions.push_back(words(g_reclaim[0].lock, 8, "reclaim"));
	m.regions.push_back(words(g_reclaim[1].lock, 8, "reclaim"));
	m.reset = [] {
		T::reset();
		s.make();
	};
	m.threads = {[] {
		             ck::expect(T::ipc(KAOS_SYS_IPC_CALL, s.client, 1, 0, 0) == KAOS_REVOKED,
					            "a dead endpoint's status");
		             T::close(s.client);
	             },
	             [] { T::close(s.server); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return T::slots_out(K::endpoint) == 0 ? Why{} : Why{"an endpoint was lost"};
	};
	return ck::check(m);
}

template <class W> Result limit_bypass()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint32_t asked;
	Model m = model("ipc.limit-bypass", {{K::endpoint, 1}, {K::reply_token, 3}});
	m.reset = [] {
		T::reset();
		s.make(1);
		asked = ~0u;
	};
	const auto caller = [] {
		ck::expect(T::ipc(KAOS_SYS_IPC_CALL, s.client, 1, 0, 0) == KAOS_BUSY, "a call's status");
	};
	m.threads = {caller, caller, [] {
		             asked = T::Ipc::kernel_call(2, thread(3), s.e.index, s.e.gen, 0,
					                             sched::KCall::Page, 5, nullptr, 0);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (asked != KAOS_OK || s.at().kqueued != 1) {
			return "the kernel's call was refused";
		}
		return done[0] != done[1] && s.at().queued == 1 ? Why{} : Why{"the limit did not hold"};
	};
	return ck::check(m);
}

// Two holders of one session let it go. Whoever is last then calls: the notice is there first. A
// third handle, without the right to call, does not keep the session.
template <class W> Result badge_gone(const char* name)
{
	using T = Kit<W>;
	static Served<T> s;
	static std::array<uint64_t, 3> holders;
	static uint32_t closed;
	Model m = model(name, {{K::endpoint, 1}, {K::badge, 1}, {K::reply_token, 1}});
	m.regions.push_back(words(g_reclaim[2].lock, 8, "reclaim"));
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s.make();
		{
			typename T::Pinned p;
			if (!T::pin(s.e, p) || T::Ipc::badge_mint(0, p, 77, kCall | kGrant, T::table(),
			                                          holders[0]) != obj::Status::ok) {
				std::abort();
			}
		}
		holders[1] = T::copy(holders[0], kCall);
		holders[2] = T::copy(holders[0], kGrant);
		closed = 0;
	};
	static constexpr auto let_go = [](uint64_t h) {
		T::close(h);
		ck::observe(++closed);
		if (closed == 2) {
			(void)T::ipc(KAOS_SYS_IPC_CALL, s.client, 9, 0, 0);
		}
	};
	m.threads = {[] { let_go(holders[0]); }, [] { let_go(holders[1]); },
	             [] {
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK &&
					                T::answer(1) == KAOS_KMSG_BADGE_GONE &&
					                T::answer(2) == KAOS_META_KERNEL && T::answer(3) == 77,
					            "a call before the session's end");
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK &&
					                T::answer(1) == 9 && T::answer(2) == 0,
					            "a session's end told twice");
		             T::close(holders[2]);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (!done[2]) {
			return "stranded: a session's end was not told";
		}
		if (done[0] == done[1]) {
			return "a caller's end";
		}
		if (s.at().sessions != 0 || s.at().notices != 0 || T::slots_out(K::badge) != 0) {
			return "a session was lost";
		}
		return wakes(c);
	};
	return ck::check(m);
}

// ---- badge_revoke (§4.18) ----------------------------------------------------------------

template <class T> uint64_t mint(const Served<T>& s, uint64_t value)
{
	typename T::Pinned p;
	uint64_t h = 0;
	if (!T::pin(s.e, p) ||
	    T::Ipc::badge_mint(self(), p, value, kCall | kGrant, T::table(), h) != obj::Status::ok) {
		std::abort();
	}
	return h;
}
template <class T> void revoke(const Served<T>& s, uint64_t value)
{
	uint64_t cursor = 0, failed = 0;
	for (;;) {
		typename T::Pinned p;
		if (!T::pin(s.e, p) || T::Ipc::badge_revoke(p, value, cursor, failed)) {
			break;
		}
	}
	T::reap();
}

// A call through a session that is revoked: refused, or ended in the queue, or gone before.
template <class W> Result revoke_vs_call()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint64_t h;
	Model m = model("ipc.revoke-vs-call", {{K::endpoint, 1}, {K::badge, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	m.reset = [] {
		T::reset();
		s.make();
		h = mint<T>(s, 77);
	};
	m.threads = {[] {
		             ck::expect(T::ipc(KAOS_SYS_IPC_CALL, h, 1, 0, 0) == KAOS_REVOKED,
					            "a revoked session's status");
		             T::close(h);
	             },
	             [] {
		             revoke<T>(s, 77);
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 1) == KAOS_WOULD_BLOCK,
					            "a revoked session's call or end");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return s.at().sessions == 0 && s.at().queued == 0 && s.at().badges_head == 0 &&
		               T::slots_out(K::badge) == 0
		           ? Why{}
				   : Why{"a session was lost"};
	};
	return ck::check(m);
}

// The end of a session against its revocation: told, or not, and never both ended and told.
template <class W> Result revoke_vs_close()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint64_t h;
	Model m = model("ipc.revoke-vs-close", {{K::endpoint, 1}, {K::badge, 1}});
	m.reset = [] {
		T::reset();
		s.make();
		h = mint<T>(s, 77);
	};
	m.threads = {[] { T::close(h); }, [] { revoke<T>(s, 77); }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return s.at().sessions == s.at().notices && T::slots_out(K::badge) == s.at().notices
		           ? Why{}
				   : Why{"a session ended and was told"};
	};
	return ck::check(m);
}

// Two revocations at once, and a badge between theirs that ends by itself.
template <class W> Result revoke_walks()
{
	using T = Kit<W>;
	static Served<T> s;
	static std::array<uint64_t, 3> h;
	Model m = model("ipc.revoke-walks", {{K::endpoint, 1}, {K::badge, 3}, {K::reply_token, 1}});
	m.preemption_bound = 2;
	m.reset = [] {
		T::reset();
		s.make();
		h = {mint<T>(s, 77), mint<T>(s, 79), mint<T>(s, 78)}; // the last is the list's first
	};
	m.threads = {[] { revoke<T>(s, 77); }, [] { revoke<T>(s, 78); },
	             [] {
		             T::close(h[1]);
		             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 1) == KAOS_OK &&
					                T::answer(3) == 79,
					            "a session's end");
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		if (s.at().sessions != 0) {
			return "a session outlived its revocation";
		}
		return s.at().walk_at == 0 ? Why{} : Why{"a walk went on"};
	};
	return ck::check(m);
}

template <class W> Result fifo()
{
	using T = Kit<W>;
	static Served<T> s;
	static std::array<uint32_t, 3> got;
	Model m = model("ipc.fifo", {{K::endpoint, 1}, {K::reply_token, 3}});
	m.preemption_bound = 2; // four threads: 2.7 million states at that
	m.reset = [] {
		T::reset();
		s.make();
		got = {};
	};
	const auto caller = [] { (void)T::ipc(KAOS_SYS_IPC_CALL, s.client, self() + 1, 0, 0); };
	m.threads = {caller, caller, caller, [] {
		             for (uint32_t& g : got) {
			             ck::expect(T::ipc(KAOS_SYS_IPC_RECV, s.server, 0) == KAOS_OK, "no call");
			             g = uint32_t(T::answer(1));
		             }
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (!done[3]) {
			return "stranded: a call was not taken";
		}
		uint32_t at = 0; // a call given to a waiting receiver was on no queue
		for (uint32_t i = 0; i < g_sleepers.joins; i++) {
			const uint32_t t = g_sleepers.joined[i];
			if (t == 4) {
				continue;
			}
			while (at < got.size() && got[at] != t) {
				at++;
			}
			if (at++ >= got.size()) {
				return "calls taken out of their order";
			}
		}
		return std::nullopt;
	};
	return ck::check(m);
}

// ---- The endpoint cycle (LLD-02.3 §8.2)
// -------------------------------------------------------------

// A call that carries a handle to its own endpoint waits there, and another is made. The server
// gives up one REPLY and closes the other.
template <class W> Result endpoint_cycle()
{
	using T = Kit<W>;
	static Served<T> s;
	static uint64_t second, kept;
	Model m = model("obj.o9", {{K::endpoint, 1}, {K::reply_token, 3}});
	for (uint32_t i = 0; i < 3; i++) {
		m.regions.push_back(words(g_reclaim[i].lock, 8, "reclaim"));
	}
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s.make();
		second = T::copy(s.client, kCall | kGrant);
		(void)T::k().install(T::table(), T::at(s.e), s.e.gen, kReply | kCall, true, kept);
		page(2)[0] = s.client;
		page(3)[0] = second;
		(void)T::enter(3, KAOS_SYS_IPC_CALL, second, 1, message(1, 1));
	};
	m.threads = {[] {
		             ck::expect(T::k().cap_attenuate(T::table(), kept, kCall) == obj::Status::ok,
					            "no attenuate");
		             T::close(s.server);
		             T::close(kept);
	             },
	             [] {
		             ck::expect(T::ipc(KAOS_SYS_IPC_CALL, s.client, 1, message(1, 1), 0) ==
					                KAOS_REVOKED,
					            "a dead endpoint's status");
		             T::close(s.client);
	             },
	             [] {
		             T::sleep();
		             ck::expect(T::answer(0) == KAOS_REVOKED, "a dead endpoint's status");
		             T::close(second);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t> c) -> Why {
		if (Why y = settled(done, c)) {
			return y;
		}
		return T::slots_out(K::endpoint) == 0 ? Why{} : Why{"an endpoint was lost"};
	};
	return ck::check(m);
}

// ---- On the scheduler: a model thread is a core
// ------------------------------------------------------

Model cores(const char* name, const Kinds& kinds)
{
	Model m = model(name, kinds);
	for (uint32_t c = 0; c < kCores; c++) {
		m.regions.push_back(words(g_machine.cores[c].kick_pending, 8, "kick_pending"));
		m.regions.push_back(words(thread(c + 1).header, sizeof(obj::ObjectHeader), "thread"));
	}
	return m;
}
// Thread 1's one wait ended, once.
Why went_on(std::span<const bool> done)
{
	if (Why y = unfinished(done)) {
		return y;
	}
	const sched::ThreadSlot* t = &thread(1);
	if (g_machine.runs != 1 || (g_machine.current[0] == t) == (g_machine.current[1] == t)) {
		return "the thread did not go on once, on one core";
	}
	return ck::peek(&sched::wait_record(thread(1)).blocked_ref) == 0
	           ? Why{}
			   : Why{"a thread that runs is on a queue"};
}

// The server answers from core 1 while core 0 still puts the caller to sleep.
template <class W> Result wake_before_block()
{
	using T = Kit<W, Cores>;
	static Served<T> s;
	Model m = cores("ipc.wake-before-block", {{K::endpoint, 1}, {K::reply_token, 1}});
	blocked_ref_of(m, 1);
	m.preemption_bound = kFullBound;
	m.reset = [] {
		T::reset();
		s.make();
		g_setup_core = 1;
		(void)T::enter(2, KAOS_SYS_IPC_RECV, s.server, 0);
		T::S::schedule(1);
		g_setup_core = 0;
	};
	m.threads = {[] {
		             (void)T::enter(1, KAOS_SYS_IPC_CALL, s.client, 1);
		             T::S::schedule(0);
	             },
	             [] {
		             T::S::schedule(1);
		             ck::expect(g_machine.current[1] == &thread(2), "no server");
		             (void)T::enter(2, KAOS_SYS_IPC_REPLY_RECV,
					                kaos::crucible::frame_result(frame(2), 4), 7, 0, s.server);
		             T::S::schedule(1);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = went_on(done)) {
			return y;
		}
		const auto r = [](unsigned i) { return kaos::crucible::frame_result(frame(1), i); };
		return r(0) == KAOS_OK && r(1) == 7 ? Why{} : Why{"a wrong answer"};
	};
	return ck::check(m);
}

// Thread 1 sleeps on core 0 with a deadline that has passed; core 1 raises its signal.
template <class W> Result deadline_vs_wake()
{
	using T = Kit<W, Cores>;
	static typename T::Name s;
	Model m = cores("wait.deadline-vs-wake", {{K::signal, 1}});
	blocked_ref_of(m, 1);
	m.reset = [] {
		T::reset();
		s = T::make(K::signal);
		{
			typename T::Pinned p;
			uint64_t bits = 0;
			if (!T::pin(s, p) ||
			    T::Wait::signal_wait(thread(1), p, 1, kLater, bits) != wait::kWaits) {
				std::abort();
			}
		}
		T::S::block(0, thread(1));
		T::S::schedule(0);
		g_now = 2 * kLater;
	};
	m.threads = {[] {
		             T::S::on_timer(0);
		             T::S::schedule(0);
	             },
	             [] {
		             T::raise(s, 1);
		             T::S::schedule(1);
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = went_on(done)) {
			return y;
		}
		const uint64_t status = kaos::crucible::frame_result(frame(1), 0);
		const wait::SignalSlot& slot = T::sig(s);
		if (slot.wq_head != 0 || slot.nwaiters != 0) {
			return "a signal's waiter that waits no more";
		}
		return status == (slot.bits == 0 ? KAOS_OK : KAOS_TIMED_OUT) ? Why{}
		                                                             : Why{"a wait's status"};
	};
	return ck::check(m);
}

// ---- The cases
// --------------------------------------------------------------------------------------

using Sound = World<Flaws{}>;
using I = ipc::IpcFlaws;
template <I F> using IpcFlaw = World<Flaws{.ipc = F}>;
template <obj::LifeFlaws F> using LifeFlaw = World<Flaws{.life = F}>;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"ipc.take-vs-expire", E::pass, take_vs_expire<Sound>, nullptr, true},
    {"ipc.take-vs-expire.flaw.expire-unchecked", E::flaw,
	 take_vs_expire<IpcFlaw<I{.expire_unchecked = true}>>, "without a deadline"},
    {"ipc.take-vs-expire.flaw.serial-kept", E::flaw,
	 take_vs_expire<World<Flaws{.serial_kept = true}>>, "without a deadline"},
    {"ipc.bounded", E::pass, bounded<Sound>, nullptr, true},
    {"ipc.bounded.flaw.expire-unchecked", E::flaw, bounded<IpcFlaw<I{.expire_unchecked = true}>>,
	 "without a deadline"},
    {"ipc.take-vs-kill", E::pass, take_vs_kill<Sound>, nullptr, true},
    {"ipc.take-vs-kill.flaw.kill-unchecked", E::flaw,
	 take_vs_kill<IpcFlaw<I{.kill_unchecked = true}>>, "stranded"},
    {"ipc.reply-vs-kill", E::pass, reply_vs_kill<Sound>, nullptr, true},
    {"ipc.reply-vs-kill.flaw.revoked-keeps-caps", E::flaw,
	 reply_vs_kill<IpcFlaw<I{.revoked_keeps_caps = true}>>, "reference was lost"},
    {"ipc.token-unanswered", E::pass, token_unanswered<Sound>, nullptr, true},
    {"ipc.token-unanswered.flaw.token-unchecked", E::flaw,
	 token_unanswered<IpcFlaw<I{.token_unchecked = true}>>, "nobody answered or closed"},
    {"ipc.dead-enqueue", E::pass, dead_enqueue<Sound>, nullptr, true},
    {"ipc.dead-enqueue.flaw.dead-unchecked", E::flaw,
	 dead_enqueue<IpcFlaw<I{.dead_unchecked = true}>>, "queued on a dead endpoint"},
    {"ipc.limit-bypass", E::pass, limit_bypass<Sound>, nullptr, true},
    {"ipc.limit-bypass.flaw.kernel-limited", E::flaw,
	 limit_bypass<IpcFlaw<I{.kernel_limited = true}>>, "the kernel's call was refused"},
    {"ipc.badge-notice", E::pass, [] { return badge_gone<Sound>("ipc.badge-notice"); }, nullptr,
	 true},
    {"ipc.badge-notice.flaw.on-refs", E::flaw,
	 [] { return badge_gone<IpcFlaw<I{.notice_on_refs = true}>>("ipc.badge-notice"); },
	 "before the session's end"},
    {"ipc.badge-notice.flaw.session-early", E::flaw,
	 [] { return badge_gone<IpcFlaw<I{.session_early = true}>>("ipc.badge-notice"); },
	 "e.notices <= e.sessions"},
    {"obj.badge-last-close", E::pass, [] { return badge_gone<Sound>("obj.badge-last-close"); },
	 nullptr, true},
    {"obj.badge-last-close.flaw.read-apart", E::flaw,
	 [] {
	     return badge_gone<LifeFlaw<obj::LifeFlaws{.side_read_apart = true}>>(
	         "obj.badge-last-close");
     },
	 "e.notices <= e.sessions"},
    {"ipc.revoke-vs-call", E::pass, revoke_vs_call<Sound>, nullptr, true},
    {"ipc.revoke-vs-call.flaw.revoke-passes", E::flaw,
	 revoke_vs_call<IpcFlaw<I{.revoke_passes = true}>>, "a revoked session's"},
    {"ipc.revoke-vs-close", E::pass, revoke_vs_close<Sound>, nullptr, true},
    {"ipc.revoke-vs-close.flaw.revoke-unmarked", E::flaw,
	 revoke_vs_close<IpcFlaw<I{.revoke_unmarked = true}>>, "ended and was told"},
    {"ipc.revoke-walks", E::pass, revoke_walks<Sound>, nullptr, true},
    {"ipc.revoke-walks.flaw.walk-stays", E::flaw, revoke_walks<IpcFlaw<I{.walk_stays = true}>>,
	 "kBadgeLinked"},
    {"ipc.fifo", E::pass, fifo<Sound>, nullptr, true},
    {"ipc.fifo.flaw.lifo", E::flaw, fifo<IpcFlaw<I{.lifo_callers = true}>>, "out of their order"},
    {"ipc.wake-before-block", E::pass, wake_before_block<Sound>, nullptr, true},
    {"ipc.wake-before-block.flaw.ignore-on-core", E::flaw,
	 wake_before_block<World<Flaws{.sched = {.ignore_on_core = true}}>>,
	 "before its core had saved it"},
    {"wait.deadline-vs-wake", E::pass, deadline_vs_wake<Sound>, nullptr, true},
    {"wait.deadline-vs-wake.flaw.expire-unlocked", E::flaw,
	 deadline_vs_wake<World<Flaws{.wait = {.expire_unlocked = true}}>>, "i != kNull"},
    {"obj.o9", E::pass, endpoint_cycle<Sound>, nullptr, true},
    {"obj.o9.flaw.side-kept", E::flaw,
	 endpoint_cycle<LifeFlaw<obj::LifeFlaws{.side_kept_on_attenuate = true}>>, "stranded"},
    {"obj.o9.flaw.ends-on-refs", E::flaw, endpoint_cycle<IpcFlaw<I{.ends_on_refs = true}>>,
	 "stranded"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("ipc: an exception ended the run\n", stderr);
		return 2;
	}
}
