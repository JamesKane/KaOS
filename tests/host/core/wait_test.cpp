// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Signals and wait sets on Crucible-Host (LLD-02.9 §8.1), on ipc_test's rig: threads in domains of
// their own, one call at a time. Every case ends with every slot and frame back.
#include "ipc_rig.hpp"

namespace {

constexpr uint64_t kEvents = 0x40000, kReadOnly = 0x50000, kUnmapped = 0x60000;
constexpr uint64_t kWaiting = 999; // Rig::run's: the call has no answer yet
constexpr uint32_t kSignalAll = kAll | KAOS_RIGHT_RAISE | KAOS_RIGHT_WAIT;
constexpr uint32_t kSetAll = kAll | KAOS_RIGHT_WATCH | KAOS_RIGHT_WAIT;

UserStep raise(uint64_t s, uint64_t bits)
{
	return user_call(KAOS_SYS_SIGNAL_RAISE, s, bits);
}
UserStep sleep_on(uint64_t s, uint64_t mask, uint64_t deadline = 0)
{
	return user_call(KAOS_SYS_SIGNAL_WAIT, s, mask, deadline);
}
UserStep watch(uint64_t set, uint64_t src, uint64_t mask, uint64_t cookie = 0)
{
	return user_call(KAOS_SYS_WAITSET_WATCH, set, src, mask, cookie);
}
UserStep gather(uint64_t set, uint64_t max = 8, uint64_t deadline = 0, uint64_t to = kEvents)
{
	return user_call(KAOS_SYS_WAITSET_WAIT, set, to, max, deadline);
}

struct WaitRig : Rig {
	using Rig::Rig;
	std::map<DomainSlot*, const kaos_wait_event*> events;

	Party& thread(DomainSlot* in = nullptr)
	{
		Party& p = party(in);
		if (!events.contains(p.d)) {
			m.on_core(0, [&] {
				events[p.d] = reinterpret_cast<const kaos_wait_event*>(
				    m.phys(k.map_page(*p.d, kEvents, sv::ProtR | sv::ProtW) << 12, 4096));
				(void)k.map_page(*p.d, kReadOnly, sv::ProtR);
			});
		}
		return p;
	}
	uint64_t signal(Party& p, uint64_t bits = 0)
	{
		return run(p, user_call(KAOS_SYS_SIGNAL_CREATE, 0, bits)).r1;
	}
	uint64_t set(Party& p) { return run(p, user_call(KAOS_SYS_WAITSET_CREATE)).r1; }
	obj::ObjectHeader& object(Party& p, uint64_t h) { return *named(h, &p.d->table); }
	core::wait::SignalSlot& sig(Party& p, uint64_t h)
	{
		return core::wait::signal_of(object(p, h));
	}
	core::wait::WaitSetSlot& ws(Party& p, uint64_t h) { return core::wait::set_of(object(p, h)); }
	uint64_t past(uint64_t ns) { return HostKernel::P::now_ns() + ns; }
	void until(uint64_t ns)
	{
		(void)m.run_until([&] { return HostKernel::P::now_ns() > ns; }, 100'000);
		settle();
	}
};

} // namespace

// §6's rows for both, and what each creates.
KAOS_HOST_TEST(wait, refusals, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d);
	const uint64_t s = r.signal(p, 5), w = r.set(p), e = r.endpoint(p), mem = r.memory(p);
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want && (a.r1 | a.r2 | a.r3 | a.r4) == 0, what);
	};
	const Answer i = r.run(p, user_call(KAOS_SYS_CAP_INFO, s));
	CHECK(i.status == KAOS_OK && i.r1 == KAOS_KIND_SIGNAL && i.r2 == kSignalAll);
	const Answer j = r.run(p, user_call(KAOS_SYS_CAP_INFO, w));
	CHECK(j.status == KAOS_OK && j.r1 == KAOS_KIND_WAIT_SET && j.r2 == kSetAll);
	is(user_call(KAOS_SYS_SIGNAL_CREATE, KAOS_SIGNAL_TIMELINE), KAOS_UNSUPPORTED, "a timeline");
	is(user_call(KAOS_SYS_SIGNAL_CREATE, 2), KAOS_INVALID, "a flag that is none");
	is(raise(0, 1), KAOS_BAD_HANDLE, "no signal");
	is(raise(w, 1), KAOS_BAD_HANDLE, "a raise of a set");
	is(raise(s, 0), KAOS_INVALID, "no bits");
	is(sleep_on(s, 0), KAOS_INVALID, "no mask");
	is(sleep_on(s, 2, 1), KAOS_WOULD_BLOCK, "a poll");
	is(sleep_on(s, 2, 2), KAOS_TIMED_OUT, "a deadline that has passed");
	const Answer five = r.run(p, sleep_on(s, 7, 1)), none = r.run(p, sleep_on(s, 7, 1));
	CHECK(five.status == KAOS_OK && five.r1 == 5 && none.status == KAOS_WOULD_BLOCK);
	const uint64_t weak = r.give(p, r.object(p, s), KAOS_RIGHT_INSPECT);
	const uint64_t weak_w = r.give(p, r.object(p, w), KAOS_RIGHT_INSPECT);
	is(raise(weak, 1), KAOS_NO_RIGHTS, "a raise without the right");
	is(sleep_on(weak, 1), KAOS_NO_RIGHTS, "a wait without the right");
	is(gather(weak_w), KAOS_NO_RIGHTS, "a set's wait without the right");
	is(watch(weak_w, s, 1), KAOS_NO_RIGHTS, "a watch without the set's right");
	is(watch(w, weak, 1), KAOS_NO_RIGHTS, "a watch without the source's right");
	is(watch(w, mem, 1), KAOS_BAD_HANDLE, "a memory is no source");
	is(watch(w, w, 1), KAOS_BAD_HANDLE, "nor is a set");
	is(watch(w, 0, 1), KAOS_BAD_HANDLE, "nor is nothing");
	is(watch(w, s, 0), KAOS_INVALID, "an unwatch of what is not watched");
	is(gather(w, 0, 1), KAOS_INVALID, "room for nothing");
	is(gather(w, 9, 1), KAOS_INVALID, "room for nine");
	is(gather(w, 8, 1, kEvents + 4), KAOS_BAD_ADDRESS, "a crooked buffer");
	is(gather(w, 8, 1, ~7ull), KAOS_BAD_ADDRESS, "a buffer past the end");
	is(gather(w, 8, 1, 0), KAOS_BAD_ADDRESS, "a buffer at nothing");
	is(gather(w, 8, 1), KAOS_WOULD_BLOCK, "a poll of a set");
	is(gather(w, 8, 2), KAOS_TIMED_OUT, "a set's deadline that has passed");
	CHECK(r.run(q, gather(w)).status == kWaiting);
	is(gather(w), KAOS_BUSY, "a second waiter");
	is(watch(w, e, KAOS_WS_READABLE), KAOS_OK, "an endpoint is a source");
	is(watch(w, r.give(p, p.d->header, kAll), KAOS_WS_ENDED), KAOS_OK, "and a domain is");
	is(watch(w, e, 0), KAOS_OK, "an unwatch");
	is(close(s), KAOS_OK, "a close");
	is(raise(s, 1), KAOS_REVOKED, "a raise of nothing");
	CHECK(r.all_back());
}

// One raise is taken once, in the order of the waiters; what nobody takes stays; every watcher
// gets all of it.
KAOS_HOST_TEST(wait, raises, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party& p = r.thread();
	Party* t[4];
	for (Party*& q : t) {
		q = &r.thread(p.d);
	}
	const uint64_t s = r.signal(p), w = r.set(p);
	core::wait::SignalSlot& slot = r.sig(p, s);
	CHECK(r.run(p, watch(w, s, 0xF, 42)).status == KAOS_OK);
	const uint64_t masks[4] = {1, 1, 6, 4};
	for (int i = 0; i < 4; i++) {
		CHECK(r.run(*t[i], sleep_on(s, masks[i])).status == kWaiting);
	}
	CHECK(slot.nwaiters == 4);
	CHECK(r.run(p, raise(s, 1)).status == KAOS_OK);
	CHECK(!t[0]->busy && t[0]->last.status == KAOS_OK && t[0]->last.r1 == 1);
	CHECK_MSG(t[1]->busy, "one raise was taken twice");
	CHECK(slot.bits == 0);
	CHECK(r.run(p, raise(s, 0x14)).status == KAOS_OK); // 4 to the third, 0x10 to nobody
	CHECK(!t[2]->busy && t[2]->last.r1 == 4 && t[3]->busy && slot.bits == 0x10);
	CHECK(r.run(p, raise(s, 7)).status == KAOS_OK); // the last two at once, and 2 stays
	CHECK(!t[1]->busy && t[1]->last.r1 == 1 && !t[3]->busy && t[3]->last.r1 == 4);
	CHECK(slot.bits == 0x12 && slot.nwaiters == 0 && slot.wq_head == 0 && slot.wq_tail == 0);
	const Answer a = r.run(p, gather(w));
	const kaos_wait_event& e = r.events[p.d][0];
	CHECK(a.status == KAOS_OK && a.r1 == 1);
	CHECK(e.cookie == 42 && e.bits == 7 && e.kind == KAOS_KIND_SIGNAL && e.flags == 0 &&
	      e.timestamp_ns == 0);
	CHECK(r.run(p, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK);
	CHECK(slot.bits == 0x12); // a watcher takes nothing
	// The queue after its middle and its tail left by a kill and a deadline.
	for (Party* q : t) {
		CHECK(r.run(*q, sleep_on(s, 0x100, q == t[3] ? r.past(5'000'000) : 0)).status == kWaiting);
	}
	const uint64_t soon = r.past(6'000'000);
	r.kill(*t[1]);
	r.until(soon);
	CHECK(!t[3]->busy && t[3]->last.status == KAOS_TIMED_OUT && t[3]->last.r1 == 0);
	CHECK(slot.nwaiters == 2 && r.run(*t[3], sleep_on(s, 0x100)).status == kWaiting);
	for (Party* q : {t[0], t[2], t[3]}) {
		CHECK(r.run(p, raise(s, 0x100)).status == KAOS_OK);
		CHECK(!q->busy && q->last.r1 == 0x100);
	}
	CHECK(slot.nwaiters == 0 && slot.wq_tail == 0);
	CHECK(r.all_back());
}

// A signal's 65th waiter, a set's 64th source and a source's ninth set.
KAOS_HOST_TEST(wait, limits, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party& p = r.thread();
	const uint64_t s = r.signal(p);
	for (uint32_t i = 0; i < 64; i++) {
		CHECK(r.run(r.thread(p.d), sleep_on(s, 1)).status == kWaiting);
	}
	CHECK(r.run(p, sleep_on(s, 1)).status == KAOS_LIMIT);
	CHECK(r.run(p, sleep_on(s, 1, 1)).status == KAOS_WOULD_BLOCK);
	const uint64_t w = r.set(p);
	uint64_t many[64];
	for (uint32_t i = 0; i < 64; i++) {
		many[i] = r.signal(p);
		CHECK(r.run(p, watch(w, many[i], ~0ull, i)).status == (i < 63 ? KAOS_OK : KAOS_LIMIT));
	}
	CHECK(r.k.slots_out(obj::Kind::registration) == 63);
	uint64_t seen = 0;
	for (uint32_t i = 0; i < 63; i++) {
		CHECK(r.run(p, raise(many[i], i + 1)).status == KAOS_OK);
	}
	for (uint32_t n = 0; n < 8; n++) {
		const Answer a = r.run(p, gather(w, 8, 1));
		CHECK(a.status == KAOS_OK && a.r1 == (n < 7 ? 8 : 7));
		for (uint32_t i = 0; i < a.r1; i++) {
			const kaos_wait_event& e = r.events[p.d][i];
			CHECK(e.cookie == n * 8 + i && e.bits == e.cookie + 1); // in the order raised
			seen |= uint64_t{1} << e.cookie;
		}
	}
	CHECK(seen == ~uint64_t{0} >> 1);
	CHECK(r.run(p, watch(w, many[62], 0)).status == KAOS_OK); // room for one again
	CHECK(r.run(p, watch(w, many[63], 1)).status == KAOS_OK);
	for (uint32_t i = 0; i < 9; i++) {
		CHECK(r.run(p, watch(r.set(p), s, 1)).status == (i < 8 ? KAOS_OK : KAOS_LIMIT));
	}
	CHECK(r.sig(p, s).watch_count == 8 && r.k.slots_out(obj::Kind::registration) == 71);
	CHECK(r.all_back());
}

// What a registration is shown, when it is new, when its words change, and after an unwatch.
KAOS_HOST_TEST(wait, watches, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d);
	const uint64_t s = r.signal(p, 6), w = r.set(p);
	const kaos_wait_event* e = r.events[p.d];
	CHECK(r.run(p, watch(w, s, 3, 7)).status == KAOS_OK);
	CHECK_MSG(r.run(p, gather(w, 8, 1)).r1 == 1 && e->bits == 2 && e->cookie == 7,
	          "bits from before the watch were not shown");
	// New words: what is pending outside the new mask is not told; the state is shown again.
	CHECK(r.run(p, raise(s, 1)).status == KAOS_OK);
	CHECK(r.run(p, watch(w, s, 8, 9)).status == KAOS_OK);
	CHECK(r.ws(p, w).reg_count == 1 && r.run(p, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK);
	CHECK(r.run(q, gather(w)).status == kWaiting);
	CHECK(r.run(p, raise(s, 1)).status == KAOS_OK && q.busy);
	CHECK(r.run(p, watch(w, s, 4, 10)).status == KAOS_OK);
	CHECK(!q.busy && q.last.status == KAOS_OK && q.last.r1 == 1 && e->bits == 4 && e->cookie == 10);
	// Unwatched with something pending, and again with nothing.
	CHECK(r.run(p, raise(s, 4)).status == KAOS_OK);
	CHECK(r.run(p, watch(w, s, 0)).status == KAOS_OK);
	CHECK(r.ws(p, w).ready_head == 0 && r.ws(p, w).ready_tail == 0 && r.ws(p, w).reg_count == 0);
	CHECK(r.sig(p, s).watch_count == 0 && r.sig(p, s).watch_head == 0);
	CHECK(r.k.slots_out(obj::Kind::registration) == 0);
	CHECK(r.run(p, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK);
	// From the head, the middle and the tail of the ready queue.
	uint64_t many[4];
	for (uint64_t& h : many) {
		h = r.signal(p);
		CHECK(r.run(p, watch(w, h, 1, h)).status == KAOS_OK);
		CHECK(r.run(p, raise(h, 1)).status == KAOS_OK);
	}
	for (const int i : {1, 3, 0}) {
		CHECK(r.run(p, watch(w, many[i], 0)).status == KAOS_OK);
	}
	CHECK(r.run(p, raise(many[2], 1)).status == KAOS_OK); // told once
	const Answer a = r.run(p, gather(w));
	CHECK(a.status == KAOS_OK && a.r1 == 1 && e->cookie == many[2]);
	CHECK(r.all_back());
}

// A sleeping set: woken by an event, a deadline, a kill, and its own end.
KAOS_HOST_TEST(wait, sleeps, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d), &x = r.thread(p.d);
	const uint64_t s = r.signal(p), w = r.set(p);
	const kaos_wait_event* e = r.events[p.d];
	CHECK(r.run(p, watch(w, s, 2, 1)).status == KAOS_OK);
	CHECK(r.run(q, gather(w)).status == kWaiting);
	CHECK(r.run(p, raise(s, 1)).status == KAOS_OK && q.busy); // not its bit
	CHECK(r.run(p, raise(s, 3)).status == KAOS_OK);
	CHECK_MSG(!q.busy && q.last.status == KAOS_OK && q.last.r1 == 1 && e->bits == 2,
	          "a thread sleeps on a set that has an event");
	const uint64_t at = r.past(5'000'000);
	CHECK(r.run(q, gather(w, 8, at)).status == kWaiting);
	r.until(at + 1'000'000);
	CHECK(!q.busy && q.last.status == KAOS_TIMED_OUT && r.ws(p, w).waiter == 0);
	CHECK(r.run(x, gather(w)).status == kWaiting);
	r.kill(x);
	CHECK(r.ws(p, w).waiter == 0);
	CHECK(r.run(q, gather(w)).status == kWaiting);
	CHECK(r.run(p, close(w)).status == KAOS_OK);
	m.on_core(0, [&] { r.k.reclaim_all(); });
	r.settle();
	CHECK(!q.busy && q.last.status == KAOS_REVOKED);
	CHECK(r.sig(p, s).watch_count == 0 && r.k.slots_out(obj::Kind::registration) == 0);
	CHECK(r.run(p, raise(s, 2)).status == KAOS_OK);
	CHECK(r.all_back());
}

// Events that cannot be written stay, each with its bits, its flag and what came since.
KAOS_HOST_TEST(wait, bad_buffer, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d);
	const uint64_t s = r.signal(p), gone = r.signal(p), w = r.set(p);
	const kaos_wait_event* e = r.events[p.d];
	CHECK(r.run(p, watch(w, s, 7, 1)).status == KAOS_OK);
	CHECK(r.run(p, watch(w, gone, 7, 2)).status == KAOS_OK);
	CHECK(r.run(p, raise(s, 5)).status == KAOS_OK && r.run(p, raise(gone, 4)).status == KAOS_OK);
	CHECK(r.run(p, close(gone)).status == KAOS_OK);
	m.on_core(0, [&] { r.k.reclaim_all(); });
	for (const uint64_t to : {kReadOnly, kUnmapped}) {
		const Answer a = r.run(p, gather(w, 8, 0, to));
		CHECK_MSG(a.status == KAOS_BAD_ADDRESS && a.r1 == 0, "events lost with a bad buffer");
	}
	CHECK(r.run(p, raise(s, 2)).status == KAOS_OK);
	const Answer a = r.run(p, gather(w, 8, 1));
	CHECK_MSG(a.status == KAOS_OK && a.r1 == 2, "events lost with a bad buffer");
	if (a.r1 == 2) {
		CHECK(e[0].cookie == 1 && e[0].bits == 7 && e[0].flags == 0);
		CHECK(e[1].cookie == 2 && e[1].bits == 4 && e[1].flags == KAOS_WAIT_EVENT_DEAD);
	}
	// A sleeper with one learns of it when it is woken, and the event is the next one's.
	CHECK(r.run(q, gather(w, 1, 0, kReadOnly)).status == kWaiting);
	CHECK(r.run(p, raise(s, 1)).status == KAOS_OK);
	CHECK(!q.busy && q.last.status == KAOS_BAD_ADDRESS);
	CHECK(r.run(p, gather(w, 8, 1)).r1 == 1 && e[0].bits == 1);
	CHECK(r.all_back());
}

// A source's last event, once, whichever kind it is; and the waiters of a signal that ends.
KAOS_HOST_TEST(wait, deaths, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party& p = r.thread();
	Party* t[20];
	for (Party*& q : t) {
		q = &r.thread(p.d);
	}
	const uint64_t s = r.signal(p), e_h = r.endpoint(p), w = r.set(p), v = r.set(p);
	const kaos_wait_event* e = r.events[p.d];
	const Answer child = r.run(p, user_call(KAOS_SYS_DOMAIN_CREATE, 0));
	CHECK(r.run(p, watch(w, s, 1, 1)).status == KAOS_OK);
	CHECK(r.run(p, watch(v, s, 1, 4)).status == KAOS_OK);
	CHECK(r.run(p, watch(w, e_h, 1, 2)).status == KAOS_OK);
	CHECK(r.run(p, watch(w, child.r1, KAOS_WS_ENDED, 3)).status == KAOS_OK);
	for (Party* q : t) { // more than a step of its end wakes
		CHECK(r.run(*q, sleep_on(s, 1)).status == kWaiting);
	}
	for (const uint64_t h : {s, e_h, child.r1}) {
		CHECK(r.run(p, close(h)).status == KAOS_OK);
	}
	m.on_core(0, [&] { r.k.reclaim_all(); });
	r.settle();
	for (const Party* q : t) {
		CHECK(!q->busy && q->last.status == KAOS_REVOKED);
	}
	CHECK(r.ws(p, w).reg_count == 3); // until they are told
	const Answer a = r.run(p, gather(w, 8, 1));
	CHECK(a.status == KAOS_OK && a.r1 == 3);
	uint64_t cookies = 0;
	for (uint32_t i = 0; i < 3; i++) {
		CHECK(e[i].flags == KAOS_WAIT_EVENT_DEAD && e[i].bits == 0);
		cookies |= uint64_t{1} << e[i].cookie;
	}
	CHECK(cookies == 0b1110 && r.ws(p, w).reg_count == 0);
	CHECK(r.run(p, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK);
	CHECK(r.k.slots_out(obj::Kind::registration) == 1); // the other set's, not told yet
	CHECK(r.run(p, close(v)).status == KAOS_OK);        // and now never
	m.on_core(0, [&] { r.k.reclaim_all(); });
	CHECK(r.k.slots_out(obj::Kind::registration) == 0);
	CHECK(r.all_back());
}

// LLD-02.2 §4.10: a queued call and a session's end, but not a call that a receiver took.
KAOS_HOST_TEST(wait, readable, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &s = r.thread(), &c = r.thread(), &d = r.thread(), &other = r.thread(s.d);
	const uint64_t e = r.endpoint(s), w = r.set(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	const uint64_t to_d = r.give(d, r.slot(s, e).header, KAOS_RIGHT_CALL);
	const kaos_wait_event* ev = r.events[s.d];
	CHECK(r.run(s, watch(w, e, KAOS_WS_READABLE, 5)).status == KAOS_OK);
	CHECK(r.run(s, gather(w)).status == kWaiting);
	CHECK(r.run(c, call(to, 1)).status == kWaiting);
	CHECK_MSG(!s.busy && s.last.status == KAOS_OK && s.last.r1 == 1 && ev->cookie == 5 &&
	              ev->bits == KAOS_WS_READABLE && ev->kind == KAOS_KIND_ENDPOINT,
	          "a server was not told of a call");
	CHECK(r.run(d, call(to_d, 2)).status == kWaiting);
	Answer got = r.run(s, recv(e, 1));
	CHECK(got.r1 == 1 && r.run(s, reply(got.r4, 0)).status == KAOS_OK);
	// The one still queued is shown to a set that starts to watch now.
	const uint64_t late = r.set(s);
	CHECK(r.run(s, watch(late, e, KAOS_WS_READABLE)).status == KAOS_OK);
	CHECK(r.run(s, gather(late, 8, 1)).status == KAOS_OK);
	got = r.run(s, recv(e, 1));
	CHECK(got.r1 == 2 && r.run(s, reply(got.r4, 0)).status == KAOS_OK);
	CHECK(r.run(s, gather(w, 8, 1)).status == KAOS_OK); // of the second call
	CHECK(r.run(other, recv(e)).status == kWaiting);
	CHECK(r.run(c, call(to, 3)).status == kWaiting && !other.busy);
	CHECK(r.run(s, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK); // it was never queued
	CHECK(r.run(other, reply(other.last.r4, 0)).status == KAOS_OK);
	const Answer b = r.run(s, user_call(KAOS_SYS_BADGE_MINT, e, 9));
	CHECK(r.run(s, close(b.r1)).status == KAOS_OK);
	CHECK(r.run(s, gather(w, 8, 1)).status == KAOS_OK);
	CHECK(r.run(s, recv(e, 1)).r1 == KAOS_KMSG_BADGE_GONE);
	CHECK(r.all_back());
}

namespace {

UserStep bell(uint64_t s, uint64_t bits)
{
	return user_call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_CREATE, s, bits);
}
UserStep ring(uint64_t h)
{
	return user_call(KAOS_SYS_DOORBELL, KAOS_DOORBELL_OP_RING, h);
}

} // namespace

// Doorbells (§4.6): what the two handles may do, and a ring of a signal that is gone.
KAOS_HOST_TEST(wait, bells, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d);
	const uint64_t s = r.signal(p), w = r.set(p);
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want && (a.r1 | a.r2 | a.r3 | a.r4) == 0, what);
	};
	const uint64_t weak = r.give(p, r.object(p, s), kSignalAll & ~uint32_t{KAOS_RIGHT_MANAGE});
	is(bell(s, 0), KAOS_INVALID, "a bell for no bits");
	is(bell(weak, 1), KAOS_NO_RIGHTS, "a bell without the right");
	is(bell(w, 1), KAOS_BAD_HANDLE, "a bell on a set");
	is(user_call(KAOS_SYS_DOORBELL, 2, s, 1), KAOS_UNSUPPORTED, "an operation that is none");
	const uint32_t held = r.held(p);
	const Answer b = r.run(p, bell(s, 6));
	CHECK(b.status == KAOS_OK && b.r1 != b.r2 && r.held(p) == held + 2);
	const Answer im = r.run(p, user_call(KAOS_SYS_CAP_INFO, b.r1));
	const Answer ir = r.run(p, user_call(KAOS_SYS_CAP_INFO, b.r2));
	CHECK(im.r1 == KAOS_KIND_DOORBELL && im.r2 == (uint32_t{KAOS_RIGHT_MANAGE} | KAOS_RIGHT_GRANT |
	                                               KAOS_RIGHT_INSPECT | KAOS_RIGHT_DESTROY));
	CHECK(ir.r1 == KAOS_KIND_DOORBELL && ir.r2 == (uint32_t{KAOS_RIGHT_SIGNAL} | KAOS_RIGHT_GRANT));
	is(ring(b.r1), KAOS_NO_RIGHTS, "a ring by the manager");
	is(ring(s), KAOS_BAD_HANDLE, "a ring of a signal");
	is(watch(w, b.r2, 1), KAOS_NO_RIGHTS, "a watch by a ringer");
	CHECK(r.run(q, sleep_on(s, 2)).status == kWaiting);
	is(ring(b.r2), KAOS_OK, "a ring");
	CHECK(!q.busy && q.last.r1 == 2 && r.sig(p, s).bits == 4);
	is(ring(b.r2), KAOS_OK, "a ring that nobody waits for");
	CHECK(r.sig(p, s).bits == 6);
	// The bell keeps its signal when every handle to that has gone; not when it is destroyed.
	core::wait::SignalSlot& slot = r.sig(p, s);
	const uint32_t index = r.k.kernel.index_of(slot.header);
	is(close(weak), KAOS_OK, "a close");
	const uint64_t last = r.give(p, slot.header, kAll);
	is(close(s), KAOS_OK, "a close");
	is(ring(b.r2), KAOS_OK, "a ring of a signal that only its bell and one handle have");
	is(user_call(KAOS_SYS_CAP_CLOSE, last, KAOS_CAP_CLOSE_DESTROY), KAOS_OK, "its end");
	m.on_core(0, [&] { r.k.reclaim_all(); });
	is(ring(b.r2), KAOS_DEAD, "a ring of nothing");
	uint64_t next = 0;
	for (uint32_t i = 0; i < 512; i++) {
		next = r.signal(p);
		if (next == 0 || r.k.kernel.index_of(r.object(p, next)) == index) {
			break;
		}
		CHECK(r.run(p, close(next)).status == KAOS_OK);
	}
	REQUIRE(next != 0 && r.k.kernel.index_of(r.object(p, next)) == index);
	CHECK_MSG(r.run(p, ring(b.r2)).status == KAOS_DEAD && r.sig(p, next).bits == 0,
	          "a bell rang another signal");
	CHECK(r.k.slots_out(obj::Kind::doorbell) == 1);
	CHECK(r.all_back());
}

// R.9: the last ringer's end is told once, whichever way it goes, and to whoever asks later.
KAOS_HOST_TEST(wait, last_ringer, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &q = r.thread(p.d), &peer = r.thread();
	const uint64_t s = r.signal(p), w = r.set(p), e_h = r.endpoint(p);
	const kaos_wait_event* e = r.events[p.d];
	const uint64_t to = r.give(peer, r.slot(p, e_h).header, KAOS_RIGHT_CALL);
	const Answer b = r.run(p, bell(s, 1));
	const Answer copy =
	    r.run(p, user_call(KAOS_SYS_CAP_COPY, b.r2, KAOS_RIGHT_SIGNAL | KAOS_RIGHT_GRANT));
	CHECK(copy.status == KAOS_OK);
	CHECK(r.run(p, watch(w, b.r1, KAOS_WS_PEER_GONE, 5)).status == KAOS_OK);
	CHECK(r.run(q, gather(w)).status == kWaiting);
	// One goes to the peer in an answer; then this domain has none.
	CHECK(r.run(peer, call(to, 1)).status == kWaiting);
	const Answer got = r.run(p, recv(e_h));
	p.page[0] = copy.r1;
	CHECK(r.run(p, reply(got.r4, 0, kaos_meta(1, 1))).status == KAOS_OK);
	const uint64_t theirs = peer.page[0];
	CHECK(!peer.busy && r.run(peer, ring(theirs)).status == KAOS_OK && r.sig(p, s).bits == 1);
	for (const uint64_t h : {b.r2, copy.r1}) {
		(void)r.run(p, close(h)); // the sent one may have moved
	}
	CHECK(q.busy);
	CHECK(r.run(peer, user_call(KAOS_SYS_CAP_ATTENUATE, theirs, KAOS_RIGHT_GRANT)).status ==
	      KAOS_OK);
	CHECK_MSG(!q.busy && q.last.r1 == 1 && e->cookie == 5 && e->bits == KAOS_WS_PEER_GONE &&
	              e->kind == KAOS_KIND_DOORBELL && e->flags == 0,
	          "the last ringer went and nobody was told");
	CHECK(r.run(peer, ring(theirs)).status == KAOS_NO_RIGHTS);
	CHECK(r.run(p, gather(w, 8, 1)).status == KAOS_WOULD_BLOCK); // once
	const uint64_t late = r.set(p);
	CHECK(r.run(p, watch(late, b.r1, KAOS_WS_PEER_GONE, 6)).status == KAOS_OK);
	CHECK_MSG(r.run(p, gather(late, 8, 1)).status == KAOS_OK && e->cookie == 6 &&
	              e->bits == KAOS_WS_PEER_GONE,
	          "a late watcher was not told that the ringers have gone");
	// The bell's own end.
	const Answer c = r.run(p, bell(s, 1));
	CHECK(r.run(p, watch(late, c.r1, KAOS_WS_PEER_GONE, 7)).status == KAOS_OK);
	CHECK(r.run(p, user_call(KAOS_SYS_CAP_CLOSE, c.r1, KAOS_CAP_CLOSE_DESTROY)).status == KAOS_OK);
	CHECK(r.run(p, ring(c.r2)).status == KAOS_REVOKED);
	CHECK(r.run(p, gather(late, 8, 1)).status == KAOS_OK && e->cookie == 7 && e->bits == 0 &&
	      e->flags == KAOS_WAIT_EVENT_DEAD);
	CHECK(r.all_back());
}

// The manager's handle is sent on, as a pipe's read end is (LLD-10.4 §3.3): the domain that gets it
// is told of the ringers' end, and the one that made the bell may go without it.
KAOS_HOST_TEST(wait, manager_sent, MachineBuilder::qemu_virt().cores(1))
{
	WaitRig r(m);
	Party &p = r.thread(), &peer = r.thread();
	const uint64_t s = r.signal(p), e_h = r.endpoint(p), w = r.set(peer);
	const uint64_t to = r.give(peer, r.slot(p, e_h).header, KAOS_RIGHT_CALL);
	const Answer b = r.run(p, bell(s, 1));
	CHECK(r.run(peer, call(to, 1)).status == kWaiting);
	const Answer got = r.run(p, recv(e_h));
	p.page[0] = b.r1;
	CHECK_MSG(r.run(p, reply(got.r4, 0, kaos_meta(1, 1))).status == KAOS_OK,
	          "a manager's handle cannot be sent");
	const uint64_t theirs = peer.page[0];
	(void)r.run(p, close(b.r1)); // the sent one may have moved
	const auto* const info = reinterpret_cast<const kaos_cap_info*>(r.events[peer.d]);
	const auto state = [&] {
		CHECK(r.run(peer, user_call(KAOS_SYS_CAP_INFO, theirs, kEvents)).status == KAOS_OK);
		return info->aux0;
	};
	CHECK(state() == 0);
	CHECK(r.run(peer, ring(theirs)).status == KAOS_NO_RIGHTS);
	CHECK(r.run(peer, watch(w, theirs, KAOS_WS_PEER_GONE, 5)).status == KAOS_OK);
	CHECK(r.run(peer, gather(w)).status == kWaiting);
	CHECK(r.run(p, ring(b.r2)).status == KAOS_OK && peer.busy);
	CHECK(r.run(p, close(b.r2)).status == KAOS_OK);
	const kaos_wait_event* e = r.events[peer.d];
	CHECK_MSG(!peer.busy && peer.last.r1 == 1 && e->cookie == 5 && e->bits == KAOS_WS_PEER_GONE,
	          "the new manager was not told that the ringers have gone");
	CHECK_MSG(state() == KAOS_WS_PEER_GONE, "cap_info does not say that the ringers have gone");
	CHECK(r.all_back());
}

namespace {

// Threads that all run one script each, started together on four cores.
struct Crowd : WaitRig {
	std::atomic<uint32_t> left = 0, wrong = 0;
	DomainSlot* d = nullptr;

	explicit Crowd(host::HostMachine& machine) : WaitRig(machine, 4)
	{
		k.slow_save = true;
		m.on_core(0, [&] { d = &domain(); });
	}
	// One that is not counted never ends, and leaves its core after each call.
	void add(std::function<UserStep(const uint64_t*)> script, bool counted = true)
	{
		const uint64_t pc = next_pc += 0x1000;
		left += counted;
		m.script_for_entry(
		    pc, std::make_unique<LambdaThread>(
		            [script = std::move(script), counted, n = 0u,
					 last = std::array<uint64_t, 5>{}](const Frame& f) mutable {
			            if (!counted && n++ % 2 != 0) {
				            std::copy_n(&f.x[crucible::rv64::reg(10)], 5, last.begin());
				            return user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
			            }
			            return script(counted ? &f.x[crucible::rv64::reg(10)] : last.data());
		            }));
		Party& p = parties.emplace_back();
		m.on_core(0, [&] {
			p.d = d;
			(void)Threads::thread_create(*d, *x, {.pc = pc}, kAll, root, keep());
			p.t = &core::sched::thread_of(*named(handles.back()));
		});
	}
	UserStep done()
	{
		left--;
		return user_call(KAOS_SYS_THREAD_EXIT, 0);
	}
	bool go()
	{
		m.on_core(0, [&] {
			for (const Party& p : parties) {
				(void)Sched::start(*p.t);
			}
			Sched::schedule(0);
		});
		return k.run_threaded([&] { return left == 0; }, 20'000'000);
	}
	uint64_t make_signal()
	{
		uint64_t h = 0;
		m.on_core(0,
		          [&] { (void)HostKernel::Wait::signal_create(0, 0, 0, kSignalAll, d->table, h); });
		return h;
	}
	uint64_t make_set()
	{
		uint64_t h = 0;
		m.on_core(0, [&] { (void)HostKernel::Wait::set_create(0, 0, kSetAll, d->table, h); });
		return h;
	}
};

} // namespace

// Work handed out one bit at a time, each raise after the last was taken: a raise that is lost
// stops everything, one that is taken twice is counted.
KAOS_HOST_TEST(threaded, work_queue,
               MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	constexpr uint32_t kWorkers = 6, kItems = 6000;
	Crowd r(m);
	const uint64_t work = r.make_signal(), taken = r.make_signal();
	std::atomic<uint32_t> got = 0;
	for (uint32_t i = 0; i < kWorkers; i++) {
		r.add([&, step = 0u, over = false](const uint64_t* a) mutable {
			r.wrong += step != 0 && a[0] != KAOS_OK;
			if (over) {
				return r.done();
			}
			if (step++ % 2 == 0) {
				return sleep_on(work, 3);
			}
			if (a[1] == 2) { // the end, for the next one too
				over = true;
				return raise(work, 2);
			}
			got++;
			return raise(taken, 1);
		});
	}
	r.add([&, n = 0u](const uint64_t* a) mutable {
		r.wrong += n != 0 && a[0] != KAOS_OK;
		if (n == 2 * kItems) {
			n++;
			return raise(work, 2);
		}
		if (n > 2 * kItems) {
			return r.done();
		}
		return n++ % 2 == 0 ? raise(work, 1) : sleep_on(taken, 1);
	});
	CHECK_MSG(r.go(), "a raise was lost");
	CHECK(r.wrong == 0 && got == kItems);
	CHECK(r.all_back());
}

// Four pairs, each with a signal of its own that its waiter's set gathers, while other threads
// watch and unwatch the same signals with sets of theirs and make signals that die watched.
KAOS_HOST_TEST(threaded, sets, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	constexpr uint32_t kPairs = 4, kRounds = 3000;
	Crowd r(m);
	const uint64_t base = 0x40000;
	uint64_t go[kPairs], done[kPairs], set[kPairs];
	for (uint32_t i = 0; i < kPairs; i++) {
		m.on_core(0, [&] {
			(void)r.k.map_page(*r.d, base + uint64_t{0x1000} * i, sv::ProtR | sv::ProtW);
		});
		go[i] = r.make_signal();
		done[i] = r.make_signal();
		set[i] = r.make_set();
	}
	const uint64_t spare = r.make_set();
	for (uint32_t i = 0; i < kPairs; i++) {
		// Its rounds: a wait of the set, then an answer.
		r.add([&, i, n = 0u](const uint64_t* a) mutable {
			r.wrong += n != 0 && a[0] != KAOS_OK;
			if (n == 0) {
				n++;
				return watch(set[i], go[i], 1, i);
			}
			if (n == 2 * kRounds + 1) {
				return r.done();
			}
			return n++ % 2 != 0 ? gather(set[i], 8, 0, base + uint64_t{0x1000} * i)
			                    : raise(done[i], 1);
		});
		r.add([&, i, n = 0u](const uint64_t* a) mutable {
			r.wrong += n != 0 && a[0] != KAOS_OK;
			if (n == 2 * kRounds) {
				return r.done();
			}
			return n++ % 2 == 0 ? raise(go[i], 1) : sleep_on(done[i], 1);
		});
	}
	for (uint32_t i = 0; i < 2; i++) { // they may meet: BUSY, INVALID
		r.add(
		    [&, n = i](const uint64_t*) mutable {
			    n++;
			    return watch(spare, go[n / 2 % kPairs], n % 2, n);
		    },
		    false);
	}
	r.add( // a signal, watched, raised and gone
	    [&, n = 0u, h = uint64_t{0}](const uint64_t* a) mutable -> UserStep {
		    switch (n++ % 5) {
		    case 0:
			    return user_call(KAOS_SYS_SIGNAL_CREATE);
		    case 1:
			    h = a[1];
			    return watch(spare, h, 1);
		    case 2:
			    return raise(h, 1);
		    case 3:
			    return n % 2 == 0 ? watch(spare, h, 0) : raise(h, 1);
		    default:
			    return close(h);
		    }
	    },
	    false);
	r.add( // and whoever is told of it
	    [&](const uint64_t*) { return gather(spare, 8, 1, base + 0x800); }, false);
	CHECK_MSG(r.go(), "an event was lost");
	CHECK(r.wrong == 0);
	CHECK(r.k.resumed_unsaved == 0u);
	CHECK(r.all_back());
}

// Each round a bell of its own: a ringer rings and lets go of it while its maker watches and waits
// for the end; the signal of one round in four dies first.
KAOS_HOST_TEST(threaded, bells, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	constexpr uint32_t kPairs = 3, kRounds = 1200;
	Crowd r(m);
	const uint64_t base = 0x40000;
	uint64_t go[kPairs], done[kPairs], set[kPairs];
	std::array<std::atomic<uint64_t>, kPairs> given{};
	for (uint32_t i = 0; i < kPairs; i++) {
		m.on_core(0, [&] {
			(void)r.k.map_page(*r.d, base + uint64_t{0x1000} * i, sv::ProtR | sv::ProtW);
		});
		go[i] = r.make_signal();
		done[i] = r.make_signal();
		set[i] = r.make_set();
	}
	for (uint32_t i = 0; i < kPairs; i++) {
		r.add([&, i, n = 0u, step = 0u, s = uint64_t{0},
		       b = uint64_t{0}](const uint64_t* a) mutable -> UserStep {
			r.wrong += (n | step) != 0 && a[0] != KAOS_OK;
			switch (step++) {
			case 0:
				if (n == kRounds) {
					return r.done();
				}
				return user_call(KAOS_SYS_SIGNAL_CREATE);
			case 1:
				s = a[1];
				return bell(s, 1);
			case 2:
				b = a[1];
				given[i] = a[2];
				return raise(go[i], 1);
			case 3:
				return n % 4 == 0 ? close(s) : user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
			case 4:
				return watch(set[i], b, KAOS_WS_PEER_GONE, n);
			case 5: // the ringers' end, before the watch or after
				return gather(set[i], 8, 0, base + uint64_t{0x1000} * i);
			case 6:
				r.wrong += a[1] != 1;
				return watch(set[i], b, 0);
			case 7:
				return close(b);
			case 8:
				return sleep_on(done[i], 1);
			case 9:
				if (n % 4 != 0) {
					return close(s);
				}
				[[fallthrough]];
			default:
				step = 0;
				n++;
				return user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
			}
		});
		r.add([&, i, n = 0u, step = 0u](const uint64_t* a) mutable -> UserStep {
			switch (step++) {
			case 0:
				if (n == kRounds) {
					return r.done();
				}
				return sleep_on(go[i], 1);
			case 1:
				return ring(given[i]);
			case 2:
				r.wrong += a[0] != KAOS_OK && (n % 4 != 0 || a[0] != KAOS_DEAD);
				return close(given[i]);
			default:
				step = 0;
				n++;
				return raise(done[i], 1);
			}
		});
	}
	CHECK_MSG(r.go(), "the end of the ringers was lost");
	CHECK(r.wrong == 0);
	CHECK(r.k.resumed_unsaved == 0u);
	CHECK(r.all_back());
}
